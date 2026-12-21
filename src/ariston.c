#include "ariston.h"
#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pd_wipe(void *memory,size_t n) {
    volatile unsigned char *p=memory;
    while (n--) *p++=0;
}

static void drop_body(char *body) {
    pd_wipe(body,strlen(body));
    free(body);
}

static int quote(const char *src,char *out,size_t size) {
    size_t n=0;
    if (!src || !*src) return 0;
    for (;*src;src++) {
        if ((unsigned char)*src<32 || n+2>=size) return 0;
        if (*src=='"' || *src=='\\') out[n++]='\\';
        out[n++]=*src;
    }
    out[n]=0;
    return 1;
}
static int login(AristonSession *s,const char *email,const char *password,AristonRequest request) {
    char usr[520],pwd[520],payload[1100];
    int error=PD_ERR_LOGIN;
    char *body=NULL;
    if (quote(email,usr,sizeof(usr)) && quote(password,pwd,sizeof(pwd))) {
        snprintf(payload,sizeof(payload),"{\"usr\":\"%s\",\"pwd\":\"%s\"}",usr,pwd);
        body=request(ARISTON_LOGIN,payload,NULL,&error);
    }
    pd_wipe(usr,sizeof(usr)); pd_wipe(pwd,sizeof(pwd)); pd_wipe(payload,sizeof(payload));
    if (!body) return error==-400 || error==-401 || error==-403 ? PD_ERR_LOGIN : error;
    Json j;
    int ok=j_parse(&j,body,strlen(body));
    if (ok) {
        ok=j_string(&j,j_get(&j,0,"token"),s->token,sizeof(s->token)) && s->token[0];
        j_free(&j);
    }
    drop_body(body);
    /* No whitespace or control characters may reach the HTTP header. */
    for (const unsigned char *p=(const unsigned char *)s->token;ok && *p;p++)
        if (*p<33 || *p>126) ok=0;
    if (!ok) pd_wipe(s,sizeof(*s));
    return ok ? 0 : PD_ERR_LOGIN;
}

static int valid_id(const char *id) {
    if (!id[0]) return 0;
    for (;*id;id++)
        if (!(*id>='0' && *id<='9') && !(*id>='a' && *id<='z') &&
            !(*id>='A' && *id<='Z') && *id!='-' && *id!='_') return 0;
    return 1;
}
static const char *endpoint(int type) {
    switch (type) {
        case 1: return "plantData";
        case 2: return "sePlantData";
        case 3: case 5: case 6: case 7: case 8: return "medPlantData";
        default: return NULL;
    }
}
static int flag(Json *j,int row,const char *key) {
    int t=j_get(j,row,key),v; double n;
    if (j_bool(j,t,&v)) return v;
    if (j_number(j,t,&n) && (n==0 || n==1)) return (int)n;
    return -1;
}
/* Reject explicit offline flags even if the cloud also returns cached data.
   Keep the absence of a link indicator distinct from a reported outage. */
static int connection(Json *j,int row) {
    static const char *keys[]={"online","isOnline","connected","isConnected",
                               "offline","isOffline","isOffline48H"};
    int status=-1;
    for (int i=0;i<7;i++) {
        int value=flag(j,row,keys[i]);
        if (value<0) continue;
        if (value==(i>=4)) return 0;
        status=1;
    }
    return status;
}
static int plants(AristonSession *s,const char *body) {
    Json j;
    if (!j_parse(&j,body,strlen(body))) return PD_ERR_DATA;
    int root=j.tokens[0].type==J_ARRAY ? 0 : j_get(&j,0,"plants");
    if (root<0 || j.tokens[root].type!=J_ARRAY) { j_free(&j); return PD_ERR_DATA; }
    /* A changed account listing must never redirect a command or an old
       temperature to a different heater. Preserve the selected gateway. */
    const AristonDevice *previous=s->count ? &s->devices[s->selected] : NULL;
    AristonDevice devices[ARISTON_MAX];
    int count=0,selected=-1,check_list=0;
    for (int i=0;i<j.tokens[root].count && count<ARISTON_MAX;i++) {
        int row=j_at(&j,root,i); double type;
        AristonDevice device={0};
        if (!j_number(&j,j_get(&j,row,"wheType"),&type) || type<1 || type>8 ||
            type!=(int)type || !endpoint((int)type)) continue;
        device.type=(int)type;
        if (!j_string(&j,j_get(&j,row,"gw"),device.gw,sizeof(device.gw)) ||
            !valid_id(device.gw)) continue;
        if (!j_string(&j,j_get(&j,row,"name"),device.name,sizeof(device.name)) || !device.name[0])
            snprintf(device.name,sizeof(device.name),"Ariston · %d",count+1);
        for (int k=0;k<s->count;k++) {
            const AristonDevice *old=&s->devices[k];
            if (old->type==device.type && !strcmp(old->gw,device.gw)) {
                device.boost_seen=old->boost_seen;
                device.boost_max=old->boost_max;
                break;
            }
        }
        int link=connection(&j,row);
        device.offline=link==0;
        if ((!previous && !count) || (previous && !strcmp(previous->gw,device.gw) && previous->type==device.type)) {
            if (selected>=0) { j_free(&j); return PD_ERR_DATA; }
            selected=count;
        }
        if (link>=0) check_list=1;
        devices[count++]=device;
    }
    j_free(&j);
    if (selected<0) return PD_ERR_NO_HEATER;
    memcpy(s->devices,devices,count*sizeof(*devices));
    s->selected=selected; s->count=count; s->check_list=check_list;
    return 0;
}

/* The Med API exposes Eco independently of its operating mode. Boost
   temporarily overrides Eco, which may remain set in the same response. */
enum { AR_MANUAL=1, AR_PROGRAM=5, AR_BOOST=9 };

int pd_heater_current_mode(const HeaterReading *r) {
    if (r->mode==AR_BOOST && r->can_boost) return PD_HEAT_BOOST;
    if (r->mode==AR_MANUAL && r->eco==0) return PD_HEAT_MANUAL;
    if ((r->mode==AR_MANUAL || r->mode==AR_PROGRAM) && r->eco==1) return PD_HEAT_ECO;
    return -1;
}
int pd_heater_can_change(const HeaterReading *r,int action) {
    if (action==PD_HEAT_OFF || action==PD_HEAT_ON) return r->power==1-action;
    if (action<PD_HEAT_ECO || action>=PD_HEAT_ACTIONS || r->power!=1 ||
        (!r->mode || (r->eco<0 && r->mode!=AR_BOOST))) return 0;
    if (action==PD_HEAT_BOOST && !r->can_boost) return 0;
    return action!=pd_heater_current_mode(r);
}
static int telemetry(const char *body,AristonDevice *dev,HeaterReading *out) {
    Json j; double n;
    if (!j_parse(&j,body,strlen(body))) return PD_ERR_DATA;
    HeaterReading v={0};
    int result=PD_ERR_DATA;
    int gw=j_get(&j,0,"gw");
    if (gw>=0 && !j_equal(&j,gw,dev->gw)) goto done;
    if (connection(&j,0)==0) {
        result=PD_ERR_HEATER_OFFLINE; goto done;
    }
    /* Never substitute a requested setpoint for the measured temperature. */
    v.power=flag(&j,0,"on");
    if (j_number(&j,j_get(&j,0,"temp"),&n) && n>=0 && n<=100) v.temperature=n;
    else if (v.power==0) v.no_temperature=1;
    else goto done;
    v.eco=-1;
    if (dev->type==1 || dev->type==6 || dev->type==7 || dev->type==8) {
        v.eco=flag(&j,0,"eco");
        if (j_number(&j,j_get(&j,0,"mode"),&n)) {
            if (n==AR_MANUAL || n==AR_PROGRAM) v.mode=(int)n;
            if (n==AR_BOOST && dev->type!=1) {
                v.mode=AR_BOOST;
                dev->boost_seen=1;
            }
        }
        /* Lux publishes mode 9. Accept it on other Med variants only
           after this same gateway has actually reported it. */
        v.can_boost=dev->type==8 || dev->boost_seen;
    }
    const char *target_key=v.mode==AR_BOOST?"boostReqTemp":"reqTemp";
    if (j_number(&j,j_get(&j,0,target_key),&n) && n>0 && n<=100) {
        v.target=n; v.has_target=1;
    }
    v.heating=flag(&j,0,dev->type==1?"state":"heatReq");
    v.showers=-1;
    if (j_number(&j,j_get(&j,0,"avShw"),&n) && n>=0 && n<=100 && n==(int)n)
        v.showers=(int)n;
    *out=v; result=0;
done:
    j_free(&j);
    return result;
}

static int request_error(AristonSession *s,int error) {
    /* A device or command endpoint can reject one request even while
       account access works. Verify on the next ordinary read, never by
       repeating a write or waking Wi-Fi for an immediate retry. */
    if (error==-401 || error==-403 || error==-405) s->check_list=1;
    s->pending_401=error==-401;
    return error ? error : PD_ERR_DATA;
}
static int read_device(AristonSession *s,int discover,AristonRequest request,HeaterReading *out) {
    int error=PD_ERR_DATA;
    if (discover || !s->count || s->check_list || s->devices[s->selected].offline) {
        s->step=PD_AR_LIST;
        char *list=request(ARISTON_PLANTS,NULL,s->token,&error);
        /* Only a second 401 from the account's device list confirms
           rejection. Any other list response breaks the sequence. */
        if (!list && error==-401 && s->pending_401) {
            pd_wipe(s,sizeof(*s));
            return PD_ERR_SESSION;
        }
        if (!list) return request_error(s,error);
        s->pending_401=0;
        error=plants(s,list);
        drop_body(list);
        if (error) return error;
    }
    AristonDevice *dev=&s->devices[s->selected];
    if (dev->offline) return PD_ERR_HEATER_OFFLINE;
    char url[256];
    snprintf(url,sizeof(url),ARISTON_BASE "velis/%s/%s",endpoint(dev->type),dev->gw);
    s->step=PD_AR_READING;
    char *body=request(url,NULL,s->token,&error);
    if (!body) return request_error(s,error);
    error=telemetry(body,dev,out);
    drop_body(body);
    if (error || out->mode!=AR_BOOST || out->has_target) return error;
    /* reqTemp may still describe the old manual setpoint in Boost.
       Cache the device limit in RAM. Do not write a temperature. */
    if (!dev->boost_max) {
        snprintf(url,sizeof(url),ARISTON_BASE "velis/medPlantData/%s/plantSettings",dev->gw);
        int code=0;
        body=request(url,NULL,s->token,&code);
        if (body) {
            Json j; double limit;
            if (j_parse(&j,body,strlen(body))) {
                if (j_number(&j,j_get(&j,0,"MedMaxSetpointTemperatureMax"),&limit) &&
                    limit>0 && limit<=100) dev->boost_max=limit;
                j_free(&j);
            }
            drop_body(body);
        } else if (code==-405) {
            /* Optional settings can be unsupported even with a valid
               reading. Keep the temperature and omit the Boost target.
               Avoid probing the unsupported route on every refresh. */
            dev->boost_max=-1;
        } else if (code==-401 || code==-403 || code==-429) {
            return request_error(s,code);
        }
    }
    if (dev->boost_max>0) { out->target=dev->boost_max; out->has_target=1; }
    return 0;
}
int ariston_read(AristonSession *s,const char *email,const char *password,
                 AristonRequest request,HeaterReading *out) {
    if (!s->token[0]) {
        s->step=PD_AR_LOGIN;
        int error=login(s,email,password,request);
        if (error) return error;
    }
    return read_device(s,0,request,out);
}

enum { STEP_OFF, STEP_ON, STEP_MANUAL, STEP_BOOST, STEP_ECO_OFF, STEP_ECO_ON };
static int applied(int step,const HeaterReading *r) {
    if (step==STEP_ON || step==STEP_OFF) return r->power==(step==STEP_ON);
    if (r->power!=1) return 0;
    if (step==STEP_MANUAL) return r->mode==AR_MANUAL;
    if (step==STEP_BOOST) return pd_heater_current_mode(r)==PD_HEAT_BOOST;
    return pd_heater_current_mode(r)==(step==STEP_ECO_ON?PD_HEAT_ECO:PD_HEAT_MANUAL);
}
/* Never repeat a POST. A slow cloud acknowledgement gets one extra read. */
static int write_step(AristonSession *s,int step,AristonRequest request,HeaterReading *out) {
    const AristonDevice *dev=&s->devices[s->selected];
    const char *route,*payload;
    switch (step) {
        case STEP_ON: case STEP_OFF:
            route="switch"; payload=step==STEP_ON?"true":"false"; break;
        case STEP_ECO_ON: case STEP_ECO_OFF:
            route="switchEco"; payload=step==STEP_ECO_ON?"true":"false"; break;
        case STEP_MANUAL: case STEP_BOOST:
            route="mode"; payload=step==STEP_MANUAL?"{\"new\":1}":"{\"new\":9}"; break;
        default: return PD_ERR_MODE_UNKNOWN;
    }
    int power=step==STEP_ON || step==STEP_OFF;
    int unknown=power?PD_ERR_POWER_UNCONFIRMED:PD_ERR_MODE_UNCONFIRMED;
    int error=0;
    char url[256];
    snprintf(url,sizeof(url),ARISTON_BASE "velis/%s/%s/%s",
             power?endpoint(dev->type):"medPlantData",dev->gw,route);
    char *body=request(url,payload,s->token,&error);
    if (!body) {
        error=request_error(s,error);
        return error==-429 ? error : unknown;
    }
    drop_body(body);
    error=read_device(s,0,request,out);
    if (!error && !applied(step,out)) {
#ifndef PD_TEST_TRANSPORT
        struct timespec delay={2,0};
        nanosleep(&delay,NULL);
#endif
        error=read_device(s,0,request,out);
    }
    if (error==PD_ERR_SESSION || error==PD_ERR_HEATER_OFFLINE || error==-429) return error;
    return !error && applied(step,out) ? 0 : unknown;
}
int ariston_command(AristonSession *s,int action,AristonRequest request,HeaterReading *out) {
    int power=action==PD_HEAT_OFF || action==PD_HEAT_ON;
    if (!s->token[0] || !s->count || action<0 || action>=PD_HEAT_ACTIONS)
        return power?PD_ERR_POWER_UNKNOWN:PD_ERR_MODE_UNKNOWN;
    int error=read_device(s,1,request,out);
    if (error) return error;
    if (power && out->power==action) return 0;
    if (!power && out->power==1 && pd_heater_current_mode(out)==action) return 0;
    if (!pd_heater_can_change(out,action)) return power?PD_ERR_POWER_UNKNOWN:PD_ERR_MODE_UNKNOWN;
    if (power) return write_step(s,action==PD_HEAT_ON?STEP_ON:STEP_OFF,request,out);
    if (action==PD_HEAT_BOOST) return write_step(s,STEP_BOOST,request,out);

    /* Leave Boost or a program before choosing the final Eco flag.
       Abort on an unconfirmed transition, power loss or missing data. */
    if (out->mode!=AR_MANUAL) {
        error=write_step(s,STEP_MANUAL,request,out);
        if (error) return error;
        if (pd_heater_current_mode(out)==action) return 0;
        if (out->eco<0) return PD_ERR_MODE_UNCONFIRMED;
    }
    return write_step(s,action==PD_HEAT_ECO?STEP_ECO_ON:STEP_ECO_OFF,request,out);
}
