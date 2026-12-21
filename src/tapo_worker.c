/* Two independent workers keep a missing plug from blocking the lamp. */
#define _POSIX_C_SOURCE 200809L
#include "tapo_private.h"
#include "json.h"
#include "accounts.h"
#include <stdio.h>
#include <string.h>
#include <pthread.h>

typedef struct {
    pthread_t thread;
    int slot,started,pending,remembered;
    TapoAction action;
    double expires;
    TapoSession session;
    char initial[512];
} Worker;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake=PTHREAD_COND_INITIALIZER;
static Worker workers[TAP_COUNT];
static TapoAuth auth;
static TapoState state;
static int paused,stopping,started;
static unsigned generation;
static char path[512],temp[520];

/* Bind each saved login to the verified slot, address, transport and
   device ID. Handshakes always start from scratch, with fresh nonces. */
typedef struct {
    char ip[16],identity[96];
    int protocol;
    TapoAuth material;
} SavedTapo;
static int record_slot(int i) { return i==TAP_BULB?PD_ACCOUNT_L530:PD_ACCOUNT_P115; }

static int load_login(int i,const TapoDevice *d,SavedTapo *r) {
    if (!*d->ip || !d->protocol || !pd_account_load(record_slot(i),r,sizeof(*r))) return 0;
    return !r->ip[15] && !strcmp(r->ip,d->ip) && r->protocol==d->protocol &&
           *r->identity && !r->identity[95] && *r->material.terminal && !r->material.terminal[24] &&
           !r->material.user[59] && !r->material.password[59] && !r->material.initial[511];
}
static void restore_logins(void) {
    for (int i=0;i<TAP_COUNT;i++) {
        TapoDevice *d=&state.devices[i];
        SavedTapo r={0};
        if (load_login(i,d,&r)) {
            strcpy(workers[i].session.identity,r.identity);
            workers[i].remembered=1;
            d->probed=1;
            state.signed_in=1;
        }
        pd_wipe(&r,sizeof(r));
    }
    if (state.signed_in) for (int i=0;i<TAP_COUNT;i++) {
        TapoDevice *d=&state.devices[i];
        if (*d->ip && !d->probed) d->error=TAP_AUTH;
    }
}
static void save_login(Worker *w,const TapoDevice *d,const TapoAuth *a) {
    if (w->remembered || !*w->session.identity) return;
    SavedTapo r={0};
    strcpy(r.ip,d->ip); r.protocol=d->protocol;
    strcpy(r.identity,w->session.identity);
    strcpy(r.material.terminal,a->terminal);
    if (d->protocol==TAP_KLAP) memcpy(r.material.klap,a->klap,sizeof(a->klap));
    if (d->protocol==TAP_AES) strcpy(r.material.user,a->user);
    if (d->protocol==TAP_AES || (d->protocol==TAP_TPAP && !w->session.needs_pair)) strcpy(r.material.password,a->password);
    if (d->protocol==TAP_TPAP && w->session.needs_pair) strcpy(r.material.initial,a->initial);
    w->remembered=pd_account_save(record_slot(w->slot),&r,sizeof(r))?1:-1;
    pd_wipe(&r,sizeof(r));
}

static void read_config(void) {
    FILE *f=fopen(path,"rb");
    if (!f) return;
    char buf[512];
    size_t n=fread(buf,1,sizeof(buf),f);
    fclose(f);
    Json j;
    if (n==sizeof(buf) || !j_parse(&j,buf,n)) return;
    for (int i=0;i<TAP_COUNT;i++) {
        int key=j_get(&j,0,i?"plug":"bulb");
        char ip[16];
        double proto;
        TapoDevice *d=&state.devices[i];
        if (j_string(&j,j_get(&j,key,"ip"),ip,sizeof(ip)) && tapo_valid_address(ip) &&
            (!i || strcmp(ip,state.devices[0].ip))) {
            strcpy(d->ip,ip);
            if (j_number(&j,j_get(&j,key,"protocol"),&proto) && (proto==TAP_KLAP || proto==TAP_AES || proto==TAP_TPAP))
                d->protocol=(int)proto;
        }
    }
    j_free(&j);
}
static int save_config(void) {
    FILE *f=fopen(temp,"wb");
    if (!f) return 0;
    TapoDevice *d=state.devices;
    int n=fprintf(f,"{\"bulb\":{\"ip\":\"%s\",\"protocol\":%d},\"plug\":{\"ip\":\"%s\",\"protocol\":%d}}\n",
                  d[0].ip,d[0].protocol,d[1].ip,d[1].protocol);
    return fclose(f)==0 && n>0 && !rename(temp,path);
}
int tapo_current(unsigned g) {
    pthread_mutex_lock(&mutex);
    int valid=!paused && !stopping && g==generation;
    pthread_mutex_unlock(&mutex);
    return valid;
}
static void *run(void *context) {
    Worker *w=context;
    pthread_mutex_lock(&mutex);
    int i=w->slot;
    while (!stopping) {
        while (!w->pending && !stopping) pthread_cond_wait(&wake,&mutex);
        if (stopping) break;
        w->pending=0;
        TapoDevice *d=&state.devices[i],next=*d;
        TapoAction a=w->action;
        TapoSession session=w->session;
        TapoAuth credentials=auth;
        memcpy(credentials.initial,w->initial,sizeof(w->initial));
        pd_wipe(w->initial,sizeof(w->initial));
        int login_ok=1;
        if (w->remembered==1 && a.kind!=TAP_PROBE) {
            if (session.active) strcpy(credentials.terminal,session.terminal);
            else {
                SavedTapo r={0};
                login_ok=load_login(i,d,&r) && !strcmp(session.identity,r.identity);
                if (login_ok) credentials=r.material;
                pd_wipe(&r,sizeof(r));
            }
        }
        unsigned g=generation;
        double expires=w->expires;
        pthread_mutex_unlock(&mutex);
        int rc=login_ok?tapo_exchange(i,&next,&session,&credentials,a,g,expires):TAP_AUTH;
        pthread_mutex_lock(&mutex);
        if (g==generation) {
            w->session=session;
            if (tapo_requires_login(rc)) {
                pd_account_forget(record_slot(i));
                w->remembered=0;
            }
            if (a.kind==TAP_PROBE) {
                int changed=d->protocol!=next.protocol;
                *d=next;
                if (changed && !save_config()) rc=TAP_INTERNAL;
            } else if (!rc) {
                strcpy(w->session.terminal,credentials.terminal);
                save_login(w,&next,&credentials);
                *d=next; d->valid=1; d->sample++;
                d->fetched=time(NULL); d->checked=pd_monotonic();
            }
            d->busy=0; d->error=rc; state.revision++;
        }
        pd_wipe(&credentials,sizeof(credentials));
        pd_wipe(&session,sizeof(session));
    }
    pthread_mutex_unlock(&mutex);
    return NULL;
}
static void cancel(int logout) {
    generation++;
    for (int i=0;i<TAP_COUNT;i++) {
        Worker *w=&workers[i];
        TapoDevice *d=&state.devices[i];
        if (d->busy) {
            w->session.active=0;
            d->error=TAP_EXPIRED;
        }
        d->busy=w->pending=0;
        pd_wipe(w->initial,sizeof(w->initial));
        if (logout) {
            w->remembered=0;
            pd_wipe(&w->session,sizeof(w->session));
            d->valid=d->probed=d->error=0;
            d->klap_http=d->aes_http=d->tpap_http=0;
        }
    }
    if (logout) {
        state.signed_in=0; pd_wipe(&auth,sizeof(auth));
    }
    state.revision++;
}
int tapo_start(const char *dir) {
    if (!dir || snprintf(path,sizeof(path),"%s/tapo.json",dir)>=(int)sizeof(path)) return 0;
    snprintf(temp,sizeof(temp),"%s.tmp",path);
    memset(&state,0,sizeof(state)); memset(workers,0,sizeof(workers));
    read_config();
    restore_logins();
    paused=1; stopping=0; started=1;
    for (int i=0;i<TAP_COUNT;i++) {
        workers[i].slot=i;
        if (pthread_create(&workers[i].thread,NULL,run,&workers[i])) { tapo_stop(); return 0; }
        workers[i].started=1;
    }
    return 1;
}
void tapo_stop(void) {
    pthread_mutex_lock(&mutex);
    stopping=paused=1; started=0; cancel(1);
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&mutex);
    for (int i=0;i<TAP_COUNT;i++) if (workers[i].started) {
        pthread_join(workers[i].thread,NULL); workers[i].started=0;
    }
}
void tapo_pause(int value) {
    pthread_mutex_lock(&mutex);
    if (value && !paused) cancel(0);
    paused=value;
    pthread_mutex_unlock(&mutex);
}
void tapo_logout(void) {
    pthread_mutex_lock(&mutex);
    cancel(1);
    for (int i=0;i<TAP_COUNT;i++) pd_account_forget(record_slot(i));
    pthread_mutex_unlock(&mutex);
}
int tapo_login(const char *user,const char *password) {
    pthread_mutex_lock(&mutex);
    int ok=started && !paused && !state.signed_in && !state.devices[0].busy && !state.devices[1].busy &&
           user && password && strlen(user)<=255 && strlen(password)<=255 &&
           (state.devices[0].probed || state.devices[1].probed) && tapo_authorize(&auth,user,password);
    if (ok) {
        /* Some bulbs ask for the account pair as PBKDF2 input. Consume it
           once, sealing it only for devices that require this profile. */
        for (int i=0;i<TAP_COUNT;i++) if (state.devices[i].probed && state.devices[i].protocol==TAP_TPAP)
            snprintf(workers[i].initial,sizeof(workers[i].initial),"%s/%s",user,password);
        state.signed_in=1; state.revision++;
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
int tapo_address(int slot,const char *address) {
    if (slot<0 || slot>=TAP_COUNT || !address) return 0;
    if (!strcmp(address,"0")) address="";
    if (*address && !tapo_valid_address(address)) return 0;
    pthread_mutex_lock(&mutex);
    TapoDevice *d=&state.devices[slot];
    int ok=started && !paused && !state.signed_in && !d->busy &&
           (!*address || strcmp(address,state.devices[1-slot].ip));
    if (ok) {
        TapoDevice old=*d;
        memset(d,0,sizeof(*d)); strcpy(d->ip,address);
        if (!save_config()) { *d=old; ok=0; }
        else pd_account_forget(record_slot(slot));
        state.revision++;
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
void tapo_snapshot(TapoState *out) {
    pthread_mutex_lock(&mutex); *out=state; pthread_mutex_unlock(&mutex);
}
int tapo_dispatch(int i,TapoAction a,int connected) {
    if (i<0 || i>=TAP_COUNT || a.kind<0 || a.kind>TAP_LEVEL) return 0;
    pthread_mutex_lock(&mutex);
    TapoDevice *d=&state.devices[i];
    double now=pd_monotonic();
    int ok=started && !paused && !d->busy && *d->ip &&
           (a.kind==TAP_PROBE ? !state.signed_in || !d->probed : state.signed_in && d->probed);
    if (a.kind!=TAP_PROBE && tapo_requires_login(d->error)) ok=0;
    if (a.kind>=TAP_LIVE) ok=ok && d->valid && !d->error && d->sample==a.sample;
    if (a.kind==TAP_LIVE) ok=ok && i==TAP_PLUG;
    if (a.kind>=TAP_POWER) ok=ok && now>=d->checked && now-d->checked<=120;
    if (a.kind==TAP_POWER) ok=ok && (a.value==0 || a.value==1) && a.value!=d->on;
    if (a.kind==TAP_LEVEL) ok=ok && i==TAP_BULB && d->on && a.value>=1 && a.value<=100;
    if (ok) {
        if (!connected) {
            pd_wipe(workers[i].initial,sizeof(workers[i].initial));
            d->error=TAP_WIFI;
            if (a.kind==TAP_PROBE) d->probed=0;
        } else {
            Worker *w=&workers[i];
            w->action=a; w->pending=d->busy=1; w->expires=now+12;
            pthread_cond_broadcast(&wake);
        }
        state.revision++;
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
