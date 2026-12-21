#define _POSIX_C_SOURCE 200809L
#include "dashboard.h"
#include "json.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int index_of(const RateHistory *h,const char *date) {
    if (!date[0]) return -1;
    for (int i=0;i<PD_DAYS;i++) if (!strcmp(date,h->dates[i])) return i;
    return -1;
}

/* Walk local calendar days at noon, including clock changes and leap days. */
void pd_history_align(RateHistory *h,time_t wall) {
    struct tm day;
    char today[11];
    if (!localtime_r(&wall,&day) || !strftime(today,sizeof(today),"%d.%m.%Y",&day)
        || !strcmp(today,h->dates[PD_DAYS-1])) return;
    RateHistory shifted={0};
    day.tm_hour=12; day.tm_min=day.tm_sec=0;
    day.tm_mday-=PD_DAYS-1;
    for (int i=0;i<PD_DAYS;i++,day.tm_mday++) {
        day.tm_isdst=-1;
        if (mktime(&day)==(time_t)-1 ||
            !strftime(shifted.dates[i],11,"%d.%m.%Y",&day)) return;
        int k=index_of(h,shifted.dates[i]);
        if (k>=0) for (int c=0;c<2;c++) shifted.value[c][i]=h->value[c][k];
    }
    *h=shifted;
}
void pd_history_current(RateHistory *h,const Rates *rates) {
    for (int c=0;c<2;c++) {
        int i=index_of(h,rates->date[c]);
        if (i>=0 && rates->official[c]>0 && rates->official[c]<=10000)
            h->value[c][i]=rates->official[c];
    }
}
int pd_history_query(const RateHistory *h,int currency,char *url,size_t capacity) {
    if (currency<0 || currency>1) return 0;
    int a=0,b=PD_DAYS-1;
    while (a<PD_DAYS && h->value[currency][a]>0) a++;
    if (a==PD_DAYS) return 0;
    while (b>a && h->value[currency][b]>0) b--;
    const char *start=h->dates[a], *end=h->dates[b];
    if (!start[0] || !end[0]) return 0;
    int n=snprintf(url,capacity,
        "https://bank.gov.ua/NBU_Exchange/exchange_site?start=%.4s%.2s%.2s&end=%.4s%.2s%.2s"
        "&valcode=%s&sort=exchangedate&order=asc&json",
        start+6,start+3,start,end+6,end+3,end,currency?"eur":"usd");
    return n>0 && (size_t)n<capacity;
}
int pd_history_parse(RateHistory *h,int currency,const char *body) {
    Json j; double incoming[PD_DAYS]={0};
    if (!body || currency<0 || currency>1 || !j_parse(&j,body,strlen(body))) return 0;
    int count=j.tokens[0].count;
    int ok=j.tokens[0].type==J_ARRAY && count>0 && count<=PD_DAYS;
    for (int i=0;ok && i<count;i++) {
        int row=j_at(&j,0,i);
        char date[11]; double rate;
        int field=j_get(&j,row,"rate_per_unit");
        if (field<0) field=j_get(&j,row,"rate");
        if (!j_equal(&j,j_get(&j,row,"cc"),currency?"EUR":"USD") ||
            !j_string(&j,j_get(&j,row,"exchangedate"),date,sizeof(date)) ||
            !j_number(&j,field,&rate) || rate<=0 || rate>10000) { ok=0; break; }
        int k=index_of(h,date);
        if (k<0 || incoming[k]) { ok=0; break; }
        incoming[k]=rate;
    }
    j_free(&j);
    if (ok) for (int i=0;i<PD_DAYS;i++)
        if (incoming[i]) h->value[currency][i]=incoming[i];
    return ok;
}
static int cache_name(char path[768],const char *dir) {
    int n=snprintf(path,768,"%s/nbu-history-v1.txt",dir);
    return n>0 && n<768;
}
int pd_history_load(RateHistory *h,const char *dir,time_t wall) {
    char path[768],date[11]; RateHistory loaded={0};
    pd_history_align(&loaded,wall);
    *h=loaded;
    if (!cache_name(path,dir)) return 0;
    FILE *file=fopen(path,"rb");
    if (!file) return 0;
    int n;
    for (n=0;n<PD_DAYS;n++) {
        double usd,eur;
        if (fscanf(file,"%10s %lf %lf",date,&usd,&eur)!=3 ||
            !(usd>=0 && usd<=10000 && eur>=0 && eur<=10000)) break;
        int k=index_of(&loaded,date);
        if (k>=0) { loaded.value[0][k]=usd; loaded.value[1][k]=eur; }
    }
    fclose(file);
    if (n!=PD_DAYS) return 0;
    *h=loaded;
    return 1;
}
int pd_history_save(const RateHistory *h,const char *dir) {
    char path[768],tmp[780];
    if (!cache_name(path,dir)) return 0;
    snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    FILE *file=fopen(tmp,"wb");
    if (!file) return 0;
    int ok=1;
    for (int i=0;i<PD_DAYS && ok;i++)
        ok=fprintf(file,"%s %.6f %.6f\n",h->dates[i],h->value[0][i],h->value[1][i])>0;
    if (fclose(file)) ok=0;
    if (ok && !rename(tmp,path)) return 1;
    unlink(tmp);
    return 0;
}
