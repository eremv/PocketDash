#include "dashboard.h"
#include "json.h"
#include <stdio.h>
#include <ctype.h>
#include <string.h>

/* Only read the literal daily data. Never execute scripts or use the weekly preset. */
static int embedded_fact(Json *j, const char *page) {
    const char marker[]="DisconSchedule.fact";
    const char *p=page;
    while ((p=strstr(p,marker))) {
        p+=sizeof(marker)-1;
        while (*p==' ' || *p=='\n' || *p=='\r' || *p=='\t') p++;
        if (*p!='=') continue;
        p++;
        while (*p==' ' || *p=='\n' || *p=='\r' || *p=='\t') p++;
        if (*p!='{') continue;
        const char *start=p;
        int quoted=0, depth=0;
        for (;*p;p++) {
            if (quoted && *p=='\\' && p[1]) p++;
            else if (*p=='"') quoted=!quoted;
            else if (!quoted && *p=='{') depth++;
            else if (!quoted && *p=='}' && !--depth) return j_parse(j,start,p-start+1);
        }
        return 0;
    }
    return 0;
}

static int read_row(Json *j,int row,OutageDay *day) {
    static const struct {const char *code; SlotKind halves[2];} codes[]={
        {"yes",{SLOT_ON_PLAN,SLOT_ON_PLAN}}, {"no",{SLOT_OFF,SLOT_OFF}},
        {"first",{SLOT_OFF,SLOT_ON_PLAN}}, {"second",{SLOT_ON_PLAN,SLOT_OFF}},
        {"maybe",{SLOT_POSSIBLE,SLOT_POSSIBLE}}, {"mfirst",{SLOT_POSSIBLE,SLOT_ON_PLAN}},
        {"msecond",{SLOT_ON_PLAN,SLOT_POSSIBLE}}
    };
    if (row<0 || j->tokens[row].type!=J_OBJECT || j->tokens[row].count!=24) return 0;
    for (int h=0;h<24;h++) {
        char hour[8];
        snprintf(hour,sizeof(hour),"%d",h+1);
        int token=j_get(j,row,hour);
        size_t i=0;
        while (i<sizeof(codes)/sizeof(*codes) && !j_equal(j,token,codes[i].code)) i++;
        if (i==sizeof(codes)/sizeof(*codes)) return 0;
        for (int k=0;k<2;k++) {
            SlotKind kind=codes[i].halves[k];
            int start=h*60+30*k;
            if (day->count && day->slots[day->count-1].kind==kind)
                day->slots[day->count-1].end=start+30;
            else day->slots[day->count++]=(Slot){start,start+30,kind};
        }
    }
    strcpy(day->status,day->count==1 && day->slots[0].kind==SLOT_ON_PLAN ?
           "NoOutages":"ScheduleApplies");
    return 1;
}
static int read_fact(Json *j,int fact,const char *group,time_t now,Outages *o,int emergency) {
    char name[24], stamp[48];
    int data=j_get(j,fact,"data"),d,m,y,h,min,n=0;
    double today;
    struct tm local={0}, pub={0};
    if (data<0 || !j_number(j,j_get(j,fact,"today"),&today) ||
        !j_string(j,j_get(j,fact,"update"),stamp,sizeof(stamp)) ||
        sscanf(stamp,"%2d.%2d.%4d %2d:%2d%n",&d,&m,&y,&h,&min,&n)!=5 || stamp[n] ||
        y<2020 || y>2037 || !localtime_r(&now,&local)) return 0;
    pub.tm_year=y-1900; pub.tm_mon=m-1; pub.tm_mday=d;
    pub.tm_hour=h; pub.tm_min=min; pub.tm_isdst=-1;
    o->published=mktime(&pub);
    if (o->published<=0 || difftime(o->published,now)>300 || pub.tm_year!=y-1900 ||
        pub.tm_mon!=m-1 || pub.tm_mday!=d || pub.tm_hour!=h || pub.tm_min!=min) return 0;
    snprintf(name,sizeof(name),"GPV%s",group);
    local.tm_hour=local.tm_min=local.tm_sec=0;
    for (int k=0;k<2;k++,local.tm_mday++) {
        local.tm_isdst=-1;
        time_t midnight=mktime(&local);
        if (midnight<=0 || (!k && today!=(double)midnight)) return 0;
        OutageDay *day=&o->days[k];
        strftime(day->date,sizeof(day->date),"%Y-%m-%d",&local);
        snprintf(stamp,sizeof(stamp),"%ld",(long)midnight);
        int row=j_get(j,j_get(j,data,stamp),name);
        if (k && row<0) strcpy(day->status,"WaitingForSchedule");
        else if (emergency && !k) strcpy(day->status,"EmergencyShutdowns");
        else if (!read_row(j,row,day)) return 0;
    }
    return 1;
}
/* Match only an active notice. The rest of the page includes generic FAQs. */
static int emergency_notice(const Json *j,const char *body,int mirror) {
    const char *start,*end;
    if (mirror) {
        int t=j_get(j,j_get(j,0,"attention"),"text");
        if (t<0 || j->tokens[t].type!=J_STRING) return 0;
        start=body+j->tokens[t].start;
        end=body+j->tokens[t].end;
    } else {
        start=strstr(body,"m-attention__text");
        if (!start || !(end=strstr(start,"</div>"))) return 0;
    }
    const char *phrases[]={"діють екстрені","застосовані екстрені",
        "застосовано екстрені","діють аварійні","запроваджені екстрені",
        "запроваджено екстрені","введено екстрені"};
    for (size_t i=0;i<sizeof(phrases)/sizeof(*phrases);i++) {
        const char *match=strstr(start,phrases[i]);
        if (match && match<end) return 1;
    }
    return 0;
}
/* Reuse the official form token and just this batch's cookies. A missing
   form (for example a browser check) does not authorize an address POST. */
int pd_dtek_form(const char *page,const char *address,char token[256],
                 char house[48],char post[1024]) {
    const char *tag=page,*end=NULL,*value=NULL;
    while ((tag=strstr(tag,"<meta"))) {
        tag+=5;
        end=strchr(tag,'>');
        if (!end) break;
        const char *name=strstr(tag,"name=\"csrf-token\"");
        if (!name || name>=end) continue;
        value=strstr(tag,"content=\"");
        if (value && value<end) { value+=9; break; }
        value=NULL; break;
    }
    if (!value) return PD_ERR_DTEK_ACCESS;
    const char *close=strchr(value,'"');
    if (!close || close>=end || close==value || close-value>=256) return PD_ERR_DTEK_ACCESS;
    for (const char *p=value;p<close;p++)
        if ((unsigned char)*p<=32 || (unsigned char)*p>126) return PD_ERR_DTEK_ACCESS;
    memcpy(token,value,close-value); token[close-value]=0;
    const char *sep=strrchr(address,',');
    if (!sep || sep==address || sep-address>=160) return PD_ERR_ADDRESS;
    const char *number=sep+1;
    while (*number==' ') number++;
    if (!*number || strlen(number)>=48) return PD_ERR_ADDRESS;
    strcpy(house,number);
    char street[176],encoded[3*sizeof(street)];
    const char *prefix=strstr(address,"вул. ")==address?"":"вул. ";
    snprintf(street,sizeof(street),"%s%.*s",prefix,(int)(sep-address),address);
    for (size_t i=0;street[i];i++) snprintf(encoded+3*i,4,"%%%02X",(unsigned char)street[i]);
    int n=snprintf(post,1024,"method=getHomeNum&data[0][name]=city&data[0][value]=%s"
        "&data[1][name]=street&data[1][value]=%s&data[2][name]=updateFact&data[2][value]=%s",
        "%D0%BC.%20%D0%9A%D0%B8%D1%97%D0%B2",encoded,"01.01.2000%2000%3A00");
    return n>0 && n<1024?0:PD_ERR_ADDRESS;
}
static time_t event_stamp(const Json *j,int row,const char *key) {
    int field=j_get(j,row,key);
    double seconds;
    if (j_number(j,field,&seconds) && seconds>=1577836800 && seconds<2147483647)
        return (time_t)seconds;
    char s[48]; int h,m,d,mo,y,n=0;
    if (!j_string(j,field,s,sizeof(s))) return 0;
    time_t iso=pd_iso_time(s);
    if (iso) return iso;
    if (sscanf(s,"%2d:%2d %2d.%2d.%4d%n",&h,&m,&d,&mo,&y,&n)!=5 || s[n] ||
        y<2020 || y>2037 || h<0 || h>23 || m<0 || m>59) return 0;
    struct tm tm={0};
    tm.tm_hour=h; tm.tm_min=m; tm.tm_mday=d; tm.tm_mon=mo-1; tm.tm_year=y-1900; tm.tm_isdst=-1;
    time_t result=mktime(&tm);
    return tm.tm_mday==d && tm.tm_mon==mo-1 && tm.tm_hour==h && tm.tm_min==m ? result:0;
}
int pd_dtek_valid_group(const char *name) {
    const char *p=name;
    if (!isdigit((unsigned char)*p) || *p=='0' || strlen(name)>=16) return 0;
    while (isdigit((unsigned char)*p)) p++;
    if (*p++!='.' || !isdigit((unsigned char)*p) || *p=='0') return 0;
    while (isdigit((unsigned char)*p)) p++;
    return !*p;
}
static int lookup_house(const Json *j,const char *house,char group[16],Outages *o,time_t now) {
    int data=j_get(j,0,"data"), row=-1;
    if (data<0 || j->tokens[data].type!=J_OBJECT) return 0;
    for (int i=data+1;i<j->tokens[data].next;i=j->tokens[i+1].next) {
        if (!j_equal(j,i,house)) continue;
        if (row>=0) return 0;
        row=i+1;
    }
    int groups=j_get(j,row,"sub_type_reason");
    char code[19];
    if (groups<0 || j->tokens[groups].type!=J_ARRAY || j->tokens[groups].count!=1 ||
        !j_string(j,j_at(j,groups,0),code,sizeof(code)) || strstr(code,"GPV")!=code) return 0;
    if (!pd_dtek_valid_group(code+3)) return 0;
    time_t start=event_stamp(j,row,"start_date"),end=event_stamp(j,row,"end_date");
    if (start>0 && start<=now && end>start && difftime(now,start)<86400) {
        o->started=start; o->estimate=end;
    }
    strcpy(group,code+3);
    return 1;
}

/* The mapping and schedule are one result. A directory ID from another
   service or a previous day must never select a row here. */
int pd_dtek_address(const char *page,const char *reply,const char *house,time_t now,
                    char group[16],Outages *out) {
    Json j;
    Outages o={0};
    int success=0, ok=0;
    char resolved[16];
    if (!j_parse(&j,reply,strlen(reply))) return
        (strstr(reply,"_Incapsula_Resource") || strstr(reply,"hcaptcha")) ? PD_ERR_DTEK_ACCESS:PD_ERR_DTEK;
    if (!j_bool(&j,j_get(&j,0,"result"),&success) || !success) {
        j_free(&j); return PD_ERR_DTEK;
    }
    if (!lookup_house(&j,house,resolved,&o,now)) {
        j_free(&j); return PD_ERR_ADDRESS;
    }
    int fact=j_get(&j,0,"fact"),emergency=emergency_notice(&j,page,0);
    if (fact>=0 && j.tokens[fact].type==J_OBJECT) {
        ok=read_fact(&j,fact,resolved,now,&o,emergency);
        j_free(&j);
    } else {
        int changed=1;
        int unchanged=fact<0 || j.tokens[fact].type==J_NULL || j_equal(&j,fact,"") ||
                      (j_bool(&j,fact,&changed) && !changed);
        j_free(&j);
        if (unchanged && embedded_fact(&j,page)) {
            ok=read_fact(&j,0,resolved,now,&o,emergency);
            j_free(&j);
        }
    }
    /* A confirmed reassignment invalidates the previous ID even if this
       response has no complete board. Publish slots only on success. */
    strcpy(group,resolved);
    if (!ok) return PD_ERR_DTEK;
    *out=o;
    return 0;
}

/* Distinguish a delayed copy from a conflicting group or malformed
   timetable. Neither may replace a previously accepted schedule. */
int pd_dtek_copy(const char *body,const char *group,time_t now,Outages *out) {
    Json j;
    Outages o={0};
    char stamp[48];
    int success=0;
    if (!group || !pd_dtek_valid_group(group) || !j_parse(&j,body,strlen(body)))
        return PD_ERR_DTEK_COPY;
    int emergency=emergency_notice(&j,body,1);
    int valid=j_equal(&j,j_get(&j,0,"regionId"),"kyiv") &&
        j_bool(&j,j_get(&j,j_get(&j,0,"lastUpdateStatus"),"ok"),&success) && success &&
        j_string(&j,j_get(&j,0,"lastUpdated"),stamp,sizeof(stamp)) &&
        (o.copy_at=pd_iso_time(stamp)) && difftime(o.copy_at,now)<=300 &&
        read_fact(&j,j_get(&j,0,"fact"),group,now,&o,emergency);
    j_free(&j);
    if (!valid) return PD_ERR_DTEK_COPY;
    if (difftime(now,o.copy_at)>PD_COPY_MAX_AGE)
        return emergency ? PD_ERR_DTEK_COPY : PD_ERR_DTEK_STALE;
    o.mirror=1;
    *out=o;
    return 0;
}
int pd_parse_dtek(const char *body,const char *group,time_t now,int mirror,Outages *out) {
    if (mirror) return !pd_dtek_copy(body,group,now,out);
    Json j;
    Outages o={0};
    if (!group || !pd_dtek_valid_group(group) || !embedded_fact(&j,body)) return 0;
    int ok=read_fact(&j,0,group,now,&o,emergency_notice(&j,body,0));
    j_free(&j);
    if (ok) *out=o;
    return ok;
}
