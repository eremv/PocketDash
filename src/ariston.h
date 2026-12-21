#ifndef PD_ARISTON_H
#define PD_ARISTON_H
#include "dashboard.h"

#define ARISTON_BASE "https://www.ariston-net.remotethermo.com/api/v2/"
#define ARISTON_LOGIN ARISTON_BASE "accounts/login"
#define ARISTON_PLANTS ARISTON_BASE "velis/plants"
#define ARISTON_MAX 12
typedef struct { char gw[80], name[96]; int type, offline, boost_seen; double boost_max; } AristonDevice;
typedef struct {
    char token[4096];
    AristonDevice devices[ARISTON_MAX];
    int count, selected, check_list;
    int step; /* Endpoint category only, no URL or gateway ID. */
    int pending_401; /* Only in memory, scoped to this token. */
} AristonSession;

/* Authenticated writes use fixed power, mode and Eco endpoints only. */
typedef char *(*AristonRequest)(const char *url,const char *post,const char *token,int *error);
int ariston_read(AristonSession *session,const char *email,const char *password,
                 AristonRequest request,HeaterReading *reading);
int ariston_command(AristonSession *session,int action,AristonRequest request,HeaterReading *reading);
#endif
