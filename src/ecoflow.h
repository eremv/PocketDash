#ifndef PD_ECOFLOW_H
#define PD_ECOFLOW_H
#include <time.h>

enum { EF_DELTA, EF_RIVER, EF_COUNT };
enum { EF_UNKNOWN=-1, EF_IDLE, EF_DISCHARGE, EF_CHARGE };
enum { EF_OK, EF_WIFI, EF_CLOUD, EF_AUTH, EF_MISSING, EF_DUPLICATE, EF_OFFLINE,
       EF_DATA, EF_CHANGED, EF_UNCONFIRMED, EF_CRYPTO, EF_CLOCK, EF_DENIED, EF_PARAMETER,
       EF_APP_AUTH, EF_APP_REFUSED, EF_APP_MISSING, EF_APP_EMPTY, EF_APP_FAILED };
enum { EF_READ=-1, EF_PERIOD=600, EF_MAX_AGE=660, EF_KEY_SIZE=128, EF_LOGIN_SIZE=256 };
typedef struct {
    int percent, flow, estimated, input, output, ac, controllable, error, code;
    time_t fetched;
    double checked;
    unsigned sample;
} EfStation;
typedef struct {
    EfStation station[EF_COUNT];
    int linked, saved, eu, busy, error, code;
    int river_app,river_saved;
    unsigned revision;
} EfView;
typedef struct {
    int target, enabled;
    unsigned sample;
    double deadline;
} EfAction;

int ef_start(const char *base,const char *ca);
void ef_stop(void);
void ef_pause(int pause);
int ef_login(const char *access,const char *secret,int eu);
void ef_logout(void);
int ef_river_login(const char *email,const char *password);
void ef_river_logout(void);
void ef_snapshot(EfView *view);
int ef_dispatch(EfAction request,int wifi);
#endif
