/* EcoFlow Open Platform. One worker owns the HTTP transaction, including
   the preflight and readback. Never cache or retry a power command. */
#define _POSIX_C_SOURCE 200809L
#include "ecoflow.h"
#include "accounts.h"
#include "dashboard.h"
#include "json.h"
#include <curl/curl.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__) && defined(PD_LEGACY_OPENSSL)
#pragma weak HMAC
#pragma weak EVP_sha256
#endif

enum { SN_SIZE=40, EF_LIMIT=256*1024 };
typedef struct {
    char access[EF_KEY_SIZE],secret[EF_KEY_SIZE],sn[EF_COUNT][SN_SIZE];
    int eu;
} Account;
typedef struct {
    char sn[SN_SIZE];
    int online, matches;
} Found;
typedef struct { int boost,volts,hz; } RiverConfig;
/* A separate EcoFlow app session for one RIVER. Keep the original
   developer record and all pre-existing storage slots byte compatible. */
typedef struct {
    char email[EF_LOGIN_SIZE], password[EF_LOGIN_SIZE], token[3072], sn[SN_SIZE];
    int eu, blocked;
} RiverSession;
typedef struct {
    Account account;
    RiverSession river;
    EfView view;
    EfAction action;
    unsigned epoch;
    int verified;
    /* Per sign-in, never persisted in the encrypted account. */
    enum { RIVER_AUTO, RIVER_FULL, RIVER_LIMITED } river_mode;
} Job;
typedef enum { GET_LIST, GET_ALL, POST_READ, PUT_AC, POST_LOGIN, GET_ACCOUNT } Operation;
typedef struct {
    Operation op;
    char url[196], body[800], signature[65], stamp[32], nonce[16];
} Request;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake=PTHREAD_COND_INITIALIZER;
static pthread_t thread;
static Job current;
static int running,paused,queued;
static char bundle[800];

static int allowed(const Job *job) {
    pthread_mutex_lock(&lock);
    int ok=running && !paused && job->epoch==current.epoch;
    pthread_mutex_unlock(&lock);
    return ok && !pd_network_blocked();
}
static int valid_text(const char *s,size_t cap,int serial) {
    if (!s || !*s) return 0;
    for (size_t i=0;i<cap;i++) {
        unsigned char c=s[i];
        if (!c) return 1;
        if ((c>='0' && c<='9') || (c>='A' && c<='Z') || (c>='a' && c<='z')) continue;
        if (serial || !strchr("-_./+=",c)) return 0;
    }
    return 0;
}
static int sign_request(const Account *a,const char *fields,Request *r) {
    char canonical[760];
    int len=snprintf(canonical,sizeof(canonical),"%s%saccessKey=%s&nonce=%s&timestamp=%s",
                     fields,*fields?"&":"",a->access,r->nonce,r->stamp);
    unsigned char bytes[32]; unsigned size=0;
#if defined(__linux__) && defined(PD_LEGACY_OPENSSL)
    if (!HMAC || !EVP_sha256) { pd_wipe(canonical,sizeof(canonical)); return 0; }
#endif
    int ok=len>0 && len<(int)sizeof(canonical) &&
        HMAC(EVP_sha256(),a->secret,(int)strlen(a->secret),(unsigned char *)canonical,len,bytes,&size) && size==32;
    if (ok) for (int i=0;i<32;i++) snprintf(r->signature+2*i,3,"%02x",bytes[i]);
    pd_wipe(bytes,sizeof(bytes)); pd_wipe(canonical,sizeof(canonical));
    return ok;
}
/* EcoFlow signs the nested quotas array with zero-based indices. Use
   one list for both representations and ask only for telemetry. */
static int river_fields(const char *sn,Request *r,char *fields,size_t size) {
    static const char *const keys[]={
        "pd.soc","pd.wattsOutSum","inv.inputWatts","mppt.inWatts","pd.typecChaWatts","mppt.cfgAcEnabled"
    };
    int n=snprintf(r->body,sizeof(r->body),"{\"sn\":\"%s\",\"params\":{\"quotas\":[",sn);
    if (n<0 || (size_t)n>=sizeof(r->body)) return 0;
    size_t b=n,f=0;
    for (unsigned i=0;i<sizeof(keys)/sizeof(*keys);i++) {
        n=snprintf(r->body+b,sizeof(r->body)-b,"%s\"%s\"",i?",":"",keys[i]);
        if (n<0 || (size_t)n>=sizeof(r->body)-b) return 0;
        b+=n;
        n=snprintf(fields+f,size-f,"params.quotas[%u]=%s&",i,keys[i]);
        if (n<0 || (size_t)n>=size-f) return 0;
        f+=n;
    }
    if (sizeof(r->body)-b<4) return 0;
    strcpy(r->body+b,"]}}");
    n=snprintf(fields+f,size-f,"sn=%s",sn);
    return n>0 && (size_t)n<size-f;
}
static int prepare(const Job *j,int target,const RiverConfig *cfg,Request *r) {
    char fields[420]="";
    unsigned random;
    if (RAND_bytes((unsigned char *)&random,sizeof(random))!=1) return EF_CRYPTO;
    unsigned nonce=100000+random%900000;
    struct timespec t;
    if (clock_gettime(CLOCK_REALTIME,&t) || t.tv_sec<1700000000) return EF_CLOCK;
    snprintf(r->stamp,sizeof(r->stamp),"%ld%03ld",(long)t.tv_sec,(long)t.tv_nsec/1000000);
    snprintf(r->nonce,sizeof(r->nonce),"%u",nonce);
    const char *sn=target<0?"":j->account.sn[target];
    if (target>=0 && !valid_text(sn,SN_SIZE,1)) return EF_DATA;
    snprintf(r->url,sizeof(r->url),"https://%s/iot-open/sign/device/%s%s",
        j->account.eu?"api-e.ecoflow.com":"api.ecoflow.com",
        r->op==GET_LIST?"list":r->op==GET_ALL?"quota/all?sn=":"quota",r->op==GET_ALL?sn:"");
    int on=j->action.enabled;
    if (r->op==POST_READ) {
        if (target!=EF_RIVER || j->action.target!=EF_READ ||
            !river_fields(sn,r,fields,sizeof(fields))) return EF_DATA;
    } else if (cfg && target==EF_DELTA) {
        const char *flag=on?"true":"false";
        snprintf(r->body,sizeof(r->body),"{\"sn\":\"%s\",\"cmdId\":17,\"cmdFunc\":254,"
            "\"dest\":2,\"dirDest\":1,\"dirSrc\":1,\"needAck\":true,\"params\":{\"cfgAcOutOpen\":%s}}",sn,flag);
        snprintf(fields,sizeof(fields),"cmdFunc=254&cmdId=17&dest=2&dirDest=1&dirSrc=1&needAck=true&params.cfgAcOutOpen=%s&sn=%s",flag,sn);
    } else if (cfg && target==EF_RIVER) {
        /* This endpoint sets four properties together. Preserve all three
           companion settings from the preflight reading. */
        snprintf(r->body,sizeof(r->body),"{\"sn\":\"%s\",\"id\":%u,\"version\":\"1.0\",\"moduleType\":5,"
            "\"operateType\":\"acOutCfg\",\"params\":{\"enabled\":%d,\"out_freq\":%d,\"out_voltage\":%d,\"xboost\":%d}}",
            sn,nonce,on,cfg->hz,cfg->volts,cfg->boost);
        snprintf(fields,sizeof(fields),"id=%u&moduleType=5&operateType=acOutCfg&params.enabled=%d&params.out_freq=%d"
            "&params.out_voltage=%d&params.xboost=%d&sn=%s&version=1.0",nonce,on,cfg->hz,cfg->volts,cfg->boost,sn);
    } else if (target>=0) snprintf(fields,sizeof(fields),"sn=%s",sn);
    return sign_request(&j->account,fields,r)?EF_OK:EF_CRYPTO;
}

#ifdef PD_EF_TEST
static int transport(const Job *job,const Request *req,char **response);
static void settle(const Job *job);
#else
typedef struct { char *bytes; size_t n; } Body;
static size_t collect(void *ptr,size_t size,size_t count,void *ctx) {
    Body *b=ctx;
    if (!size || count>(EF_LIMIT-b->n)/size) return 0;
    size_t n=size*count;
    char *p=realloc(b->bytes,b->n+n+1);
    if (!p) return 0;
    memcpy(p+b->n,ptr,n); b->bytes=p; b->n+=n; p[b->n]=0;
    return n;
}
static int abort_transfer(void *ctx,double a,double b,double c,double d) {
    (void)a; (void)b; (void)c; (void)d;
    return !allowed(ctx);
}
static void settle(const Job *job) {
    const struct timespec delay={0,100000000};
    for (int i=0;i<30 && allowed(job);i++) nanosleep(&delay,NULL);
}
static int transport(const Job *job,const Request *req,char **response) {
    CURL *curl=curl_easy_init();
    if (!curl) return EF_CLOUD;
    Body b={0}; long status=0;
    struct curl_slist *list=NULL;
    int err=EF_CLOUD;
    char line[sizeof(job->river.token)+32];
    const char *names[]={"accessKey","nonce","timestamp","sign","Content-Type","lang","Authorization"};
    const char *values[]={job->account.access,req->nonce,req->stamp,req->signature,
                          "application/json;charset=UTF-8","en_US",job->river.token};
    int json=req->op==POST_READ || req->op==PUT_AC || req->op==POST_LOGIN;
    /* Never mix the account and Open Platform authentication headers. */
    int first=req->op==GET_ACCOUNT?5:req->op==POST_LOGIN?4:0;
    int end=req->op==GET_ACCOUNT?7:req->op==POST_LOGIN?6:json?5:4;
    for (int i=first;i<end;i++) {
        snprintf(line,sizeof(line),"%s: %s%s",names[i],i==6?"Bearer ":"",values[i]);
        struct curl_slist *tmp=curl_slist_append(list,line);
        pd_wipe(line,sizeof(line));
        if (!tmp) goto done;
        list=tmp;
    }
#define SET(opt,val) do { if (curl_easy_setopt(curl,CURLOPT_##opt,val)!=CURLE_OK) goto done; } while (0)
    SET(URL,req->url); SET(HTTPHEADER,list); SET(WRITEFUNCTION,collect); SET(WRITEDATA,&b);
    SET(NOSIGNAL,1L); SET(CONNECTTIMEOUT,6L); SET(TIMEOUT,12L); SET(IPRESOLVE,CURL_IPRESOLVE_V4);
    SET(FOLLOWLOCATION,0L); SET(SSL_VERIFYPEER,1L); SET(SSL_VERIFYHOST,2L);
    SET(SSLVERSION,CURL_SSLVERSION_TLSv1_2);
    if (!access(bundle,R_OK)) SET(CAINFO,bundle);
    SET(NOPROGRESS,0L); SET(PROGRESSFUNCTION,abort_transfer); SET(PROGRESSDATA,(void *)job);
    if (json) {
        SET(POSTFIELDS,req->body);
        if (req->op==PUT_AC) SET(CUSTOMREQUEST,"PUT");
    }
#undef SET
    if (!allowed(job) || (req->op==PUT_AC && pd_monotonic()>=job->action.deadline)) goto done;
    if (curl_easy_perform(curl)!=CURLE_OK || curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status)!=CURLE_OK) goto done;
    if (status==401 || status==403) err=EF_AUTH;
    if (req->op==POST_LOGIN && (status==401 || status==403)) err=EF_APP_AUTH;
    if (req->op==GET_ACCOUNT && status==403) err=EF_APP_REFUSED;
    if (status==200 && b.n && strlen(b.bytes)==b.n) { *response=b.bytes; b.bytes=NULL; err=EF_OK; }
done:
    curl_easy_cleanup(curl);
    curl_slist_free_all(list);
    if (b.bytes) pd_wipe(b.bytes,b.n);
    free(b.bytes);
    return err;
}
#endif

static int number(const Json *doc,int p,const char *key,int high) {
    double n;
    return j_number(doc,j_get(doc,p,key),&n) && n>=0 && n<=high && (int)n==n ? (int)n : -1;
}
static int value(const Json *doc,int p,const char *a,const char *alt,int high) {
    double n; int t=j_get(doc,p,a);
    if (t<0 && alt) t=j_get(doc,p,alt);
    if (!j_number(doc,t,&n)) return -1;
    /* Some DELTA firmware versions report output power with a minus sign. */
    if (high>100 && n<0) n=-n;
    return n>=0 && n<=high?(int)(n+.5):-1;
}
static int model(const char *sn) {
    if (strlen(sn)<10 || !valid_text(sn,SN_SIZE,1)) return -1;
    if (!memcmp(sn,"D3N",3)) return EF_DELTA;
    if (!memcmp(sn,"R61",3)) return EF_RIVER;
    return -1;
}
static int discover(const Json *doc,int data,Found found[EF_COUNT]) {
    if (data<0 || doc->tokens[data].type!=J_ARRAY || doc->tokens[data].count>256) return EF_DATA;
    for (int i=0;i<doc->tokens[data].count;i++) {
        char sn[SN_SIZE],name[80];
        int p=j_at(doc,data,i),flag;
        if (!j_string(doc,j_get(doc,p,"sn"),sn,sizeof(sn))) continue;
        int kind=model(sn);
        if (kind<0) continue;
        /* A device alias is user-editable. Never select by that alias or by
           the order of the list. Reject a contradictory product name. */
        int product=j_get(doc,p,"productName");
        if (product>=0 && doc->tokens[product].type!=J_NULL) {
            if (!j_string(doc,product,name,sizeof(name))) continue;
            int n=0;
            for (int k=0;name[k];k++) {
                char c=name[k];
                if (c==' ' || c=='-' || c=='_') continue;
                name[n++]=c>='a' && c<='z' ? c-'a'+'A' : c;
            }
            name[n]=0;
            const char *label=name;
            if (n>=7 && !memcmp(name,"ECOFLOW",7)) label+=7;
            if (*label && strcmp(label,kind?"RIVER2MAX":"DELTA3MAX")) continue;
        }
        Found *f=found+kind;
        f->matches++;
        strcpy(f->sn,sn);
        f->online=number(doc,p,"online",1)==1 ||
             (j_bool(doc,j_get(doc,p,"online"),&flag) && flag);
    }
    return EF_OK;
}
static int quota(const Json *doc,int p,int target,EfStation *s,RiverConfig *cfg) {
    EfStation v={0};
    if (p<0 || doc->tokens[p].type!=J_OBJECT) return EF_DATA;
    if (target==EF_DELTA) {
        v.percent=value(doc,p,"cmsBattSoc","cms_batt_soc",100);
        v.flow=number(doc,p,"cmsChgDsgState",2);
        if (j_get(doc,p,"cmsChgDsgState")<0) v.flow=number(doc,p,"cms_chg_dsg_state",2);
        v.input=value(doc,p,"powInSumW","pow_in_sum_w",15000);
        v.output=value(doc,p,"powOutSumW","pow_out_sum_w",15000);
        int ac=number(doc,p,"flowInfoAcOut",255);
        if (j_get(doc,p,"flowInfoAcOut")<0) ac=number(doc,p,"flow_info_ac_out",255);
        v.ac=ac<0?-1:ac!=4;
        v.controllable=ac>=0;
    } else {
        v.percent=value(doc,p,"pd.soc","bms_bmsStatus.soc",100);
        v.input=number(doc,p,"pd.wattsInSum",5000);
        if (v.input<0) {
            int grid=number(doc,p,"inv.inputWatts",5000),solar=number(doc,p,"mppt.inWatts",5000);
            int usb=number(doc,p,"pd.typecChaWatts",5000);
            if (grid>=0 && solar>=0) v.input=grid+solar+(usb>=0?usb:0);
        }
        v.output=number(doc,p,"pd.wattsOutSum",5000);
        int mode=number(doc,p,"bms_emsStatus.chgState",2);
        v.flow=mode==1?EF_CHARGE:mode==2?EF_DISCHARGE:mode;
        v.ac=number(doc,p,"mppt.cfgAcEnabled",1);
        cfg->boost=number(doc,p,"mppt.cfgAcXboost",1);
        cfg->hz=number(doc,p,"mppt.cfgAcOutFreq",60);
        cfg->volts=number(doc,p,"mppt.cfgAcOutVol",240);
        v.controllable=v.ac>=0 && cfg->boost>=0 && (cfg->hz==50 || cfg->hz==60) &&
            (cfg->volts==100 || cfg->volts==110 || cfg->volts==120 ||
             cfg->volts==220 || cfg->volts==230 || cfg->volts==240);
    }
    if (v.percent<0) return EF_DATA;
    if (v.flow==EF_UNKNOWN && v.input>=0 && v.output>=0) {
        v.estimated=1;
        int delta=v.input-v.output;
        v.flow=delta>5?EF_CHARGE:delta< -5?EF_DISCHARGE:EF_IDLE;
    }
    v.sample=s->sample+1; v.fetched=time(NULL); v.checked=pd_monotonic();
    *s=v;
    return EF_OK;
}
/* Never retain arbitrary server text. It may echo a serial or credentials. */
static int read_error(const Json *doc) {
    char msg[256];
    int result=EF_CLOUD;
    if (j_string(doc,j_get(doc,0,"message"),msg,sizeof(msg))) {
        for (char *p=msg;*p;p++) if (*p>='A' && *p<='Z') *p+='a'-'A';
        if (strstr(msg,"not allowed to get device info") || strstr(msg,"access denied") ||
            strstr(msg,"permission denied")) result=EF_DENIED;
        else if (strstr(msg,"invalid parameter")) result=EF_PARAMETER;
    }
    pd_wipe(msg,sizeof(msg));
    return result;
}
static int call(Job *j,Operation op,int target,Found *devices,RiverConfig *cfg) {
    Request req={.op=op}; char *body=NULL; Json doc={0};
    int *detail=target<0?&j->view.code:&j->view.station[target].code;
    *detail=0;
    if (!allowed(j)) return EF_WIFI;
    if (op==PUT_AC && (!cfg || target<0 || target!=j->action.target ||
        pd_monotonic()>=j->action.deadline)) return EF_CHANGED;
    int err=prepare(j,target,op==PUT_AC?cfg:NULL,&req);
    if (!err) err=transport(j,&req,&body);
    pd_wipe(&req,sizeof(req));
    if (!err && (!body || !j_parse(&doc,body,strlen(body)))) err=EF_DATA;
    if (!err) {
        int data=j_get(&doc,0,"data");
        double code;
        if (!j_number(&doc,j_get(&doc,0,"code"),&code) ||
            code< -999999999 || code>999999999 || (int)code!=code) err=EF_DATA;
        else if (code!=0) {
            /* Only a bounded number and a known local reason reach the UI. */
            *detail=(int)code;
            err=target<0?EF_AUTH:code==1006 && op!=PUT_AC?read_error(&doc):EF_CLOUD;
        }
        else if (target<0) err=discover(&doc,data,devices);
        else if (op!=PUT_AC) {
            EfStation *s=&j->view.station[target];
            err=quota(&doc,data,target,s,cfg);
            if (!err && op==POST_READ) s->controllable=0;
        }
    }
    j_free(&doc);
    if (body) { pd_wipe(body,strlen(body)); free(body); }
    return err;
}
static int read_station(Job *j,int i,RiverConfig *cfg) {
    /* Keep preflight and readback strictly on the full snapshot path. */
    if (i!=EF_RIVER || j->action.target!=EF_READ) return call(j,GET_ALL,i,NULL,cfg);
    EfStation *s=&j->view.station[i];
    if (j->river_mode==RIVER_LIMITED) {
        int err=call(j,POST_READ,i,NULL,cfg);
        if (err && (s->code || err==EF_DATA)) j->river_mode=RIVER_FULL;
        return err;
    }
    int err=call(j,GET_ALL,i,NULL,cfg);
    if (s->code!=1006 || j->river_mode!=RIVER_AUTO || !allowed(j)) return err;
    /* The full and selected quota APIs are separate signed operations.
       Check only once per sign-in whether the narrower read is available.
       Keep the full-read diagnosis if neither operation yielded a sample. */
    int limited=call(j,POST_READ,i,NULL,cfg);
    if (!limited) { j->river_mode=RIVER_LIMITED; return EF_OK; }
    j->river_mode=RIVER_FULL;
    s->code=1006;
    return limited==EF_DENIED?EF_DENIED:err;
}
/* Optional read-only EcoFlow app account. This path is limited to normal
   account login and the signed-in user's device list. It has no command API. */
static int valid_login(const char *mail,const char *password) {
    if (!mail || !password || !*mail || !*password || !memchr(mail,0,EF_LOGIN_SIZE) ||
        !memchr(password,0,EF_LOGIN_SIZE)) return 0;
    for (const unsigned char *p=(const unsigned char *)mail; *p; p++)
        if (*p<=32 || *p=='"' || *p=='\\') return 0;
    const char *at=strchr(mail,'@');
    return at && at!=mail && at[1] && !strchr(at+1,'@');
}
static int valid_session(const RiverSession *r,const Account *a) {
    return r->eu==a->eu && valid_text(r->sn,SN_SIZE,1) && !strcmp(a->sn[EF_RIVER],r->sn) &&
        model(r->sn)==EF_RIVER && valid_text(r->token,sizeof(r->token),0) &&
        valid_login(r->email,r->password);
}

/* The account list groups stations by owner or household. Never use an
   alias, a matching prefix alone, or a different station's reported SoC. */
static int account_device(const Json *d,int node,const char *sn,int depth) {
    if (node<0 || depth>3) return -1;
    JToken t=d->tokens[node];
    if (t.type!=J_OBJECT && t.type!=J_ARRAY) return -1;
    int id=j_get(d,node,"sn");
    if (id>=0) return j_equal(d,id,sn)?node:-1;
    int match=-1;
    for (int k=node+1;k<t.next;) {
        int key=t.type==J_OBJECT?k++:-1;
        int found=-1;
        if (key>=0 && j_equal(d,key,sn) && d->tokens[k].type==J_OBJECT) {
            int explicit_id=j_get(d,k,"sn");
            if (explicit_id>=0 && !j_equal(d,explicit_id,sn)) return -2;
            found=k;
        } else if (d->tokens[k].type==J_ARRAY || ((depth==0 || t.type==J_ARRAY) && d->tokens[k].type==J_OBJECT)) {
            found=account_device(d,k,sn,depth+1);
        }
        if (found==-2 || (found>=0 && match>=0)) return -2;
        if (found>=0) match=found;
        k=d->tokens[k].next;
    }
    return match;
}
static int app_snapshot(const Json *d,int data,Job *j) {
    RiverSession *r=&j->river;
    int bound=j_get(d,data,"bound"),shared=j_get(d,data,"share");
    int p=account_device(d,bound,r->sn,0);
    if (p==-1) p=account_device(d,shared,r->sn,0);
    if (bound<0 && shared<0) p=account_device(d,data,r->sn,0);
    if (p<0) return EF_APP_MISSING;
    j->view.river_app=1;
    int online=j_get(d,p,"online"),flag;
    if (online>=0 && number(d,p,"online",1)!=1 &&
        !(j_bool(d,online,&flag) && flag)) return EF_OFFLINE;
    int fields=p;
    if (j_get(d,p,"soc")<0 && j_get(d,p,"pd.soc")<0) {
        int params=j_get(d,p,"params");
        if (params>=0) fields=params;
    }
    int pct=value(d,fields,"soc","pd.soc",100);
    if (pct<0) return EF_APP_EMPTY;
    EfStation *s=&j->view.station[EF_RIVER];
    EfStation v={.percent=pct,.ac=-1,.flow=EF_UNKNOWN,.sample=s->sample+1,
        .checked=pd_monotonic(),.fetched=time(NULL)};
    v.input=number(d,fields,"wattsInSum",5000);
    if (v.input<0) v.input=number(d,fields,"pd.wattsInSum",5000);
    v.output=number(d,fields,"wattsOutSum",5000);
    if (v.output<0) v.output=number(d,fields,"pd.wattsOutSum",5000);
    v.ac=number(d,fields,"mppt.cfgAcEnabled",1);
    if (v.input>=0 && v.output>=0) {
        int delta=v.input-v.output;
        v.estimated=1;
        v.flow=delta>5?EF_CHARGE:delta< -5?EF_DISCHARGE:EF_IDLE;
    }
    *s=v;
    return EF_OK;
}
static int account_call(Job *j,Operation op) {
    if (!allowed(j) || j->action.target!=EF_READ) return EF_WIFI;
    RiverSession *r=&j->river;
    Request req={.op=op};
    char *body=NULL;
    Json d={0};
    int err=EF_APP_FAILED;
    if (op==POST_LOGIN) {
        unsigned char encoded[4*((EF_LOGIN_SIZE+2)/3)+1];
        int bytes=EVP_EncodeBlock(encoded,(const unsigned char *)r->password,(int)strlen(r->password));
        int len=snprintf(req.body,sizeof(req.body),
            "{\"email\":\"%s\",\"password\":\"%s\",\"scene\":\"IOT_APP\",\"userType\":\"ECOFLOW\"}",
            r->email,encoded);
        pd_wipe(encoded,sizeof(encoded));
        if (bytes<=0 || len<=0 || len>=(int)sizeof(req.body)) goto done;
    } else if (op!=GET_ACCOUNT || !valid_session(r,&j->account)) goto done;
    snprintf(req.url,sizeof(req.url),"https://%s%s",j->account.eu?"api-e.ecoflow.com":"api.ecoflow.com",
             op==POST_LOGIN?"/auth/login":"/iot-service/user/device");
    err=transport(j,&req,&body);
    if (err) goto done;
    err=EF_APP_FAILED;
    if (!body || !j_parse(&d,body,strlen(body))) goto done;
    int code=number(&d,0,"code",999999999),data=j_get(&d,0,"data");
    if (code!=0) {
        if (code>0) j->view.station[EF_RIVER].code=code;
        if (op==GET_ACCOUNT && code==401) err=EF_AUTH;
        else if (op==GET_ACCOUNT && code==403) err=EF_APP_REFUSED;
        else if (op==POST_LOGIN && code>0 && code!=429 && !(code>=500 && code<600)) err=EF_APP_AUTH;
        goto done;
    }
    if (data<0) goto done;
    if (op==POST_LOGIN) {
        char token[sizeof(r->token)];
        if (j_string(&d,j_get(&d,data,"token"),token,sizeof(token)) &&
            valid_text(token,sizeof(token),0)) {
            pd_wipe(r->token,sizeof(r->token)); strcpy(r->token,token);
            err=EF_OK;
        }
        pd_wipe(token,sizeof(token));
    } else err=app_snapshot(&d,data,j);
done:
    j_free(&d);
    pd_wipe(&req,sizeof(req));
    if (body) { pd_wipe(body,strlen(body)); free(body); }
    return err;
}
static int read_account(Job *j) {
    RiverSession *r=&j->river;
    int initial=!j->view.river_app;
    if (r->blocked) return EF_APP_AUTH;
    int err=initial?EF_AUTH:account_call(j,GET_ACCOUNT);
    if (err==EF_AUTH && allowed(j)) {
        /* A saved session gets at most one renewal after a 401. */
        j->view.station[EF_RIVER].code=0;
        err=account_call(j,POST_LOGIN);
        if (!err) err=account_call(j,GET_ACCOUNT);
        if (err==EF_AUTH || err==EF_APP_AUTH) {
            r->blocked=1;
            err=EF_APP_AUTH;
        }
    }
    if (initial && !j->view.river_app) {
        pd_wipe(r,sizeof(*r));
        if (err!=EF_APP_MISSING && err!=EF_APP_AUTH && err!=EF_APP_REFUSED) err=EF_APP_FAILED;
    }
    return err;
}
static void run_job(Job *j) {
    Found devices[EF_COUNT]={0};
    EfAction a=j->action;
    j->view.error=call(j,GET_LIST,EF_READ,devices,NULL);
    int app=*j->river.email!=0;
    int first=0;
    if (j->view.error) {
        if (!app || a.target!=EF_READ) return;
        /* A developer service failure is local to DELTA in account mode. */
        EfStation *delta=&j->view.station[EF_DELTA];
        delta->error=j->view.error; delta->code=j->view.code;
        j->view.error=j->view.code=0;
        first=EF_RIVER;
    } else j->verified=1;
    for (int i=first;i<EF_COUNT;i++) {
        EfStation *s=&j->view.station[i];
        Found *f=&devices[i];
        char *bound=j->account.sn[i];
        if (app && i==EF_RIVER) {
            if (a.target==EF_READ) {
                s->code=s->controllable=0;
                if (j->view.river_app && f->matches==1 && !strcmp(bound,f->sn) && !f->online)
                    s->error=EF_OFFLINE;
                else s->error=read_account(j);
            }
            continue;
        }
        if (a.target<0 || a.target==i || f->matches!=1 || !f->online) s->code=0;
        if (!f->matches) { s->error=EF_MISSING; continue; }
        if (f->matches!=1) { s->error=EF_DUPLICATE; continue; }
        if (*bound && strcmp(bound,f->sn)) { s->error=EF_CHANGED; s->code=0; continue; }
        if (!*bound) strcpy(bound,f->sn);
        if (!f->online) { s->error=EF_OFFLINE; continue; }
        if (a.target>=0 && i!=a.target) continue;
        RiverConfig cfg={0};
        s->error=read_station(j,i,&cfg);
        if (a.target!=i || s->error) continue;
        if (!s->controllable || s->ac==a.enabled || s->sample!=a.sample+1 ||
            pd_monotonic()>=a.deadline || !allowed(j)) { s->error=EF_CHANGED; continue; }
        int err=call(j,PUT_AC,i,NULL,&cfg);
        /* Even a timeout may mean that the station received the PUT. */
        s->error=EF_UNCONFIRMED;
        if (!err && allowed(j)) {
            settle(j);
            if (!call(j,GET_ALL,i,NULL,&cfg) && s->ac==a.enabled) s->error=EF_OK;
            else s->error=EF_UNCONFIRMED;
        }
    }
}

/* Save independently of network discovery. The unchanged Account layout
   allows existing installations to keep their keys and station bindings. */
static int remember(const Account *a) {
    Account copy={0};
    int ok=pd_account_save(PD_ACCOUNT_ECOFLOW,a,sizeof(*a)) &&
        pd_account_load(PD_ACCOUNT_ECOFLOW,&copy,sizeof(copy)) && !memcmp(a,&copy,sizeof(copy));
    pd_wipe(&copy,sizeof(copy));
    return ok;
}
static void *worker(void *unused) {
    (void)unused;
    pthread_mutex_lock(&lock);
    while (running) {
        while (running && !queued) pthread_cond_wait(&wake,&lock);
        if (!running) break;
        Job job=current;
        queued=0;
        pthread_mutex_unlock(&lock);
        run_job(&job);
        pthread_mutex_lock(&lock);
        if (running && current.epoch==job.epoch) {
            if (!job.view.error && ((!current.verified && !current.view.saved) ||
                memcmp(&job.account,&current.account,sizeof(Account))))
                job.view.saved=remember(&job.account);
            if (job.view.river_app && (!current.view.river_app ||
                memcmp(&current.river,&job.river,sizeof(job.river)))) {
                job.view.river_saved=pd_account_save(PD_ACCOUNT_RIVER,&job.river,sizeof(job.river));
            }
            current.river=job.river;
            current.account=job.account; current.verified=job.verified;
            current.river_mode=job.river_mode;
            current.view=job.view;
            current.view.busy=0; current.view.revision++;
        }
        pd_wipe(&job,sizeof(job));
    }
    pthread_mutex_unlock(&lock);
    return NULL;
}
int ef_start(const char *base,const char *ca) {
    if (running) return 1;
    if (*ca=='/') snprintf(bundle,sizeof(bundle),"%s",ca);
    else snprintf(bundle,sizeof(bundle),"%s/%s",base,ca);
    Account *a=&current.account;
    if (pd_account_load(PD_ACCOUNT_ECOFLOW,a,sizeof(*a)) &&
        valid_text(a->access,sizeof(a->access),0) && valid_text(a->secret,sizeof(a->secret),0) &&
        (!*a->sn[0] || valid_text(a->sn[0],SN_SIZE,1)) &&
        (!*a->sn[1] || valid_text(a->sn[1],SN_SIZE,1)) && (a->eu==0 || a->eu==1)) {
        /* A restored key is still subject to fresh discovery before control. */
        current.view.linked=current.view.saved=1; current.view.eu=a->eu;
        if (pd_account_load(PD_ACCOUNT_RIVER,&current.river,sizeof(current.river)) &&
            valid_session(&current.river,a))
            current.view.river_app=current.view.river_saved=1;
        else pd_wipe(&current.river,sizeof(current.river));
    } else pd_wipe(a,sizeof(*a));
    running=paused=1; queued=0;
    if (pthread_create(&thread,NULL,worker,NULL)) { running=0; pd_wipe(&current,sizeof(current)); return 0; }
    return 1;
}
void ef_stop(void) {
    pthread_mutex_lock(&lock);
    int join=running;
    running=queued=0;
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
    if (join) pthread_join(thread,NULL);
    pd_wipe(&current,sizeof(current));
}
void ef_pause(int pause) {
    pthread_mutex_lock(&lock);
    paused=pause;
    if (pause) {
        queued=current.view.busy=0;
        current.epoch++; current.view.revision++;
        if (!current.view.river_app) pd_wipe(&current.river,sizeof(current.river));
        for (int i=0;i<EF_COUNT;i++) current.view.station[i].controllable=0;
    }
    pthread_mutex_unlock(&lock);
}
void ef_snapshot(EfView *view) {
    pthread_mutex_lock(&lock); *view=current.view; pthread_mutex_unlock(&lock);
}
int ef_login(const char *key,const char *secret,int eu) {
    if (!valid_text(key,EF_KEY_SIZE,0) || !valid_text(secret,EF_KEY_SIZE,0)) return 0;
    pthread_mutex_lock(&lock);
    int ok=running && !paused && !current.view.linked;
    if (ok) {
        strcpy(current.account.access,key); strcpy(current.account.secret,secret);
        current.account.eu=current.view.eu=!!eu;
        current.view.saved=remember(&current.account);
        current.view.linked=1; current.view.revision++;
    }
    pthread_mutex_unlock(&lock);
    return ok;
}
int ef_river_login(const char *email,const char *password) {
    if (!valid_login(email,password) || pd_network_blocked()) return 0;
    pthread_mutex_lock(&lock);
    EfView *v=&current.view;
    const char *sn=current.account.sn[EF_RIVER];
    int ok=running && !paused && v->linked && !v->busy && !v->river_app &&
        !*current.river.email && model(sn)==EF_RIVER;
    if (ok) {
        current.view.station[EF_RIVER]=(EfStation){0};
        strcpy(current.river.email,email);
        strcpy(current.river.password,password);
        strcpy(current.river.sn,sn);
        current.river.eu=current.account.eu;
        v->station[EF_RIVER].controllable=0;
        v->revision++;
    }
    pthread_mutex_unlock(&lock);
    return ok;
}
void ef_river_logout(void) {
    pthread_mutex_lock(&lock);
    current.epoch++; current.view.revision++;
    queued=current.view.busy=0;
    current.view.river_app=current.view.river_saved=0;
    pd_wipe(&current.river,sizeof(current.river));
    current.view.station[EF_RIVER]=(EfStation){0};
    current.river_mode=RIVER_AUTO;
    pd_account_forget(PD_ACCOUNT_RIVER);
    pthread_mutex_unlock(&lock);
}
void ef_logout(void) {
    pthread_mutex_lock(&lock);
    unsigned epoch=current.epoch+1,revision=current.view.revision+1;
    pd_wipe(&current,sizeof(current));
    current.epoch=epoch; current.view.revision=revision;
    queued=0;
    pd_account_forget(PD_ACCOUNT_ECOFLOW);
    pd_account_forget(PD_ACCOUNT_RIVER);
    pthread_mutex_unlock(&lock);
}
int ef_dispatch(EfAction a,int wifi) {
    if (pd_network_blocked() || a.target<EF_READ || a.target>=EF_COUNT) return 0;
    pthread_mutex_lock(&lock);
    EfView *v=&current.view;
    int ok=running && !paused && !v->busy && v->linked;
    if (ok && a.target>=0) {
        const EfStation *s=v->station+a.target;
        double now=pd_monotonic(),age=now-s->checked;
        ok=!(a.target==EF_RIVER && *current.river.email) &&
            current.verified && *current.account.sn[a.target] && !v->error && !s->error &&
            s->controllable && s->sample==a.sample && s->ac==!a.enabled &&
            (a.enabled==0 || a.enabled==1) && age>=0 && age<EF_MAX_AGE &&
            a.deadline>now && a.deadline<=now+30;
    }
    if (ok) {
        v->revision++;
        if (!wifi) {
            v->error=EF_WIFI; v->code=0;
            if (!v->river_app) pd_wipe(&current.river,sizeof(current.river));
        }
        else {
            current.action=a; queued=v->busy=1;
            pthread_cond_broadcast(&wake);
        }
    }
    pthread_mutex_unlock(&lock);
    return ok;
}
