#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "dashboard.h"
#include "ariston.h"
#include "accounts.h"
#include <curl/curl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__GLIBC__) && !defined(PD_TEST_TRANSPORT)
#include <resolv.h>
#endif

/* Disk slot 6 is the v0.4.3 NBU archive. Telemetry never goes into the session store. */
#define PREVIOUS_NBU 6
#define DTEK_PAGE "https://www.dtek-kem.com.ua/ua/shutdowns"
#define DTEK_COPY "https://raw.githubusercontent.com/uapowerguardkit/outage-data-ua/main/data/kyiv.json"
#define DTEK_ADDRESS "https://www.dtek-kem.com.ua/ua/ajax"
#define MAX_BODY (1024U * 1024U)
typedef struct { char *data; size_t length; } Buffer;
static Config cfg;
static State state;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t threads[PD_PROVIDERS];
static int thread_ids[PD_PROVIDERS], started, stopping, paused;
enum { READ_CLOSED, READ_READY, READ_SENT };
static int once;
static Schedule plan;
static unsigned pending, running;
/* A manual check should wake only the alert thread. */
static pthread_cond_t wake[PD_PROVIDERS] = {
    [PD_WEATHER]=PTHREAD_COND_INITIALIZER, [PD_AIR]=PTHREAD_COND_INITIALIZER, [PD_HEATER]=PTHREAD_COND_INITIALIZER,
    [PD_NBU]=PTHREAD_COND_INITIALIZER, [PD_BANK]=PTHREAD_COND_INITIALIZER,
    [PD_ALERT]=PTHREAD_COND_INITIALIZER, [PD_OUTAGES]=PTHREAD_COND_INITIALIZER
};
static unsigned retries;
static double retry_at[PD_PROVIDERS];
static int failures[PD_PROVIDERS];
static unsigned alert_generation, next_map_id;
static AlertMap *alert_map;
static char app_dir[512], ca_path[768];
static unsigned cache_key;
static AristonSession heater_session;
typedef struct { char email[256], password[256]; } Login;
static Login heater_login;
static unsigned heater_generation, worker_generation, heater_sample;
static int heater_command=-1, heater_detail_open;
static double command_until;
int pd_ssl_init(void);
void pd_ssl_cleanup(void);

#ifdef PD_TEST_TRANSPORT
extern time_t pd_test_wall(void);
#define network_wall() pd_test_wall()
#else
#define network_wall() time(NULL)
#endif

/* Check again at the transport boundary. A multi-step request can cross
   the start time while the UI is asleep or waiting for a Wi-Fi connection. */
static int blocked_locked(void) {
    return stopping || paused || pd_quiet_at(&cfg.prefs,network_wall());
}
/* Only a user-initiated read may bypass quiet hours. The normal scheduler,
   sign-in UI and device commands always use blocked_locked(). */
static int read_blocked_locked(void) { return stopping || (!once && blocked_locked()); }
int pd_network_once(int enable) {
    pthread_mutex_lock(&mutex);
    int allowed=enable && !once && started && !stopping && paused && !pending && !running &&
                heater_command<0 && pd_quiet_at(&cfg.prefs,network_wall());
    if (allowed) once=READ_READY;
    if (!enable) once=READ_CLOSED;
    pthread_mutex_unlock(&mutex);
    return allowed;
}
int pd_network_blocked(void) {
    pthread_mutex_lock(&mutex);
    int blocked=read_blocked_locked();
    pthread_mutex_unlock(&mutex);
    return blocked;
}

#ifdef PD_TEST_TRANSPORT
extern double pd_test_monotonic(void);
#define pd_monotonic pd_test_monotonic
extern char *pd_test_ariston(const char *url,const char *post,const char *token,int *error);
extern char *pd_test_address(const char *url,const char *post,const char *token,int *error);
extern char *pd_test_download(const char *url, int *error);
extern unsigned char *pd_test_map(const char *url,size_t *length,int *error);
#else
static size_t receive(void *ptr, size_t size, size_t count, void *context) {
    Buffer *b = context; size_t length; char *data;
    if (size && count > MAX_BODY / size) return 0;
    length = size * count;
    if (b->length + length > MAX_BODY) return 0;
    data = realloc(b->data, b->length + length + 1); if (!data) return 0;
    b->data = data; memcpy(b->data + b->length, ptr, length); b->length += length; b->data[b->length] = 0;
    return length;
}
static int cancelled(void *unused, double a, double b, double c, double d) {
    (void)unused; (void)a; (void)b; (void)c; (void)d;
    return pd_network_blocked();
}
/* Each client belongs to a single worker. Reuse the TLS connection within
   a DTEK address lookup. Cookies are discarded at the end of the batch. */
static CURL *alert_client, *outage_client;
static char *fetch_body(const char *url,int provider,int *error,size_t *length,
                        const char *post,const char *token) {
    CURL **shared = provider==PD_ALERT ? &alert_client : provider==PD_OUTAGES ? &outage_client : NULL;
    CURL *curl = shared ? *shared : NULL; CURLcode result; Buffer b = {0}; long status = 0;
    if (shared) *shared=NULL;
    if (!curl) curl=curl_easy_init();
    if (!curl) { *error=CURLE_FAILED_INIT; return NULL; }
    int address=provider==PD_OUTAGES && post;
    if (provider==PD_OUTAGES) {
        curl_easy_setopt(curl,CURLOPT_COOKIEFILE,"");
        if (address) curl_easy_setopt(curl,CURLOPT_REFERER,DTEK_PAGE);
    }
#if defined(__GLIBC__)
    /* Each persistent worker can retain a resolver from before DHCP or sleep. */
    (void)res_init();
#endif
    struct curl_slist *headers=NULL;
    if (post || token) {
        char auth[4150];
        struct curl_slist *list=NULL;
        if (token) {
            snprintf(auth,sizeof(auth),address?"X-CSRF-Token: %s":"ar.authToken: %s",token);
            list=curl_slist_append(NULL,auth);
            pd_wipe(auth,sizeof(auth));
            if (!list) { curl_easy_cleanup(curl); *error=CURLE_FAILED_INIT; return NULL; }
        }
        if (address) {
            struct curl_slist *more=curl_slist_append(list,"X-Requested-With: XMLHttpRequest");
            if (!more) {
                curl_slist_free_all(list); curl_easy_cleanup(curl); *error=CURLE_FAILED_INIT; return NULL;
            }
            list=more;
        }
        headers=post ? curl_slist_append(list,address?"Content-Type: application/x-www-form-urlencoded":
                                               "Content-Type: application/json") : list;
        if (!headers) {
            curl_slist_free_all(list); curl_easy_cleanup(curl);
            *error=CURLE_FAILED_INIT; return NULL;
        }
        if (curl_easy_setopt(curl,CURLOPT_HTTPHEADER,headers)!=CURLE_OK ||
            (post && curl_easy_setopt(curl,CURLOPT_POSTFIELDS,post)!=CURLE_OK)) {
            curl_easy_cleanup(curl); curl_slist_free_all(headers);
            *error=CURLE_FAILED_INIT;
            return NULL;
        }
    }
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "PocketDash/0.7.5 (PocketBook 626 personal dashboard)");
    if (provider==PD_OUTAGES) curl_easy_setopt(curl,CURLOPT_ACCEPT_ENCODING,"");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &b);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (provider==PD_ALERT || provider==PD_OUTAGES || headers) ? 10L : 6L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, provider==PD_OUTAGES ? 25L : (provider==PD_ALERT || headers) ? 15L : 12L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 100L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 10L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    int have_ca=access(ca_path,R_OK)==0;
    if (have_ca) curl_easy_setopt(curl, CURLOPT_CAINFO, ca_path);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, cancelled);
    result = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (shared && result==CURLE_OK && !address) {
        *shared=curl;
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)NULL);
    }
    else {
        curl_easy_cleanup(curl);
        if (shared) *shared=NULL;
    }
    curl_slist_free_all(headers);
    /* A write may acknowledge with 204. A subsequent GET confirms the change. */
    if (provider==PD_HEATER && post && token && result==CURLE_OK && status>=200 && status<300) {
        if (!b.data) b.data=calloc(1,1);
        if (!b.data) *error=PD_ERR_EMPTY;
        return b.data;
    }
    if (result!=CURLE_OK || status!=200 || !b.length) {
        *error=result!=CURLE_OK ? (int)result : status!=200 && status ? -(int)status : PD_ERR_EMPTY;
        if (!have_ca && (*error==60 || *error==77)) *error=PD_ERR_CA;
        if (post || token) pd_wipe(b.data,b.length);
        free(b.data);
        return NULL;
    }
    if (length) *length=b.length;
    return b.data;
}
#endif

/* Measure the union of transfer intervals. Simultaneous providers do not
   multiply the elapsed time. This is not a Wi-Fi radio uptime counter. */
static unsigned in_flight;
static double started_at;
static char *transfer(const char *url,int provider,int *error,size_t *length,
                      const char *post,const char *token) {
    pthread_mutex_lock(&mutex);
    if (read_blocked_locked() || (once && provider==PD_HEATER && post && token)) {
        pthread_mutex_unlock(&mutex); *error=CURLE_ABORTED_BY_CALLBACK; return NULL;
    }
    if (provider==PD_HEATER && (post || token) && worker_generation!=heater_generation) {
        pthread_mutex_unlock(&mutex); *error=CURLE_ABORTED_BY_CALLBACK; return NULL;
    }
    if (provider==PD_HEATER && post && token && pd_monotonic()>command_until) {
        pthread_mutex_unlock(&mutex); *error=PD_ERR_POWER_UNCONFIRMED; return NULL;
    }
    if (!in_flight++) started_at=pd_monotonic();
    state.requests++;
    if (provider==PD_ALERT && !length) state.alert_checks++;
    pthread_mutex_unlock(&mutex);
#ifdef PD_TEST_TRANSPORT
    char *data=(provider==PD_OUTAGES && post)?pd_test_address(url,post,token,error):
               (post||token) ? pd_test_ariston(url,post,token,error) :
               length ? (char *)pd_test_map(url,length,error) : pd_test_download(url,error);
#else
    char *data=fetch_body(url,provider,error,length,post,token);
#endif
    pthread_mutex_lock(&mutex);
    if (!--in_flight) state.transfer_seconds+=pd_monotonic()-started_at;
    pthread_mutex_unlock(&mutex);
    return data;
}
static char *request(const char *url,int provider,int *error,size_t *length) {
    return transfer(url,provider,error,length,NULL,NULL);
}
static char *ariston_request(const char *url,const char *post,const char *token,int *error) {
    return transfer(url,PD_HEATER,error,NULL,post,token);
}
static char *download(const char *url,int provider,int *error) {
    return request(url,provider,error,NULL);
}

/* Map and status belong to a single user-initiated check. Never reuse an
   earlier image with a new status. A map failure leaves the text usable. */
static void load_alert_map(unsigned generation) {
    const char *url="https://ubilling.net.ua/aerialalerts/?map=rednight";
    size_t len=0;
    int error=PD_ERR_DATA;
#ifndef PD_TEST_TRANSPORT
    /* Consecutive requests over a reused connection can elicit HTTP 429.
       Space the two calls in this worker only. Never start a retry timer. */
    struct timespec pause={1,50000000};
    nanosleep(&pause,NULL);
#endif
    pthread_mutex_lock(&mutex);
    int cancel=read_blocked_locked() || generation!=alert_generation;
    pthread_mutex_unlock(&mutex);
    if (cancel) return;
    unsigned char *png=(unsigned char *)request(url,PD_ALERT,&error,&len);
    AlertMap *map=pd_decode_map(png,len);
    free(png);
    pthread_mutex_lock(&mutex);
    if (generation==alert_generation && !read_blocked_locked()) {
        free(alert_map);
        alert_map=map;
        state.map_id=map ? ++next_map_id : 0;
        state.map_error=map ? 0 : error;
        state.revision++;
    } else free(map);
    pthread_mutex_unlock(&mutex);
}
int pd_network_map(unsigned id,unsigned char *pixels,int w,int h,int night) {
    pthread_mutex_lock(&mutex);
    int ok=id && id==state.map_id && pd_render_map(alert_map,pixels,w,h,night);
    pthread_mutex_unlock(&mutex);
    return ok;
}
static void cache_path(char *out, size_t size, int id, int temporary) {
    snprintf(out, size, "%s/cache-%08x-%d.json%s", app_dir, cache_key, id, temporary ? ".tmp" : "");
}
static void save_cache(int id, const char *data, time_t fetched) {
    char path[768], temp[768]; FILE *file; int ok;
    if (id == PD_ALERT || id == PD_HEATER) return;
    cache_path(path, sizeof(path), id, 0); cache_path(temp, sizeof(temp), id, 1);
    file = fopen(temp, "wb"); if (!file) return;
    ok = fprintf(file, "%ld\n", (long)fetched) > 0 && fwrite(data, 1, strlen(data), file) == strlen(data);
    if (fclose(file)) ok = 0;
    if (ok && id == PD_NBU && state.prior_at) {
        char previous[768]; long old;
        file = fopen(path, "rb");
        if (file) {
            int roll = fscanf(file, "%ld", &old) == 1 && old == state.prior_at;
            fclose(file);
            cache_path(previous, sizeof(previous), PREVIOUS_NBU, 0);
            if (roll) rename(path, previous);
        }
    }
    if (ok) rename(temp, path); else unlink(temp);
}
static int apply(int id, const char *body, time_t fetched, int cached, unsigned generation,
                 const char *group, const Outages *board) {
    Weather weather; Air air; Rates rates; Outages outages; char alert = '?'; time_t alert_cached_at = 0, changed = 0; int ok = 0;
    memset(&rates, 0, sizeof(rates));
    if (id == PD_WEATHER) ok = pd_parse_weather(body, &weather);
    else if (id == PD_AIR) ok = pd_parse_air(body, &air);
    else if (id == PD_NBU) ok = pd_parse_nbu(body, &rates);
    else if (id == PD_BANK) ok = pd_parse_bank(body, &rates);
    else if (id == PD_ALERT) ok = pd_parse_alert(body, cfg.alert_region, &alert, &alert_cached_at, &changed);
    else if (id==PD_OUTAGES && board && !cached) { outages=*board; ok=1; }
    pthread_mutex_lock(&mutex);
    /* A lagging copy must never supersede a newer publication. */
    if (ok && id==PD_OUTAGES && state.sources[id].valid &&
        !strcmp(state.outages.days[0].date,outages.days[0].date) &&
        (outages.published<state.outages.published ||
         (outages.mirror && outages.copy_at<state.outages.copy_at))) ok=0;
    if (id==PD_ALERT && generation!=alert_generation) {
        pthread_mutex_unlock(&mutex);
        return 0;
    }
    if (ok) {
        if (id == PD_WEATHER) state.weather = weather;
        else if (id == PD_AIR) state.air = air;
        else if (id == PD_NBU) {
            if (state.sources[id].valid && !pd_same_day(state.sources[id].fetched, fetched)) {
                memcpy(state.prior, state.rates.official, sizeof(state.prior));
                state.prior_at = state.sources[id].fetched;
            }
            memcpy(state.rates.official, rates.official, sizeof(rates.official));
            memcpy(state.rates.date, rates.date, sizeof(rates.date));
        }
        else if (id == PD_BANK) { memcpy(state.rates.buy, rates.buy, sizeof(rates.buy)); memcpy(state.rates.sell, rates.sell, sizeof(rates.sell)); }
        else if (id == PD_ALERT) {
            state.map_id=0; state.map_error=0;
            state.alert = alert;
            state.alert_changed = changed;
            state.alert_cached_at = alert_cached_at;
        }
        else if (id == PD_OUTAGES) {
            int i, j;
            /* Publish a group and its parsed slots together. A cached board
               has no proof that its old address mapping is still current. */
            if (!cached && state.address_verified && state.sources[id].valid) {
                for (i = 0; i < 2; i++) for (j = 0; j < 2; j++) {
                    const OutageDay *old = &state.outages.days[i], *updated = &outages.days[j];
                    if (!strcmp(old->date, updated->date) && memcmp(old, updated, sizeof(*old)))
                        state.plan_changed_at = fetched;
                }
            }
            state.address_verified = !cached;
            snprintf(state.outage_group, sizeof(state.outage_group), "%s", group);
            state.outages = outages;
        }
        state.errors[id]=0;
        state.sources[id] = (Freshness){fetched, cached ? 0 : pd_monotonic(), 0, 1};
        state.revision++;
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
/* A separate, dated NBU snapshot gives a comparison after a reboot. */
static void load_cache(int id) {
    char path[768], *body; FILE *file; long timestamp, length;
    if (id == PD_ALERT) return;
    cache_path(path, sizeof(path), id, 0); file = fopen(path, "rb"); if (!file) return;
    if (fseek(file, 0, SEEK_END) || (length = ftell(file)) <= 0 ||
        (unsigned long)length > MAX_BODY || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return;
    }
    if (fscanf(file, "%ld\n", &timestamp) != 1) { fclose(file); return; }
    body = calloc((size_t)length + 1, 1);
    if (body) { size_t read = fread(body, 1, (size_t)length, file); body[read] = 0;
        time_t wall = time(NULL);
        if (timestamp > 0 && timestamp <= wall) {
            if (id == PREVIOUS_NBU) {
                Rates old = {0};
                if (pd_parse_nbu(body, &old)) {
                    memcpy(state.prior, old.official, sizeof(state.prior));
                    state.prior_at = timestamp;
                }
            } else if (apply(id, body, (time_t)timestamp, 1, 0, cfg.group, 0)) {
                if (id == PD_BANK || id == PD_NBU) plan.rate_day[id - PD_NBU] = timestamp;
                else if (id == PD_WEATHER || id == PD_AIR) {
                    double remaining = pd_period(id, &cfg.prefs) - difftime(wall, timestamp);
                    if (remaining > 0) plan.next[id] = pd_monotonic() + remaining;
                }
            }
        }
        free(body);
    }
    fclose(file);
}
/* Only use a group learned for this address from DTEK. */
static char confirmed_group[16],binding_file[768];
static void load_binding(void) {
    confirmed_group[0]=0;
    snprintf(binding_file,sizeof(binding_file),"%s/dtek-address.txt",app_dir);
    FILE *fp=fopen(binding_file,"rb");
    if (fp) {
        char address[160],group[16],extra;
        int count=fscanf(fp,"%159[^\r\n]\n%15s %c",address,group,&extra);
        fclose(fp);
        if (count==2 && !strcmp(address,cfg.address) && pd_dtek_valid_group(group))
            strcpy(confirmed_group,group);
    }
}
static void remember_binding(const char *group) {
    if (!strcmp(group,confirmed_group)) return;
    strcpy(confirmed_group,group);
    char temp[800]; snprintf(temp,sizeof(temp),"%s.tmp",binding_file);
    FILE *fp=fopen(temp,"w");
    if (!fp) return;
    int ok=fprintf(fp,"%s\n%s\n",cfg.address,*group?group:"-")>0;
    if (fclose(fp) || !ok || rename(temp,binding_file)) unlink(temp);
}
static int update_outages(int *error) {
    char house[48],group[16]={0},token[256]={0},post[1024];
    Outages board;
    if (!cfg.address[0] || cfg.region_id!=25 || cfg.dso_id!=902) { *error=PD_ERR_ADDRESS; return 0; }
    char *page=download(DTEK_PAGE,PD_OUTAGES,error);
    int valid=0;
    time_t now=network_wall();
    if (page) {
        *error=pd_dtek_form(page,cfg.address,token,house,post);
        if (!*error) {
            char *reply=transfer(DTEK_ADDRESS,PD_OUTAGES,error,NULL,post,token);
            now=network_wall();
            if (reply) {
                *error=pd_dtek_address(page,reply,house,now,group,&board);
                free(reply);
                if (group[0]) remember_binding(group);
                else if (*error==PD_ERR_ADDRESS) remember_binding("");
                valid=!*error;
            }
        }
        pd_wipe(token,sizeof(token));
        if (!valid && *error==PD_ERR_DTEK_ACCESS && *confirmed_group &&
            strstr(page,"DisconSchedule.fact")) {
            strcpy(group,confirmed_group);
            valid=pd_parse_dtek(page,group,now,0,&board);
            if (!valid) *error=PD_ERR_DTEK;
        }
        free(page);
    }
    if (!valid) {
        /* Only an access barrier or a transport failure may use the
           backup. Never cover up a missing house, row or invalid plan. */
        if (!*confirmed_group || *error==PD_ERR_ADDRESS || *error==PD_ERR_DTEK ||
            *error==CURLE_ABORTED_BY_CALLBACK) return 0;
        char *copy=download(DTEK_COPY,PD_OUTAGES,error);
        if (!copy) return 0;
        now=network_wall();
        strcpy(group,confirmed_group);
        *error=pd_dtek_copy(copy,group,now,&board);
        free(copy);
        if (*error) return 0;
    }
    if (!apply(PD_OUTAGES,NULL,now,0,0,group,&board)) {
        /* A lagging mirror can report an older publication even with
           a recent check time. Do not replace the newer accepted plan. */
        *error=board.mirror && board.days[0].count ? PD_ERR_DTEK_STALE : PD_ERR_DTEK;
        return 0;
    }
    return 1;
}
/* Protected by mutex. Retain missed work even after pd_due advanced the
   hourly or daily deadline. Do not retry a rejected certificate or bad data. */
static void failed_request(int id, int error) {
    unsigned bit=PD_BIT(id);
    /* A timeout or delayed copy does not invalidate a verified mapping.
       Drop it for conflicting, missing or invalid address/plan data. */
    if (id==PD_OUTAGES && (error==PD_ERR_ADDRESS || error==PD_ERR_DTEK ||
        error==PD_ERR_DTEK_COPY || error==PD_ERR_DTEK_ACCESS)) state.address_verified=0;
    state.sources[id].failed=1;
    state.errors[id]=error;
    state.revision++;
    if (id==PD_HEATER) { pd_wipe(&heater_login,sizeof(heater_login)); return; }
    if (once || id==PD_ALERT || !(pd_enabled(&cfg.prefs)&bit)) return;
    if (error==PD_ERR_WIFI || error==CURLE_COULDNT_RESOLVE_HOST ||
        error==CURLE_COULDNT_CONNECT || error==CURLE_OPERATION_TIMEDOUT ||
        error==CURLE_GOT_NOTHING || error==CURLE_SEND_ERROR || error==CURLE_RECV_ERROR) {
        int delay=failures[id]==0 && error!=PD_ERR_WIFI ? 5 :
                  failures[id]<2 ? 60 : failures[id]==2 ? 300 : 900;
        if (failures[id]<3) failures[id]++;
        retries|=bit;
        retry_at[id]=pd_monotonic()+delay;
    }
}
/* Only the NBU thread writes the archive. Publish the current quote first.
   An archive failure must never invalidate a successful daily quote. */
static void update_history(void) {
    RateHistory h;
    Rates rates;
    pthread_mutex_lock(&mutex);
    h=state.history;
    rates=state.rates;
    pthread_mutex_unlock(&mutex);
    pd_history_align(&h,time(NULL));
    pd_history_current(&h,&rates);
    for (int c=0;c<2;c++) {
        char url[384]; int error=0;
        if (!pd_history_query(&h,c,url,sizeof(url))) continue;
        pthread_mutex_lock(&mutex);
        int stop=read_blocked_locked() || !(pd_enabled(&cfg.prefs)&PD_BIT(PD_NBU));
        pthread_mutex_unlock(&mutex);
        if (stop) break;
        char *body=download(url,PD_NBU,&error);
        if (body) { pd_history_parse(&h,c,body); free(body); }
    }
    pd_history_current(&h,&rates);
    pthread_mutex_lock(&mutex);
    int changed=memcmp(&h,&state.history,sizeof(h))!=0;
    if (changed) { state.history=h; state.revision++; }
    pthread_mutex_unlock(&mutex);
    if (changed) pd_history_save(&h,app_dir);
}
/* The old token-only record is an exact prefix. Never expose account
   details in a UI snapshot or keep a decrypted password between requests. */
typedef struct { char token[4096],gateway[80]; int type; Login login; } SavedHeater;
static int heater_remembered;
static double renew_after;
static int load_heater(SavedHeater *r) {
    if (!pd_account_load_legacy(PD_ACCOUNT_ARISTON,r,sizeof(*r),offsetof(SavedHeater,login))) return 0;
    if (!*r->token || !*r->gateway || r->token[sizeof(r->token)-1] || r->gateway[sizeof(r->gateway)-1] ||
        r->login.email[sizeof(r->login.email)-1] || r->login.password[sizeof(r->login.password)-1]) return 0;
    for (const unsigned char *p=(const unsigned char *)r->token;*p;p++)
        if (*p<33 || *p>126) return 0;
    return 1;
}
static int saved_login(Login *login) {
    SavedHeater r={0};
    const AristonSession *s=&heater_session;
    int ok=state.heater.renewable && s->count && load_heater(&r) && r.login.email[0] && r.login.password[0] &&
           !strcmp(r.token,s->token) && !strcmp(r.gateway,s->devices[s->selected].gw) &&
           r.type==s->devices[s->selected].type;
    if (ok) *login=r.login;
    pd_wipe(&r,sizeof(r));
    return ok;
}
static void remember_heater(const Login *login) {
    AristonSession *s=&heater_session;
    if (heater_remembered || !*s->token || !s->count) return;
    SavedHeater r={0};
    strcpy(r.token,s->token);
    strcpy(r.gateway,s->devices[s->selected].gw);
    r.type=s->devices[s->selected].type;
    if (login) r.login=*login;
    heater_remembered=1;
    int ok=pd_account_save(PD_ACCOUNT_ARISTON,&r,sizeof(r));
    state.heater.renewable=ok && r.login.email[0] && r.login.password[0];
    if (!ok) pd_account_forget(PD_ACCOUNT_ARISTON);
    pd_wipe(&r,sizeof(r));
}
static void restore_heater(void) {
    SavedHeater r={0};
    if (!(pd_enabled(&cfg.prefs)&PD_BIT(PD_HEATER)) || !load_heater(&r)) goto done;
    strcpy(heater_session.token,r.token);
    strcpy(heater_session.devices[0].gw,r.gateway);
    heater_session.devices[0].type=r.type;
    heater_session.count=1; heater_session.selected=0;
    heater_session.check_list=1;
    heater_remembered=1;
    state.heater.connected=1;
    state.heater.renewable=r.login.email[0] && r.login.password[0];
    plan.heater_ready=1;
    plan.next[PD_HEATER]=0;
done:
    pd_wipe(&r,sizeof(r));
}
/* Protected by mutex. Keep credentials and cloud tokens out of State,
   preferences, cache files and diagnostic output. */
static void clear_heater(void) {
    heater_remembered=0; renew_after=0;
    heater_generation++;
    heater_command=-1;
    plan.heater_ready=0;
    plan.next[PD_HEATER]=0;
    pending&=~PD_BIT(PD_HEATER);
    pd_wipe(&heater_login,sizeof(heater_login));
    pd_wipe(&heater_session,sizeof(heater_session));
    state.heater=(Heater){0};
    state.sources[PD_HEATER]=(Freshness){0};
    state.errors[PD_HEATER]=0;
    state.revision++;
}
void pd_heater_logout(void) {
    pthread_mutex_lock(&mutex);
    clear_heater();
    pd_account_forget(PD_ACCOUNT_ARISTON);
    pthread_mutex_unlock(&mutex);
}
int pd_heater_login(const char *email,const char *password) {
    if (!email || !*email || strlen(email)>=sizeof(heater_login.email) ||
        !password || !*password || strlen(password)>=sizeof(heater_login.password)) return 0;
    pthread_mutex_lock(&mutex);
    int ok=started && !blocked_locked() && (pd_enabled(&cfg.prefs)&PD_BIT(PD_HEATER)) &&
           !((pending|running)&PD_BIT(PD_HEATER));
    if (ok) {
        /* Reconnect keeps the old selection until a new list matches it. */
        if (!heater_session.token[0]) clear_heater();
        pd_wipe(&heater_login,sizeof(heater_login));
        strcpy(heater_login.email,email);
        strcpy(heater_login.password,password);
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
int pd_heater_next(void) {
    pthread_mutex_lock(&mutex);
    int ok=heater_session.count>1 && !((pending|running)&PD_BIT(PD_HEATER));
    if (ok) {
        int i=(heater_session.selected+1)%heater_session.count;
        Login login={0};
        saved_login(&login);
        heater_session.selected=i;
        heater_remembered=0; remember_heater(&login);
        pd_wipe(&login,sizeof(login));
        state.heater.index=i;
        strcpy(state.heater.name,heater_session.devices[i].name);
        state.heater.reading=(HeaterReading){0};
        state.sources[PD_HEATER]=(Freshness){0};
        state.errors[PD_HEATER]=0;
        state.revision++;
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
/* Heater commands never enter the refresh scheduler, retry list or disk cache. */
int pd_heater_command(int target,unsigned sample) {
    int ok=0;
    pthread_mutex_lock(&mutex);
    unsigned bit=PD_BIT(PD_HEATER);
    double now=pd_monotonic();
    Freshness *f=&state.sources[PD_HEATER];
    int limit=60*(heater_detail_open?PD_DETAIL_MINUTES:cfg.prefs.heater_minutes)+300;
    double age=difftime(time(NULL),f->fetched);
    if (started && !blocked_locked() && (pd_enabled(&cfg.prefs)&bit) &&
        !((pending|running)&bit) && heater_session.token[0] && heater_session.count &&
        state.heater.sample==sample && pd_heater_can_change(&state.heater.reading,target) &&
        pd_is_fresh(f,now,limit) && age>=0 && age<=limit) {
        heater_command=target;
        command_until=now+20;
        state.heater.switching=1;
        pending|=bit;
        pthread_cond_broadcast(&wake[PD_HEATER]);
        ok=1;
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}
/* Keep the gateway and type pinned, but discard the old token and
   force discovery under the new login before accepting any reading. */
static void prepare_signin(AristonSession *s) {
    pd_wipe(s->token,sizeof(s->token));
    s->check_list=1;
    s->pending_401=0;
    for (int i=0;i<s->count;i++) s->devices[i].boost_max=0;
}
/* Called by the dedicated worker with mutex held. A command is never
   reissued or turned into a sign-in. Only an ordinary read can renew. */
static void update_heater(void) {
    AristonSession session=heater_session;
    int command=heater_command;
    heater_command=-1;
    Login login=heater_login;
    pd_wipe(&heater_login,sizeof(heater_login));
    worker_generation=heater_generation;
    int entered=!!login.password[0],automatic=0;
    if (entered) prepare_signin(&session);
    pthread_mutex_unlock(&mutex);
    HeaterReading reading={0};
    int error=command<0 ? ariston_read(&session,login.email,login.password,ariston_request,&reading)
                        : ariston_command(&session,command,ariston_request,&reading);
    pthread_mutex_lock(&mutex);
    if (command<0 && !entered && (error==-405 || error==PD_ERR_SESSION) &&
        !read_blocked_locked() && heater_generation==worker_generation &&
        pd_monotonic()>=renew_after && saved_login(&login)) {
        automatic=1;
        renew_after=pd_monotonic()+3600;
        session=heater_session;
        prepare_signin(&session);
        pthread_mutex_unlock(&mutex);
        error=ariston_read(&session,login.email,login.password,ariston_request,&reading);
        pthread_mutex_lock(&mutex);
    }
    if (!read_blocked_locked() && heater_generation==worker_generation) {
        int step=session.step;
        int verified=!error || error==PD_ERR_HEATER_OFFLINE;
        if ((entered || automatic) && !verified && heater_session.token[0]) {
            /* A failed replacement must not silently redirect the user
               to another account or heater. Retain the previous token.
               Do not keep trying rejected credentials in the background. */
            session=heater_session;
            session.pending_401=0;
            session.check_list=1;
            if (automatic && (error==PD_ERR_LOGIN || error==-405 || error==PD_ERR_NO_HEATER)) {
                heater_remembered=0;
                remember_heater(NULL);
            }
        } else {
            heater_session=session;
            if (error==PD_ERR_SESSION) pd_account_forget(PD_ACCOUNT_ARISTON);
            else if (command<0) {
                if ((automatic || entered) && verified) {
                    heater_remembered=0;
                    if (entered) renew_after=0;
                }
                remember_heater(verified && (automatic || entered) ? &login : NULL);
            }
        }
        state.heater.switching=0;
        state.heater.connected=!!session.token[0];
        state.heater.devices=session.count;
        state.heater.index=session.selected;
        plan.heater_ready=session.count>0;
        if (session.count) strcpy(state.heater.name,session.devices[session.selected].name);
        if (error) {
            if (!session.token[0]) clear_heater();
            state.heater.failed_step=step;
            failed_request(PD_HEATER,error);
        } else {
            state.heater.failed_step=PD_AR_NONE;
            state.heater.reading=reading;
            state.heater.sample=++heater_sample;
            state.sources[PD_HEATER]=(Freshness){time(NULL),pd_monotonic(),0,1};
            state.errors[PD_HEATER]=0;
            state.revision++;
        }
    }
    pd_wipe(&login,sizeof(login));
    pd_wipe(&session,sizeof(session));
}
static void *worker(void *context) {
    int id = *(int *)context;
    unsigned bit = PD_BIT(id);
    for (;;) {
        char url[768], *body = NULL; int ok = 0, error=PD_ERR_DATA;
        pthread_mutex_lock(&mutex);
        while (!stopping && !(pending & bit)) pthread_cond_wait(&wake[id], &mutex);
        if (stopping) { pthread_mutex_unlock(&mutex); break; }
        unsigned generation=alert_generation;
        pending &= ~bit;
        running |= bit;
        if (id==PD_HEATER) {
            update_heater();
            running &= ~bit;
            pthread_mutex_unlock(&mutex);
            continue;
        }
        pthread_mutex_unlock(&mutex);

        if (id == PD_WEATHER) snprintf(url, sizeof(url), "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f&timezone=Europe%%2FKyiv&forecast_days=5&current=temperature_2m,apparent_temperature,weather_code,wind_speed_10m,relative_humidity_2m,surface_pressure&hourly=temperature_2m,weather_code,precipitation_probability&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset&wind_speed_unit=ms&timeformat=unixtime", cfg.latitude, cfg.longitude);
        else if (id == PD_AIR) snprintf(url, sizeof(url), "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.4f&longitude=%.4f&current=european_aqi,pm2_5,pm10&timeformat=unixtime", cfg.latitude, cfg.longitude);
        else if (id == PD_NBU) snprintf(url, sizeof(url), "https://bank.gov.ua/NBUStatService/v1/statdirectory/exchange?json");
        else if (id == PD_BANK) snprintf(url, sizeof(url), "https://api.privatbank.ua/p24api/pubinfo?json&exchange&coursid=5");
        else if (id == PD_ALERT) snprintf(url, sizeof(url), "https://ubilling.net.ua/aerialalerts/");
        if (id==PD_OUTAGES) {
            ok=update_outages(&error);
        } else body=download(url,id,&error);
#ifndef PD_TEST_TRANSPORT
        if (id==PD_OUTAGES && outage_client) { curl_easy_cleanup(outage_client); outage_client=NULL; }
#endif
        if (body) {
            time_t fetched = time(NULL);
            ok = apply(id,body,fetched,0,generation,NULL,NULL);
            if (ok) save_cache(id, body, fetched);
            if (ok && id==PD_NBU) update_history();
            if (ok && id==PD_ALERT) load_alert_map(generation);
            free(body);
        }
        pthread_mutex_lock(&mutex);
        if (id!=PD_ALERT || generation==alert_generation) {
            if (ok) { failures[id]=0; retries&=~bit; }
            else if (!(retries & bit)) failed_request(id,error);
        }
        running &= ~bit;
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}
int pd_network_start(const Config *config, const char *directory) {
    int i; const unsigned char *p; char identity[256];
    heater_command=-1; heater_detail_open=0;
    memset(&plan, 0, sizeof(plan)); pending = running = retries = 0;
    memset(failures,0,sizeof(failures)); memset(retry_at,0,sizeof(retry_at));
    cfg = *config; memset(&state, 0, sizeof(state)); stopping = paused = once = started = 0;
    snprintf(app_dir, sizeof(app_dir), "%s", directory);
    if (cfg.ca_bundle[0] == '/') snprintf(ca_path, sizeof(ca_path), "%s", cfg.ca_bundle);
    else snprintf(ca_path, sizeof(ca_path), "%s/%s", app_dir, cfg.ca_bundle);
    snprintf(identity, sizeof(identity), "%.6f,%.6f,%d,%d,%d,%d,%s", cfg.latitude, cfg.longitude, cfg.region_id, cfg.dso_id, cfg.street_id, cfg.house_id, cfg.group);
    cache_key = 2166136261U; for (p = (unsigned char *)identity; *p; p++) cache_key = (cache_key ^ *p) * 16777619U;
    if (!pd_ssl_init()) return 0;
    if (curl_global_init(CURL_GLOBAL_DEFAULT)) { pd_ssl_cleanup(); return 0; }
#ifndef PD_TEST_TRANSPORT
    pd_reader_accounts(directory);
#endif
    restore_heater();
    int have_history=pd_history_load(&state.history,app_dir,time(NULL));
    load_binding();
    load_cache(PREVIOUS_NBU);
    for (i = 0; i < PD_PROVIDERS; i++) if (i!=PD_HEATER && i!=PD_OUTAGES) load_cache(i);
    if (have_history) pd_history_current(&state.history,&state.rates);
    else plan.rate_day[0]=0; /* Seed history once after a v0.3 upgrade. */
    for (i = 0; i < PD_PROVIDERS; i++) {
        thread_ids[i] = i;
        if (pthread_create(&threads[i], NULL, worker, &thread_ids[i])) { pd_network_stop(); return 0; }
        started++;
    }
    return 1;
}
void pd_network_snapshot(State *out) {
    pthread_mutex_lock(&mutex);
    *out=state;
    if (in_flight) out->transfer_seconds+=pd_monotonic()-started_at;
    out->heater.busy=!!((pending|running)&PD_BIT(PD_HEATER));
    out->alert_busy=!!((pending|running)&PD_BIT(PD_ALERT));
    pthread_mutex_unlock(&mutex);
}
/* Only the InkView thread decides when to request a connection. Workers sleep
   between batches and never call InkView, even when a provider times out. */
/* Keep the original start of the last batch. Reopening the page cannot
   postpone an overdue check or alter the saved interval. */
static void move_heater_deadline(int before,int after) {
    if (plan.next[PD_HEATER]<=0 || before==after) return;
    plan.next[PD_HEATER]+=60*(after-before);
    double now=pd_monotonic();
    if (plan.next[PD_HEATER]<now) plan.next[PD_HEATER]=now;
}
void pd_network_heater_detail(int opened) {
    pthread_mutex_lock(&mutex);
    int saved=cfg.prefs.heater_minutes;
    move_heater_deadline(heater_detail_open?PD_DETAIL_MINUTES:saved,opened?PD_DETAIL_MINUTES:saved);
    heater_detail_open=opened;
    pthread_mutex_unlock(&mutex);
}
unsigned pd_network_due(int manual) {
    unsigned mask;
    pthread_mutex_lock(&mutex);
    mask=0;
    if (started && !blocked_locked()) {
        double now=pd_monotonic();
        Preferences effective=cfg.prefs;
        if (heater_detail_open) effective.heater_minutes=PD_DETAIL_MINUTES;
        mask=pd_due(&plan,now,network_wall(),&effective,manual);
        for (int i=0;manual!=PD_CHECK_ALERT && manual!=PD_CHECK_HEATER && i<PD_PROVIDERS;i++) {
            if (i!=PD_ALERT && (retries&PD_BIT(i)) && (manual || now>=retry_at[i])) mask|=PD_BIT(i);
        }
        if (!heater_session.token[0] && !heater_login.password[0]) mask&=~PD_BIT(PD_HEATER);
        if (manual==PD_CHECK_HEATER && (mask&PD_BIT(PD_HEATER)))
            plan.next[PD_HEATER]=now+pd_period(PD_HEATER,&effective);
        mask &= pd_enabled(&cfg.prefs) & ~(running | pending);
    }
    pthread_mutex_unlock(&mutex);
    return mask;
}
int pd_network_delay_ms(void) {
    /* Alerts and signed-out heaters never add a wake-up deadline. */
    int id, delay = 60000;
    double now = pd_monotonic();
    if (!started) return delay;
    pthread_mutex_lock(&mutex);
    if (blocked_locked()) { pthread_mutex_unlock(&mutex); return delay; }
    for (id = 0; id < PD_PROVIDERS; id++) {
        if (id==PD_ALERT || !(pd_enabled(&cfg.prefs) & PD_BIT(id))) continue;
        if (id==PD_HEATER && !plan.heater_ready) continue;
        if (retries & PD_BIT(id)) {
            if (retry_at[id]<=now) { delay=1; break; }
            int backoff=(int)((retry_at[id]-now)*1000)+1;
            if (backoff<delay) delay=backoff;
        }
        if (id == PD_NBU || id == PD_BANK) continue;
        if (plan.next[id] <= now) { delay=1; break; }
        int ms = (int)((plan.next[id] - now) * 1000) + 1;
        if (ms < delay) delay = ms;
    }
    pthread_mutex_unlock(&mutex);
    return delay > 0 ? delay : 1;
}
void pd_network_configure(const Preferences *p) {
    int id;
    pthread_mutex_lock(&mutex);
    if ((pd_enabled(p)^pd_enabled(&cfg.prefs)) & PD_BIT(PD_HEATER)) {
        clear_heater();
        if (!(pd_enabled(p)&PD_BIT(PD_HEATER))) pd_account_forget(PD_ACCOUNT_ARISTON);
    }
    if ((pd_enabled(p)^pd_enabled(&cfg.prefs)) & PD_BIT(PD_ALERT)) {
        alert_generation++;
        memset(&state.sources[PD_ALERT],0,sizeof(Freshness));
        state.map_error=0; state.map_id=0;
        free(alert_map); alert_map=NULL;
        state.errors[PD_ALERT]=0;
        state.alert='?'; state.alert_cached_at=state.alert_changed=0;
        state.revision++;
    }
    for (id=0; id<PD_PROVIDERS; id++) {
        unsigned bit=PD_BIT(id);
        if (!(pd_enabled(p) & bit)) {
            retries&=~bit; failures[id]=0;
            if (id==PD_ALERT) state.sources[id].failed=1;
            continue;
        }
        if (id==PD_NBU || id==PD_BANK || id==PD_ALERT) continue;
        if (id==PD_HEATER && p->heater_minutes!=cfg.prefs.heater_minutes) {
            if (!heater_detail_open) move_heater_deadline(cfg.prefs.heater_minutes,p->heater_minutes);
        } else if (!(pd_enabled(&cfg.prefs) & bit)) {
            plan.next[id]=0;
        } else if (plan.next[id]>0) {
            /* Preserve the previous start time when moving an existing deadline. */
            plan.next[id]+=pd_period(id,p)-pd_period(id,&cfg.prefs);
        }
    }
    if (p->manual_rates && !cfg.prefs.manual_rates) retries&=~PD_RATES_MASK;
    pending &= pd_enabled(p);
    cfg.prefs=*p;
    pthread_mutex_unlock(&mutex);
}
void pd_network_recovered(void) {
    pthread_mutex_lock(&mutex);
    for (int i=0;i<PD_PROVIDERS;i++) if (retries&PD_BIT(i)) retry_at[i]=0;
    pthread_mutex_unlock(&mutex);
}
void pd_network_dispatch(unsigned mask, int connected) {
    int i;
    pthread_mutex_lock(&mutex);
    if (!heater_session.token[0] && !heater_login.password[0]) mask&=~PD_BIT(PD_HEATER);
    mask &= pd_enabled(&cfg.prefs) & ~(running|pending);
    if (mask && once!=READ_SENT && !read_blocked_locked()) {
        if (once==READ_READY) once=READ_SENT;
        retries&=~mask;
        if (connected) {
            pending |= mask;
            for (i=0;i<PD_PROVIDERS;i++) if (mask & PD_BIT(i)) pthread_cond_broadcast(&wake[i]);
        } else {
            for (i=0;i<PD_PROVIDERS;i++) if (mask & PD_BIT(i)) failed_request(i,PD_ERR_WIFI);
        }
    }
    pthread_mutex_unlock(&mutex);
}
int pd_network_busy(void) {
    int busy;
    pthread_mutex_lock(&mutex); busy = (pending | running) != 0; pthread_mutex_unlock(&mutex);
    return busy;
}
void pd_network_pause(int pause,unsigned waiting) {
    pthread_mutex_lock(&mutex);
    if (pause && (!paused || once)) {
        alert_generation++;
        unsigned missed=(waiting|pending|running) & pd_enabled(&cfg.prefs);
        if (cfg.prefs.manual_rates) missed&=~PD_RATES_MASK;
        retries|=missed & ~(PD_BIT(PD_ALERT)|PD_BIT(PD_HEATER));
        if (missed&PD_BIT(PD_HEATER)) plan.next[PD_HEATER]=0;
        heater_generation++;
        heater_command=-1;
        if (state.heater.switching) {
            state.heater.switching=0;
            failed_request(PD_HEATER,PD_ERR_POWER_UNCONFIRMED);
        }
        pd_wipe(&heater_login,sizeof(heater_login));
        for (int i=0;i<PD_PROVIDERS;i++) if (retries&PD_BIT(i)) retry_at[i]=0;
        pending = 0;
        if (state.sources[PD_ALERT].valid) state.sources[PD_ALERT].failed=1;
        state.revision++;
    }
    once = 0;
    paused = pause;
    pthread_mutex_unlock(&mutex);
}
void pd_network_stop(void) {
    int i; pthread_mutex_lock(&mutex); stopping = 1;
    for (i=0;i<started;i++) pthread_cond_broadcast(&wake[i]);
    pthread_mutex_unlock(&mutex);
    for (i = 0; i < started; i++) pthread_join(threads[i], NULL);
#ifndef PD_TEST_TRANSPORT
    if (alert_client) { curl_easy_cleanup(alert_client); alert_client=NULL; }
#endif
    free(alert_map); alert_map=NULL;
    clear_heater();
    pd_accounts_close();
    started = 0; curl_global_cleanup(); pd_ssl_cleanup();
}
