#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define PD_EF_TEST
#include <assert.h>
/* Exercise the actual parser, signer, worker, persistence and power gates
   without exposing user keys or connecting to a device. */
#include "../src/ecoflow.c"

#define DELTA "D3N1TEST00000001"
#define RIVER "R611TEST00000002"
#define LIST "{\"code\":\"0\",\"data\":["
#define D "{\"sn\":\"" DELTA "\",\"online\":1,\"productName\":\"DELTA 3 MAX\"}"
#define R "{\"sn\":\"" RIVER "\",\"online\":true,\"deviceName\":\"Kitchen\"}"
static const char *both=LIST R ",{\"sn\":\"D3M1TEST00000003\",\"online\":1}," D "]}";
static const char *delta_on="{\"code\":0,\"data\":{\"cmsBattSoc\":85.8,\"cmsChgDsgState\":2,"
    "\"flowInfoAcOut\":2,\"powInSumW\":956.1,\"powOutSumW\":-218}}";
static const char *delta_off="{\"code\":\"0\",\"data\":{\"cms_batt_soc\":83,\"cms_chg_dsg_state\":1,"
    "\"flow_info_ac_out\":4,\"pow_in_sum_w\":0,\"pow_out_sum_w\":17}}";
#define RQ "{\"code\":\"0\",\"data\":{\"pd.soc\":64,\"pd.wattsOutSum\":38,\"inv.inputWatts\":0,\"mppt.inWatts\":0,"
#define CFG "\"mppt.cfgAcXboost\":0,\"mppt.cfgAcOutVol\":230,\"mppt.cfgAcOutFreq\":50,"
static const char *river_off=RQ CFG "\"mppt.cfgAcEnabled\":0}}";
static const char *river_on=RQ CFG "\"mppt.cfgAcEnabled\":1,\"bms_emsStatus.chgState\":1}}";
static const char *list,*delta,*river,*limited,*reject_put;
static const char *refused="{\"code\":\"1006\",\"message\":\"Current device is not allowed to get device info\"}";
static int posts,signins,account_reads,expire_once,interrupt_login;
static const char *login_result="{\"code\":\"0\",\"data\":{\"token\":\"test.session.1\"}}";
static const char *account_result;
#define SOC "{\"code\":\"0\",\"data\":{\"bound\":{\"" DELTA "\":{\"soc\":12},\"" RIVER "\":{\"online\":1,\"soc\":\"68\"}}}}"
static int calls,writes,blocked,drop,unchanged,cut_after_get,pause_at_put;
int pd_network_blocked(void) { return blocked; }
static void settle(const Job *job) { assert(allowed(job)); }
static int transport(const Job *job,const Request *r,char **out) {
    assert(allowed(job) && !blocked);
    if (r->op==POST_LOGIN || r->op==GET_ACCOUNT) {
        assert(job->action.target==EF_READ && !r->signature[0] && !r->nonce[0]);
        assert(!strstr(r->url,"@") && !strstr(r->url,"test.session"));
        if (r->op==POST_LOGIN) {
            signins++;
            assert(!strcmp(r->url,"https://api-e.ecoflow.com/auth/login"));
            assert(!strcmp(r->body,"{\"email\":\"sim@example.invalid\",\"password\":\"c2ltLXBhc3M=\","
                                   "\"scene\":\"IOT_APP\",\"userType\":\"ECOFLOW\"}"));
            *out=strdup(login_result);
            if (interrupt_login) ef_pause(1);
        } else {
            account_reads++;
            assert(!strcmp(r->url,"https://api-e.ecoflow.com/iot-service/user/device"));
            assert(!*r->body && valid_session(&job->river,&job->account));
            if (expire_once) { expire_once=0; return EF_AUTH; }
            if (!account_result) return EF_CLOUD;
            *out=strdup(account_result);
        }
        return EF_OK;
    }
    assert(strlen(r->signature)==64 && strlen(r->stamp)==13 && strlen(r->nonce)==6);
    assert(!strstr(r->url,"example") && !strstr(r->body,"example"));
    const char *root="https://api-e.ecoflow.com/iot-open/sign/device/";
    assert(!strncmp(r->url,root,strlen(root)));
    const char *path=r->url+strlen(root),*result;
    calls++;
    if (!strcmp(path,"list")) { assert(r->op==GET_LIST && !r->body[0]); result=list; }
    else if (!strcmp(path,"quota/all?sn=" DELTA)) { assert(r->op==GET_ALL && !r->body[0]); result=delta; }
    else if (!strcmp(path,"quota/all?sn=" RIVER)) { assert(r->op==GET_ALL && !r->body[0]); result=river; }
    else if (r->op==POST_READ) {
        assert(!strcmp(path,"quota") && job->action.target==EF_READ && limited);
        assert(!strcmp(r->body,"{\"sn\":\"" RIVER "\",\"params\":{\"quotas\":["
                     "\"pd.soc\",\"pd.wattsOutSum\",\"inv.inputWatts\",\"mppt.inWatts\","
                     "\"pd.typecChaWatts\",\"mppt.cfgAcEnabled\"]}}"));
        posts++;
        result=limited;
    } else {
        assert(r->op==PUT_AC && !strcmp(path,"quota") && job->action.target>=0);
        writes++;
        if (reject_put) { *out=strdup(reject_put); return EF_OK; }
        Json doc;
        assert(j_parse(&doc,r->body,strlen(r->body)));
        int p=j_get(&doc,0,"params"),flag;
        if (job->action.target==0) {
            assert(j_equal(&doc,j_get(&doc,0,"sn"),DELTA));
            assert(number(&doc,0,"cmdFunc",255)==254 && number(&doc,0,"cmdId",20)==17);
            assert(j_bool(&doc,j_get(&doc,p,"cfgAcOutOpen"),&flag));
            assert(flag==job->action.enabled);
            if (!unchanged) delta=flag?delta_on:delta_off;
        } else {
            assert(j_equal(&doc,j_get(&doc,0,"sn"),RIVER));
            assert(j_equal(&doc,j_get(&doc,0,"operateType"),"acOutCfg") && number(&doc,0,"moduleType",10)==5);
            assert(number(&doc,p,"enabled",1)==job->action.enabled);
            assert(number(&doc,p,"out_voltage",240)==230 && number(&doc,p,"out_freq",60)==50);
            assert(number(&doc,p,"xboost",1)==0);
            if (!unchanged) river=job->action.enabled?river_on:river_off;
        }
        j_free(&doc);
        if (pause_at_put) ef_pause(1);
        if (drop) return EF_CLOUD;
        result="{\"code\":\"0\",\"message\":\"Success\"}";
    }
    if (cut_after_get && strstr(path,"quota/all")) blocked=1;
    *out=strdup(result); assert(*out);
    return EF_OK;
}
static void signatures(void) {
    Account a={.access="exampleAccess",.secret="exampleSecret"};
    Request r={.nonce="123456",.stamp="1800000000123"};
    /* Independent Python hmac.new(..., 'sha256') fixtures. */
    assert(sign_request(&a,"",&r) && !strcmp(r.signature,"f2220306cf76e8d059c46f61229b8f75faa24a5a8dd78a88df28aee3788b6b35"));
    assert(sign_request(&a,"sn=" DELTA,&r) && !strcmp(r.signature,"8af86feae6083a504fb0aa207359d9fa6f1db9ef36723d31a680cc9bb3a02a8b"));
    assert(sign_request(&a,"cmdFunc=254&cmdId=17&dest=2&dirDest=1&dirSrc=1&needAck=true&params.cfgAcOutOpen=false&sn=" DELTA,&r)
           && !strcmp(r.signature,"ccea49a11c0e90340db0bc277cfdac815b653bf37767167377e72a58b8124009"));
    assert(sign_request(&a,"id=123456&moduleType=5&operateType=acOutCfg&params.enabled=1&params.out_freq=50&params.out_voltage=230&params.xboost=0&sn=" RIVER "&version=1.0",&r)
           && !strcmp(r.signature,"38da290dcb92fbad7a0c027219936e755706e65c36e303465baabd0ee7d3ccba"));
    char fields[420];
    assert(river_fields(RIVER,&r,fields,sizeof(fields)));
    assert(sign_request(&a,fields,&r) && !strcmp(r.signature,"d3699e7644cf21f9bf31e677a0230043744af14e9b484e4737f49ccb63d1c585"));
    assert(!river_fields(RIVER,&r,fields,8));
    puts("PASS: EcoFlow HMAC vectors for list, full and selected reads and both AC actions");
}
static EfView v;
static EfAction flip(int i) {
    const EfStation *s=&v.station[i];
    return (EfAction){i,!s->ac,s->sample,pd_monotonic()+15};
}
static void wait_job(void) {
    for (int i=0;i<2000;i++) {
        ef_snapshot(&v);
        if (!v.busy) return;
        nanosleep(&(struct timespec){0,1000000},NULL);
    }
    assert(!"worker timeout");
}
static void submit(EfAction a) { assert(ef_dispatch(a,1)); wait_job(); }
static void read_all(void) { submit((EfAction){.target=EF_READ}); }

static void river_errors(void) {
    int w=writes;
    list=both; delta=delta_on; river=refused;
    limited="{\"code\":\"0\",\"data\":{\"pd.soc\":\"57\",\"pd.wattsOutSum\":32,"
            "\"inv.inputWatts\":0,\"mppt.inWatts\":0,\"pd.typecChaWatts\":0,\"mppt.cfgAcEnabled\":1}}";
    assert(ef_login("exampleAccess","exampleSecret",1));
    int n=calls;
    read_all();
    EfStation *r=&v.station[EF_RIVER];
    assert(calls==n+4 && posts==1 && !v.error && v.linked && v.station[0].percent==86);
    assert(!r->error && !r->code && r->percent==57 && r->ac==1 && r->flow==EF_DISCHARGE);
    assert(!r->controllable && !ef_dispatch(flip(1),1) && writes==w);
    limited=river_on; /* Even unsolicited configuration must not enable writes. */
    read_all();
    assert(calls==n+7 && posts==2 && r->percent==64 && !r->controllable);
    limited=refused;
    read_all(); assert(r->error==EF_DENIED && r->code==1006 && r->sample==2 && posts==3);
    river=river_off; read_all(); assert(posts==3 && !r->error && !r->code && r->controllable);
    ef_logout();
    puts("PASS: RIVER selected readings, read-only control gate, single read per subsequent refresh and recovery");

    river=limited=refused;
    assert(ef_login("exampleAccess","exampleSecret",1));
    read_all();
    assert(!v.error && !v.station[0].error && v.station[0].controllable && v.linked);
    assert(!r->sample && r->code==1006 && r->error==EF_DENIED && !ef_dispatch(flip(1),1));
    n=calls; read_all(); assert(calls==n+3 && posts==4 && r->error==EF_DENIED);
    assert(v.saved);
    ef_stop(); assert(ef_start(".","/tmp/test.pem"));
    ef_snapshot(&v); assert(v.saved && v.linked && v.eu && !r->sample);
    ef_pause(0); read_all(); assert(v.saved && r->error==EF_DENIED && posts==5);
    submit(flip(0)); assert(writes==w+1 && v.station[0].ac==0 && r->error==EF_DENIED);
    river="{\"code\":1006,\"message\":\"invalid parameter\"}";
    read_all(); assert(r->error==EF_PARAMETER && r->code==1006);
    river="{\"code\":\"1006\",\"message\":\"opaque " RIVER "\"}";
    read_all(); assert(r->error==EF_CLOUD && r->code==1006);
    river=river_off; read_all(); assert(!r->error && !r->code && r->controllable);
    ef_logout();
    puts("PASS: RIVER access refusal, parameter error and unknown 1006 remain distinct and DELTA stays usable");

    assert(ef_login("exampleAccess","exampleSecret",1));
    list=refused; read_all(); assert(v.error==EF_AUTH && v.code==1006 && posts==5);
    list=both; delta=refused; read_all();
    assert(!v.error && v.station[0].error==EF_DENIED && posts==5 && r->controllable);
    delta=delta_on; river=refused;
    submit(flip(1)); assert(r->error==EF_DENIED && writes==w+1 && posts==5);
    river=river_off; read_all();
    reject_put=refused; submit(flip(1)); reject_put=NULL;
    assert(r->error==EF_UNCONFIRMED && r->code==1006 && writes==w+2 && posts==5);
    list=LIST R "]}"; river=refused;
    cut_after_get=1; read_all(); assert(posts==5 && writes==w+2);
    blocked=cut_after_get=0;
    limited="{\"code\":0,\"data\":{\"pd.wattsOutSum\":24}}";
    read_all(); assert(posts==6 && r->error==EF_DENIED && r->code==1006 && !ef_dispatch(flip(1),1));
    ef_logout();
    puts("PASS: no selective reads on list errors, DELTA, preflight, AC or pause, and no repeated writes");
}

static void app_account(const char *dir) {
    int w=writes;
    EfStation *s=&v.station[EF_RIVER];
    list=both; delta=delta_on; river=limited=refused;
    assert(ef_login("exampleAccess","exampleSecret",1));
    assert(!ef_river_login("sim@example.invalid","sim-pass"));
    read_all(); assert(!v.error && s->error==EF_DENIED && !v.river_app);
    assert(!ef_river_login("bad\nheader@example.invalid","test"));
    assert(!ef_river_login("sim@example.invalid",""));
    assert(ef_river_login("sim@example.invalid","sim-pass"));
    account_result="{\"code\":0,\"data\":{\"bound\":[{\"sn\":\"R611TEST00000077\",\"soc\":89}]}}";
    read_all(); assert(!v.river_app && s->error==EF_APP_MISSING && !s->sample);
    RiverSession saved;
    assert(!pd_account_load(PD_ACCOUNT_RIVER,&saved,sizeof(saved)));
    assert(ef_river_login("sim@example.invalid","sim-pass"));
    int start=calls;
    account_result=SOC;
    read_all();
    assert(v.river_app && v.river_saved && !s->error && !s->code && s->percent==68);
    assert(s->ac==-1 && s->input==-1 && s->output==-1 && s->flow==EF_UNKNOWN);
    assert(!s->controllable && !ef_dispatch(flip(1),1) && calls==start+2);
    assert(signins==2 && account_reads==2 && writes==w);
    assert(pd_account_load(PD_ACCOUNT_RIVER,&saved,sizeof(saved)) && !strcmp(saved.sn,RIVER));
    assert(!strcmp(saved.password,"sim-pass") && !strcmp(saved.email,"sim@example.invalid"));
    ef_stop(); assert(ef_start(dir,"cacert.pem"));
    ef_snapshot(&v); assert(v.river_saved && v.river_app && !s->sample && v.linked);
    ef_pause(0); read_all(); assert(signins==2 && account_reads==3 && s->percent==68);
    assert(v.station[0].controllable);
    submit(flip(0)); assert(writes==w+1 && !v.station[0].ac && account_reads==3);
    assert(v.river_app && !s->controllable && s->percent==68);
    puts("PASS: exact RIVER account binding, charge-only data, encrypted restart, DELTA controls stay independent");

    account_result="{\"code\":0,\"data\":{\"share\":{\"group\":[{\"sn\":\"" RIVER "\",\"online\":true,"
        "\"params\":{\"pd.soc\":46,\"pd.wattsInSum\":30,\"pd.wattsOutSum\":5,\"mppt.cfgAcEnabled\":1}}]}}}";
    read_all();
    assert(!s->error && s->percent==46 && s->flow==EF_CHARGE && s->estimated && s->ac==1);
    assert(!s->controllable && !ef_dispatch(flip(1),1));
    unsigned sample=s->sample;
    account_result="{\"code\":0,\"data\":{\"bound\":{\"" RIVER "\":{\"online\":0,\"soc\":99}}}}";
    read_all(); assert(s->error==EF_OFFLINE && s->sample==sample);
    account_result="{\"code\":\"0\",\"data\":{\"bound\":{\"" RIVER "\":{\"soc\":101}}}}";
    read_all(); assert(s->error==EF_APP_EMPTY && s->sample==sample);
    account_result="{\"code\":0,\"data\":{\"bound\":{\"" RIVER "\":{\"sn\":\"" DELTA "\",\"soc\":99}}}}";
    read_all(); assert(s->error==EF_APP_MISSING && s->sample==sample && v.river_saved);
    list=LIST D ",{\"sn\":\"" RIVER "\",\"online\":0}]}";
    int offline_reads=account_reads; read_all();
    assert(s->error==EF_OFFLINE && account_reads==offline_reads && s->sample==sample);
    list=both;
    account_result=NULL; read_all(); assert(s->error==EF_CLOUD && s->sample==sample && v.river_saved);
    account_result="{\"code\":403}"; read_all(); assert(s->error==EF_APP_REFUSED && signins==2);
    account_result=SOC; list=refused; read_all();
    assert(v.station[0].error && !s->error && s->percent==68 && !ef_dispatch(flip(0),1));
    list=both;
    puts("PASS: grouped RIVER data, missing/offline/ambiguous records, no renewal for 403, timeout or developer rejection");

    expire_once=1;
    login_result="{\"code\":0,\"data\":{\"token\":\"test.session.2\"}}";
    int n=account_reads;
    read_all(); assert(signins==3 && account_reads==n+2 && !s->error);
    assert(pd_account_load(PD_ACCOUNT_RIVER,&saved,sizeof(saved)) && !strcmp(saved.token,"test.session.2"));
    account_result="{\"code\":\"401\"}"; read_all();
    assert(s->error==EF_APP_AUTH && signins==4 && account_reads==n+4);
    ef_stop(); assert(ef_start(dir,"cacert.pem")); ef_pause(0);
    read_all(); assert(s->error==EF_APP_AUTH && signins==4 && account_reads==n+4);
    ef_river_logout(); ef_snapshot(&v);
    assert(!v.river_app && !v.river_saved && v.linked && v.saved && !s->sample);
    assert(!pd_account_load(PD_ACCOUNT_RIVER,&saved,sizeof(saved)));
    read_all(); assert(s->error==EF_DENIED);
    interrupt_login=1;
    assert(ef_river_login("sim@example.invalid","sim-pass"));
    read_all(); ef_stop(); interrupt_login=0;
    assert(!pd_account_load(PD_ACCOUNT_RIVER,&saved,sizeof(saved)));
    assert(ef_start(dir,"cacert.pem")); ef_pause(0); read_all();
    assert(v.linked && !v.river_app && account_reads==n+4);
    assert(ef_river_login("sim@example.invalid","sim-pass"));
    account_result=SOC; read_all(); assert(v.river_saved);
    ef_logout();
    assert(!pd_account_load(PD_ACCOUNT_RIVER,&saved,sizeof(saved)) && writes==w+1);
    puts("PASS: one account renewal, no credential loop after restart, cancel on pause and independent deletion");
}

int main(void) {
    signatures();
    char dir[]="build/ecoflow-XXXXXX"; assert(mkdtemp(dir));
    const unsigned char seed[32]={9,8,7};
    assert(pd_accounts_open(dir,seed,"sim-reader","test"));
    assert(ef_start(dir,"cacert.pem"));
    assert(!ef_login("exampleAccess","exampleSecret",1));
    ef_pause(0);
    assert(!ef_login("x\ncontent","secret",1));
    assert(ef_login("exampleAccess","exampleSecret",1));
    Account saved;
    ef_snapshot(&v); assert(v.saved && v.linked && !calls);
    assert(pd_account_load(PD_ACCOUNT_ECOFLOW,&saved,sizeof(saved)));
    assert(!strcmp(saved.access,"exampleAccess") && !strcmp(saved.secret,"exampleSecret"));
    assert(!*saved.sn[0] && !*saved.sn[1] && saved.eu);
    /* Exit immediately before any HTTP transaction or validated device list. */
    ef_stop(); pd_accounts_close();
    assert(pd_accounts_open(dir,seed,"sim-reader","test") && ef_start(dir,"cacert.pem"));
    ef_snapshot(&v); assert(v.linked && v.saved && v.eu && !calls);
    ef_pause(0); assert(!ef_dispatch(flip(1),1));
    list="{\"code\":\"1001\"}";
    read_all(); assert(v.error==EF_AUTH && v.code==1001 && !writes && v.saved);
    assert(pd_account_load(PD_ACCOUNT_ECOFLOW,&saved,sizeof(saved)));
    puts("PASS: encrypted keys and region survive immediate close and failed discovery without granting control");
    list=both; delta=delta_on; river=river_off; read_all();
    assert(!v.error && v.station[0].percent==86 && v.station[0].ac==1 && v.station[0].flow==EF_CHARGE);
    assert(v.station[0].input==956 && v.station[0].output==218);
    assert(v.station[1].percent==64 && v.station[1].flow==EF_DISCHARGE && v.station[1].estimated);
    assert(!v.station[1].ac && v.station[1].controllable && !writes);
    ef_stop(); assert(ef_start(dir,"/tmp/test.pem"));
    ef_snapshot(&v); assert(v.linked && v.eu && !v.station[0].sample);
    assert(pd_account_load(PD_ACCOUNT_ECOFLOW,&saved,sizeof(saved)));
    assert(!strcmp(saved.sn[0],DELTA) && !strcmp(saved.sn[1],RIVER));
    ef_pause(0);
    read_all(); assert(v.linked && !v.error);
    puts("PASS: EcoFlow discovery, charge flow, input/output power and encrypted restart");
    EfAction old=flip(0); read_all(); assert(!ef_dispatch(old,1));
    old=flip(0); old.deadline=pd_monotonic()-1; assert(!ef_dispatch(old,1));
    submit(flip(0)); assert(writes==1 && !v.station[0].error && v.station[0].ac==0 && v.station[0].flow==EF_DISCHARGE);
    submit(flip(1)); assert(writes==2 && !v.station[1].error && v.station[1].ac && v.station[1].flow==EF_CHARGE);
    submit(flip(1)); assert(writes==3 && !v.station[1].ac);
    submit(flip(0)); assert(writes==4 && v.station[0].ac);
    river=river_on; submit(flip(1)); assert(v.station[1].error==EF_CHANGED && writes==4);
    river=RQ "\"mppt.cfgAcEnabled\":1}}"; read_all();
    assert(!v.station[1].controllable && !ef_dispatch(flip(1),1));
    river=river_off; read_all();
    delta="{\"code\":0,\"data\":{\"cmsBattSoc\":101}}";
    submit(flip(0)); assert(v.station[0].error==EF_DATA && writes==4 && !ef_dispatch(flip(0),1));
    delta=delta_on; read_all();
    puts("PASS: independent AC on/off, preflight, companion settings, stale and incomplete readings");
    list=LIST R ",{\"sn\":\"" DELTA "\",\"online\":0}]}";
    submit(flip(0)); assert(v.station[0].error==EF_OFFLINE && writes==4);
    read_all(); assert(!v.station[1].error && !ef_dispatch(flip(0),1));
    list=LIST D "," D "]}"; read_all();
    assert(v.station[0].error==EF_DUPLICATE && v.station[1].error==EF_MISSING);
    list=LIST "{\"sn\":\"D3N1TEST00000004\",\"online\":1}]}";
    read_all(); assert(v.station[0].error==EF_CHANGED);
    list=LIST "{\"sn\":\"" DELTA "\",\"online\":1,\"productName\":\"DELTA 3 MAX PLUS\"}]}";
    read_all(); assert(v.station[0].error==EF_MISSING);
    list="bad response"; read_all(); assert(v.error==EF_DATA && !v.code);
    list=both; river="{\"code\":\"-2\",\"message\":\"offline\"}";
    read_all(); assert(v.station[1].code== -2 && v.station[1].error && !v.station[0].error);
    river=river_off;
    list=both; read_all();
    EfAction a=flip(0);
    int n=calls;
    assert(ef_dispatch(a,0)); ef_snapshot(&v);
    assert(v.linked && v.error==EF_WIFI && calls==n && !ef_dispatch(a,1));
    read_all();
    puts("PASS: offline, duplicate, changed, wrong model, Wi-Fi loss and malformed JSON");
    unchanged=1; submit(flip(0)); assert(v.station[0].error==EF_UNCONFIRMED && writes==5);
    unchanged=0; read_all();
    drop=1; submit(flip(1)); assert(v.station[1].error==EF_UNCONFIRMED && writes==6);
    drop=0; read_all(); assert(v.station[1].ac && writes==6);
    cut_after_get=1; submit(flip(0)); assert(writes==6 && !ef_dispatch(flip(0),1));
    blocked=cut_after_get=0;
    read_all();
    pause_at_put=1; submit(flip(0)); ef_stop(); pause_at_put=0;
    assert(writes==7);
    assert(ef_start(dir,"cacert.pem")); ef_pause(0); read_all();
    assert(writes==7 && !v.station[0].ac);
    ef_logout(); ef_snapshot(&v); assert(!v.linked && !v.station[0].sample);
    assert(!pd_account_load(PD_ACCOUNT_ECOFLOW,&saved,sizeof(saved)));
    river_errors();
    app_account(dir);
    ef_stop(); pd_accounts_close();
    assert(ef_start(dir,"cacert.pem")); ef_pause(0);
    assert(ef_login("exampleAccess","exampleSecret",0));
    ef_snapshot(&v); assert(v.linked && !v.saved && !v.eu && pd_account_notice()==PD_STORE_UNAVAILABLE);
    ef_stop();
    assert(pd_accounts_open(dir,seed,"sim-reader","test") && ef_start(dir,"cacert.pem"));
    ef_snapshot(&v); assert(!v.linked && !v.saved);
    ef_pause(0); assert(ef_login("exampleAccess","exampleSecret",0));
    ef_stop(); assert(ef_start(dir,"cacert.pem"));
    ef_snapshot(&v); assert(v.linked && v.saved && !v.eu);
    ef_logout(); ef_stop(); assert(ef_start(dir,"cacert.pem"));
    ef_snapshot(&v); assert(!v.linked && !v.saved);
    ef_stop(); pd_accounts_close(); assert(!rmdir(dir));
    puts("PASS: memory-only state when protected storage is unavailable, global region and explicit deletion");
    puts("PASS: no repeat writes on lost reply, changed state, quiet boundary, page exit or restart");
    return 0;
}
