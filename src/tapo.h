#ifndef PD_TAPO_H
#define PD_TAPO_H
#include "dashboard.h"

/* Independent local devices. Only verified login material can be saved. */
enum { TAP_BULB, TAP_PLUG, TAP_COUNT };
enum { TAP_AUTO, TAP_KLAP, TAP_AES, TAP_TPAP };
enum { TAP_PROBE, TAP_READ, TAP_LIVE, TAP_POWER, TAP_LEVEL };
enum { TAP_OK, TAP_WIFI, TAP_OFFLINE, TAP_PROTOCOL, TAP_AUTH, TAP_SESSION,
       TAP_DATA, TAP_MODEL, TAP_CHANGED, TAP_UNCONFIRMED, TAP_EXPIRED, TAP_INTERNAL,
       TAP_DENIED, TAP_UNSUPPORTED, TAP_CRYPTO, TAP_LOCKED };
static inline int tapo_requires_login(int error) {
    return error==TAP_AUTH || error==TAP_LOCKED || error==TAP_MODEL || error==TAP_CHANGED;
}
typedef struct {
    char ip[16];
    int protocol, probed, busy, valid, error;
    int klap_http, aes_http, tpap_http; /* Last check only. No response bodies. */
    int on, brightness, milliwatts, today_wh, month_wh;
    unsigned sample;
    time_t fetched;
    double checked;
} TapoDevice;
typedef struct { TapoDevice devices[TAP_COUNT]; int signed_in; unsigned revision; } TapoState;
typedef struct { int kind, value; unsigned sample; } TapoAction;

int tapo_start(const char *dir);
void tapo_stop(void);
void tapo_pause(int paused);
void tapo_logout(void);
int tapo_login(const char *user,const char *password);
int tapo_address(int slot,const char *address);
void tapo_snapshot(TapoState *out);
int tapo_dispatch(int slot,TapoAction action,int connected);
int tapo_valid_address(const char *address);
#endif
