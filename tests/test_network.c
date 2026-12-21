#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "dashboard.h"
#include "ariston.h"
#include "accounts.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *fixture(const char *name) {
    char path[128];
    snprintf(path, sizeof(path), "tests/fixtures/%s.json",name);
    FILE *f=fopen(path,"rb"); assert(f);
    assert(!fseek(f,0,SEEK_END)); long len=ftell(f); rewind(f);
    char *body=calloc(1,(size_t)len+1); assert(body);
    assert(fread(body,1,(size_t)len,f)==(size_t)len); fclose(f); return body;
}
static time_t wall_override;
time_t pd_test_wall(void) {
    if (wall_override) return wall_override;
    time_t t=time(NULL);
    struct tm now;
    assert(localtime_r(&t,&now));
    now.tm_hour=12; now.tm_isdst=-1;
    return mktime(&now);
}
static int missing_house,house_checks,plan_checks,copy_checks;
static int remap; /* Morning and evening directory snapshots for the same board. */
static int injected_error, archive_requests, alert_requests, map_requests, bad_map;
unsigned char *pd_test_map(const char *url,size_t *length,int *error) {
    assert(!strcmp(url,"https://ubilling.net.ua/aerialalerts/?map=rednight"));
    map_requests++;
    if (bad_map) { *error=-503; return NULL; }
    FILE *f=fopen("tests/fixtures/rednight.png","rb"); assert(f);
    assert(!fseek(f,0,SEEK_END)); long len=ftell(f); rewind(f);
    unsigned char *png=calloc(1,len); assert(png && fread(png,1,len,f)==(size_t)len);
    fclose(f); *length=len; return png;
}
char *pd_test_address(const char *url,const char *post,const char *token,int *error) {
    (void)error;
    assert(!strcmp(url,"https://www.dtek-kem.com.ua/ua/ajax"));
    assert(!strcmp(token,"fixture") && strstr(post,"method=getHomeNum") && strstr(post,"updateFact"));
    assert(strstr(post,"%D0%A2%D0%B5%D1%81") && !strstr(post,"&house="));
    house_checks++;
    if (remap==5) return fixture("dtek-house");
    if (missing_house) return strdup("{\"result\":true,\"data\":{\"20В\":{\"sub_type_reason\":[\"GPV1.1\"]}}}");
    return strdup((remap==2 || remap==3)?
        "{\"result\":true,\"data\":{\"20\":{\"sub_type_reason\":[\"GPV1.1\"]}}}":
        "{\"result\":true,\"data\":{\"20В\":{\"sub_type_reason\":[\"GPV1.1\"]},\"20\":{\"sub_type_reason\":[\"GPV47.1\"]}}}");
}
char *pd_test_download(const char *url,int *error) {
    if (injected_error) {
        *error=injected_error;
        return NULL;
    }
    assert(!strncmp(url,"https://",8));
    assert(!strstr(url,"yasno.ua") && !strstr(url,"planned-outages"));
    if (!strcmp(url,"https://www.dtek-kem.com.ua/ua/shutdowns")) {
        plan_checks++;
        if (remap==4 || remap==6 || remap==7) return strdup("<html>Browser check</html>");
        if (remap==5) return strdup("<meta name=\"csrf-token\" content=\"fixture\">");
        char *copy=fixture("dtek");
        char *fact=strstr(copy,"\"fact\": ")+8;
        *strstr(fact,",\n  \"lastUpdateStatus\"")=0;
        if (!remap) {
            time_t t=pd_test_wall();
            struct tm local;
            localtime_r(&t,&local);
            local.tm_hour=local.tm_min=local.tm_sec=0; local.tm_isdst=-1;
            char stamp[32];
            snprintf(stamp,sizeof(stamp),"%ld",(long)mktime(&local));
            for (char *p=fact;(p=strstr(p,"1797285600"));p+=10) memcpy(p,stamp,10);
            strftime(stamp,sizeof(stamp),"%d.%m.%Y 00:00",&local);
            memcpy(strstr(fact,"15.12.2026 06:00"),stamp,16);
        }
        if (remap==3) memcpy(strstr(fact,"GPV1.1"),"GPV5.1",6);
        char *page=calloc(1,strlen(fact)+150); assert(page);
        sprintf(page,"<meta name=\"csrf-token\" content=\"fixture\"><script>DisconSchedule.fact = %s; </script>",fact);
        free(copy); return page;
    }
    if (!strcmp(url,"https://raw.githubusercontent.com/uapowerguardkit/outage-data-ua/main/data/kyiv.json")) {
        copy_checks++;
        char *data=fixture("dtek-dec16");
        if (remap==6) memcpy(strstr(data,"21:37"),"20:00",5);
        if (remap==7) memcpy(strstr(data,"GPV47.1"),"GPV49.1",7);
        return data;
    }
    if (strstr(url,"air-quality")) {
        assert(strstr(url,"current=european_aqi,pm2_5,pm10")); return fixture("air");
    }
    if (strstr(url,"forecast?")) {
        assert(strstr(url,"&hourly=") && strstr(url,"sunrise,sunset")); return fixture("weather");
    }
    if (strstr(url,"/NBU_Exchange/exchange_site?")) {
        int eur=strstr(url,"valcode=eur")!=NULL;
        RateHistory h={0}; pd_history_align(&h,time(NULL));
        archive_requests++;
        char *json=calloc(1,4096); assert(json); int n=0;
        for (int i=0;i<PD_DAYS;i++)
            n+=snprintf(json+n,4096-n,"%s{\"cc\":\"%s\",\"exchangedate\":\"%s\",\"rate_per_unit\":%d}",
                        i?",":"[",eur?"EUR":"USD",h.dates[i],eur?44:40);
        strcpy(json+n,"]");
        return json;
    }
    if (strstr(url,"bank.gov.ua")) return fixture("nbu");
    if (strstr(url,"privatbank.ua")) return fixture("bank");
    if (!strcmp(url,"https://ubilling.net.ua/aerialalerts/")) { alert_requests++; return fixture("ubilling"); }
    assert(!"unexpected URL"); return NULL;
}
static void wait_for_batch(void) {
    struct timespec delay = {0,10000000};
    for (int i=0; i<300 && pd_network_busy(); ++i) nanosleep(&delay,NULL);
    assert(!pd_network_busy());
}
/* This transport only accepts the fixed Ariston endpoints and synthetic data. */
static double simulated_clock;
double pd_test_monotonic(void) { return simulated_clock ? simulated_clock : pd_monotonic(); }
static int commands,command_error,command_value,delay_readback;
static const char *after_switch;
static int signins,discoveries,readings,ariston_error,list_error;
static int settings_error,token_expired,renewed,reject_login;
static const char *plants_reply="[{\"gw\":\"A-12\",\"name\":\"Velis Pro Dry WiFi 80\",\"wheType\":6},"
                               "{\"gw\":\"B\",\"name\":\"Other\",\"wheType\":1}]";
static const char *reading_reply="{\"gw\":\"A-12\",\"temp\":52.5,\"reqTemp\":60,"
                                 "\"heatReq\":true,\"on\":1,\"avShw\":2}";
/* Scripted, isolated Ariston account. A wrong path, payload or extra POST fails. */
typedef struct { const char *route,*body,*reply; } ExpectedMode;
static ExpectedMode steps[2];
static int mode_account,written,expected,settings_reads;
static void expect_mode(const char *route,const char *body,const char *reply) {
    assert(expected<2);
    steps[expected++]=(ExpectedMode){route,body,reply};
}
static char *mode_request(const char *url,const char *post,int *error) {
    if (!post && !strcmp(url,ARISTON_PLANTS)) return strdup(plants_reply);
    if (!post && !strcmp(url,ARISTON_BASE "velis/medPlantData/LX/plantSettings")) {
        settings_reads++;
        if (settings_error) { *error=settings_error; return NULL; }
        return strdup("{\"MedMaxSetpointTemperatureMax\":80}");
    }
    if (!post) {
        assert(!strcmp(url,ARISTON_BASE "velis/medPlantData/LX"));
        return strdup(reading_reply);
    }
    assert(written<expected);
    ExpectedMode step=steps[written++];
    char endpoint[200];
    snprintf(endpoint,sizeof(endpoint),ARISTON_BASE "velis/medPlantData/LX/%s",step.route);
    assert(!strcmp(url,endpoint) && !strcmp(post,step.body));
    if (!step.reply) { *error=28; return NULL; }
    reading_reply=step.reply;
    return strdup("");
}
char *pd_test_ariston(const char *url,const char *post,const char *token,int *error) {
    if (!strcmp(url,ARISTON_LOGIN)) {
        assert(!token && post && !strcmp(post,"{\"usr\":\"sim@example.invalid\",\"pwd\":\"a\\\"b\\\\c\"}"));
        signins++;
        if (reject_login) { *error=reject_login; return NULL; }
        if (token_expired) {
            token_expired=0; renewed=1;
            return strdup("{\"token\":\"renewed.test\"}");
        }
        if (ariston_error==-400) { *error=-400; return NULL; }
        if (ariston_error==-1) return strdup("{\"token\":\"bad\\r\\nheader\"}");
        return strdup("{\"token\":\"session.test\"}");
    }
    assert(token && !strcmp(token,renewed?"renewed.test":"session.test"));
    if (token_expired) { assert(!post); *error=token_expired==2?-401:-405; return NULL; }
    if (mode_account) return mode_request(url,post,error);
    if (post) {
        assert(!strcmp(url,ARISTON_BASE "velis/medPlantData/A-12/switch"));
        assert(!strcmp(post,"true") || !strcmp(post,"false"));
        commands++;
        command_value=!strcmp(post,"true");
        if (command_error) { *error=command_error; return NULL; }
        if (!delay_readback) reading_reply=after_switch;
        return strdup("");
    }
    if (!strcmp(url,ARISTON_PLANTS)) {
        discoveries++;
        if (list_error) { *error=list_error; return NULL; }
        return strdup(plants_reply);
    }
    readings++;
    if (ariston_error==-2) {
        pd_heater_logout(); /* A late completion cannot restore the session. */
        return strdup("{\"temp\":33}");
    }
    if (ariston_error) { *error=ariston_error; return NULL; }
    if (!strcmp(url,ARISTON_BASE "velis/plantData/B"))
        return strdup("{\"temp\":44,\"state\":false}");
    assert(!strcmp(url,ARISTON_BASE "velis/medPlantData/A-12"));
    char *result=strdup(reading_reply);
    if (delay_readback && commands && !--delay_readback) reading_reply=after_switch;
    return result;
}
static State fetch_heater(void) {
    State s;
    unsigned mask=pd_network_due(PD_CHECK_HEATER);
    assert(mask==PD_BIT(PD_HEATER));
    pd_network_dispatch(mask,1); wait_for_batch();
    pd_network_snapshot(&s);
    return s;
}
static void heater_login(void) {
    assert(pd_heater_login("sim@example.invalid","a\"b\\c"));
}
static void test_heater(void) {
    char path[]="build/check-heater-XXXXXX"; assert(mkdtemp(path));
    Config c; State s;
    pd_config_defaults(&c);
    c.prefs.enabled=PD_BIT(PD_HEATER);
    assert(pd_network_start(&c,path));
    assert(!pd_network_due(PD_AUTO) && !pd_network_due(PD_REFRESH));
    assert(!pd_network_due(PD_CHECK_HEATER) && pd_network_delay_ms()==60000);
    assert(!pd_heater_login("","x") && !pd_heater_login("x",""));
    heater_login(); pd_network_dispatch(pd_network_due(PD_CHECK_HEATER),0);
    pd_network_recovered();
    assert(!pd_network_due(PD_AUTO) && !pd_network_due(PD_CHECK_HEATER) && !signins);
    heater_login(); ariston_error=-400; s=fetch_heater();
    assert(!s.heater.connected && s.errors[PD_HEATER]==PD_ERR_LOGIN);
    assert(!pd_network_due(PD_AUTO) && !pd_network_due(PD_CHECK_HEATER));
    heater_login(); ariston_error=-1; s=fetch_heater();
    assert(s.errors[PD_HEATER]==PD_ERR_LOGIN && !discoveries && !readings);
    ariston_error=0; heater_login(); s=fetch_heater();
    assert(s.heater.connected && s.heater.devices==2 && s.heater.index==0);
    assert(s.sources[PD_HEATER].valid && !s.errors[PD_HEATER] && !s.alert_checks);
    assert(!strcmp(s.heater.name,"Velis Pro Dry WiFi 80"));
    HeaterReading v=s.heater.reading;
    assert(v.temperature==52.5 && v.has_target && v.target==60 && v.power==1 && v.heating==1 && v.showers==2);
    assert(!pd_network_due(PD_AUTO) && pd_network_delay_ms()==60000);
    for (int m=10;m<=60;m+=10) {
        c.prefs.heater_minutes=m;
        pd_network_configure(&c.prefs);
        assert(!pd_network_due(PD_AUTO));
    }
    assert(pd_network_due(PD_REFRESH)==PD_BIT(PD_HEATER));
    time_t stamp=s.sources[PD_HEATER].fetched;
    reading_reply="{\"reqTemp\":65}"; s=fetch_heater();
    assert(s.errors[PD_HEATER]==PD_ERR_DATA && s.sources[PD_HEATER].failed);
    assert(s.heater.reading.temperature==52.5 && s.sources[PD_HEATER].fetched==stamp);
    reading_reply="{\"gw\":\"B\",\"temp\":11}"; s=fetch_heater();
    assert(s.errors[PD_HEATER]==PD_ERR_DATA);
    reading_reply="{\"temp\":48,\"online\":false}"; s=fetch_heater();
    assert(s.errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE);
    ariston_error=-429; s=fetch_heater();
    assert(s.errors[PD_HEATER]==-429 && !pd_network_due(PD_AUTO));
    ariston_error=0;
    assert(pd_heater_next()); pd_network_snapshot(&s);
    assert(s.heater.index==1 && !s.sources[PD_HEATER].valid);
    s=fetch_heater(); v=s.heater.reading;
    assert(!s.errors[PD_HEATER] && !v.has_target && v.temperature==44 && v.heating==0 && v.showers==-1);
    assert(signins==3 && discoveries==1 && readings==6);
    ariston_error=-405; s=fetch_heater();
    assert(s.errors[PD_HEATER]==-405 && s.heater.connected && s.sources[PD_HEATER].failed);
    assert(s.heater.reading.temperature==44 && !pd_network_due(PD_AUTO));
    pd_heater_logout();
    ariston_error=0;
    plants_reply="[{\"gw\":\"../bad\",\"wheType\":6},{\"gw\":\"x\",\"wheType\":99}]";
    heater_login(); s=fetch_heater();
    assert(!pd_network_due(PD_AUTO) && s.errors[PD_HEATER]==PD_ERR_NO_HEATER && readings==7);
    plants_reply="[{\"gw\":\"B\",\"wheType\":1,\"isOffline48H\":true}]";
    s=fetch_heater(); assert(s.errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE && readings==7);
    plants_reply="[{\"gw\":\"B\",\"wheType\":1}]";
    s=fetch_heater(); assert(s.heater.connected && s.heater.devices==1);
    c.prefs.enabled=0; pd_network_configure(&c.prefs); pd_network_snapshot(&s);
    assert(!s.heater.connected && !s.sources[PD_HEATER].valid && !pd_network_due(PD_CHECK_HEATER));
    c.prefs.enabled=PD_BIT(PD_HEATER); pd_network_configure(&c.prefs);
    assert(!pd_network_due(PD_AUTO) && !pd_network_due(PD_REFRESH));
    heater_login(); s=fetch_heater(); assert(s.heater.connected);
    ariston_error=-2; s=fetch_heater();
    assert(!s.heater.connected && !s.sources[PD_HEATER].valid);
    ariston_error=0;
    heater_login(); s=fetch_heater(); assert(s.heater.connected);
    pd_heater_logout(); pd_network_snapshot(&s);
    assert(!s.heater.connected && !pd_network_due(PD_CHECK_HEATER));
    pd_network_stop();
    assert(!rmdir(path)); /* No token, password, device list or reading written to disk. */
    puts("PASS: Ariston login, discovery, telemetry, device switch, validation, session, privacy and offline recovery");
}
static State heater_action(int target,State before) {
    assert(pd_heater_command(target,before.heater.sample));
    assert(!pd_heater_command(target,before.heater.sample));
    State s; wait_for_batch(); pd_network_snapshot(&s); assert(!s.heater.switching);
    return s;
}
static void test_power(void) {
    char path[]="build/check-switch-XXXXXX"; assert(mkdtemp(path));
    const char *list="[{\"gw\":\"A-12\",\"wheType\":6,\"isOnline\":true}]";
    const char *on="{\"gw\":\"A-12\",\"on\":true,\"temp\":51,\"heatReq\":false}";
    const char *off="{\"gw\":\"A-12\",\"on\":false,\"temp\":49}";
    plants_reply=list; reading_reply=on;
    Config c; pd_config_defaults(&c); c.prefs.enabled=PD_BIT(PD_HEATER);
    simulated_clock=1000;
    assert(pd_network_start(&c,path));
    pd_network_heater_detail(1);
    assert(!pd_network_due(PD_AUTO) && !pd_heater_command(0,0));
    pd_network_heater_detail(0);
    heater_login(); State s=fetch_heater();
    assert(s.heater.reading.power==1 && !s.heater.reading.heating);
    simulated_clock+=599;
    pd_network_heater_detail(1);
    assert(!pd_network_due(PD_AUTO));
    simulated_clock+=1;
    assert(pd_network_due(PD_AUTO)==PD_BIT(PD_HEATER));
    pd_network_heater_detail(0);
    simulated_clock+=3599; assert(!pd_network_due(PD_AUTO));
    simulated_clock+=1; assert(pd_network_due(PD_AUTO)==PD_BIT(PD_HEATER));
    simulated_clock+=700;
    pd_network_heater_detail(1); assert(pd_network_due(PD_AUTO)==PD_BIT(PD_HEATER));
    simulated_clock+=599; assert(!pd_network_due(PD_AUTO));
    simulated_clock++; assert(pd_network_due(PD_AUTO)==PD_BIT(PD_HEATER));
    assert(!pd_heater_command(0,s.heater.sample)); /* stale */
    s=fetch_heater();
    assert(!pd_heater_command(2,s.heater.sample) && !pd_heater_command(1,s.heater.sample));
    assert(!pd_heater_command(0,s.heater.sample-1));
    after_switch=off;
    s=heater_action(0,s);
    assert(commands==1 && !command_value && !s.errors[PD_HEATER] && !s.heater.reading.power);
    after_switch=on; delay_readback=2; /* first read after POST is still off */
    s=heater_action(1,s);
    assert(commands==2 && command_value && !s.errors[PD_HEATER] && s.heater.reading.power==1);
    /* A heater disappearing between the displayed sample and the tap. */
    plants_reply="[{\"gw\":\"A-12\",\"wheType\":6,\"isConnected\":false}]";
    s=heater_action(0,s);
    assert(s.errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE && s.sources[PD_HEATER].failed);
    assert(s.heater.reading.temperature==51 && !pd_heater_command(0,s.heater.sample) && commands==2);
    plants_reply=list; s=fetch_heater(); assert(commands==2 && !s.errors[PD_HEATER]);
    reading_reply="{\"temp\":44,\"on\":true,\"offline\":true}";
    s=heater_action(0,s); assert(s.errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE && commands==2);
    reading_reply=on; s=fetch_heater();
    plants_reply="[{\"gw\":\"other\",\"wheType\":6}]";
    s=heater_action(0,s); assert(s.sources[PD_HEATER].failed && commands==2);
    plants_reply=list; s=fetch_heater();
    reading_reply="{\"temp\":44,\"heatReq\":true}";
    s=heater_action(0,s); assert(s.errors[PD_HEATER]==PD_ERR_POWER_UNKNOWN && commands==2);
    reading_reply=on; s=fetch_heater();
    reading_reply=off; s=heater_action(0,s); /* already off via phone */
    assert(!s.heater.reading.power && !s.errors[PD_HEATER] && commands==2);
    command_error=28; s=heater_action(1,s);
    assert(commands==3 && s.errors[PD_HEATER]==PD_ERR_POWER_UNCONFIRMED && !s.heater.reading.power);
    pd_network_recovered(); assert(!pd_network_due(PD_AUTO));
    command_error=0;
    s=fetch_heater(); assert(commands==3 && !s.heater.reading.power);
    after_switch=off; s=heater_action(1,s);
    assert(commands==4 && s.errors[PD_HEATER]==PD_ERR_POWER_UNCONFIRMED);
    reading_reply="{\"on\":false,\"temp\":null}"; s=fetch_heater();
    assert(s.heater.reading.no_temperature && !s.heater.reading.power);
    after_switch="{\"online\":false,\"on\":true,\"temp\":51}"; s=heater_action(1,s);
    assert(s.errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE && commands==5);
    reading_reply=on; s=fetch_heater();
    command_error=-401; s=heater_action(0,s);
    assert(s.heater.connected && s.errors[PD_HEATER]==PD_ERR_POWER_UNCONFIRMED && commands==6);
    assert(!pd_network_due(PD_AUTO) && !pd_heater_command(0,s.heater.sample));
    command_error=0; s=fetch_heater();
    assert(!s.errors[PD_HEATER] && s.heater.reading.power && commands==6);
    pd_network_stop(); assert(!rmdir(path));
    simulated_clock=0;
    puts("PASS: authenticated power on/off, device identity, offline, no replay, delayed readback, expiry and actual 10/60-minute deadlines");
}
static State change_mode(State s,int action,int error) {
    s=heater_action(action,s);
    assert(written==expected && s.errors[PD_HEATER]==error);
    expected=written=0;
    if (!error) assert(pd_heater_current_mode(&s.heater.reading)==action);
    else assert(s.sources[PD_HEATER].failed && !pd_network_due(PD_AUTO));
    return s;
}
static void test_modes(void) {
    char path[]="build/check-modes-XXXXXX"; assert(mkdtemp(path));
    const char *manual="{\"on\":true,\"temp\":47,\"reqTemp\":60,\"mode\":1,\"eco\":false}";
    const char *eco="{\"on\":true,\"temp\":47,\"mode\":1,\"eco\":1}";
    const char *boost="{\"on\":true,\"temp\":47,\"reqTemp\":60,\"mode\":9,\"eco\":true}";
    const char *offline="{\"online\":false,\"mode\":1,\"eco\":0,\"temp\":47,\"on\":true}";
    const char *list="[{\"gw\":\"LX\",\"wheType\":8}]";
    mode_account=1; plants_reply=list; reading_reply=manual;
    Config c; pd_config_defaults(&c); c.prefs.enabled=PD_BIT(PD_HEATER);
    assert(pd_network_start(&c,path));
    pd_network_heater_detail(1);
    heater_login(); State s=fetch_heater();
    assert(pd_heater_current_mode(&s.heater.reading)==PD_HEAT_MANUAL);
    assert(!pd_heater_command(PD_HEAT_MANUAL,s.heater.sample));
    assert(!pd_heater_command(PD_HEAT_ECO,s.heater.sample+1));
    assert(!pd_heater_command(PD_HEAT_ACTIONS,s.heater.sample));
    expect_mode("switchEco","true",eco);
    s=change_mode(s,PD_HEAT_ECO,0);
    expect_mode("mode","{\"new\":9}",boost);
    s=change_mode(s,PD_HEAT_BOOST,0);
    assert(s.heater.reading.eco==1 && s.heater.reading.target==80 && settings_reads==1);
    assert(!pd_heater_command(PD_HEAT_BOOST,s.heater.sample));
    expect_mode("mode","{\"new\":1}",eco);
    expect_mode("switchEco","false",manual);
    s=change_mode(s,PD_HEAT_MANUAL,0);
    assert(s.heater.reading.target==60 && settings_reads==1);
    expect_mode("mode","{\"new\":9}",boost);
    s=change_mode(s,PD_HEAT_BOOST,0);
    expect_mode("mode","{\"new\":1}",manual);
    expect_mode("switchEco","true",eco);
    s=change_mode(s,PD_HEAT_ECO,0);
    expect_mode("switchEco","false",manual);
    s=change_mode(s,PD_HEAT_MANUAL,0);
    reading_reply=eco; s=change_mode(s,PD_HEAT_ECO,0); /* Already changed in app */
    reading_reply=offline; s=change_mode(s,PD_HEAT_BOOST,PD_ERR_HEATER_OFFLINE);
    assert(!pd_heater_command(PD_HEAT_ECO,s.heater.sample));
    reading_reply=boost; s=fetch_heater();
    expect_mode("mode","{\"new\":1}",offline);
    s=change_mode(s,PD_HEAT_MANUAL,PD_ERR_HEATER_OFFLINE); /* No follow-up Eco write */
    reading_reply=boost; s=fetch_heater();
    expect_mode("mode","{\"new\":1}",boost);
    s=change_mode(s,PD_HEAT_ECO,PD_ERR_MODE_UNCONFIRMED);
    reading_reply=manual; s=fetch_heater();
    expect_mode("mode","{\"new\":9}",NULL);
    s=change_mode(s,PD_HEAT_BOOST,PD_ERR_MODE_UNCONFIRMED);
    pd_network_recovered(); assert(!pd_network_due(PD_AUTO));
    s=fetch_heater(); assert(!written);
    reading_reply="{\"temp\":45,\"on\":false,\"mode\":1,\"eco\":false}";
    s=change_mode(s,PD_HEAT_ECO,PD_ERR_MODE_UNKNOWN);
    s=fetch_heater(); assert(!pd_heater_command(PD_HEAT_BOOST,s.heater.sample));
    reading_reply="{\"temp\":45,\"on\":true,\"mode\":3,\"eco\":false}";
    s=fetch_heater(); assert(!pd_heater_command(PD_HEAT_ECO,s.heater.sample));
    reading_reply="{\"temp\":45,\"on\":true,\"mode\":1}";
    s=fetch_heater(); assert(!pd_heater_command(PD_HEAT_MANUAL,s.heater.sample));
    reading_reply=manual; s=fetch_heater();
    plants_reply="[{\"gw\":\"changed\",\"wheType\":8}]";
    s=change_mode(s,PD_HEAT_ECO,PD_ERR_NO_HEATER);
    pd_heater_logout();
    plants_reply="[{\"gw\":\"LX\",\"wheType\":6}]";
    heater_login(); s=fetch_heater();
    assert(!pd_heater_command(PD_HEAT_BOOST,s.heater.sample));
    reading_reply=boost; s=fetch_heater();
    assert(pd_heater_current_mode(&s.heater.reading)==PD_HEAT_BOOST);
    reading_reply=manual; s=fetch_heater();
    expect_mode("mode","{\"new\":9}",boost);
    s=change_mode(s,PD_HEAT_BOOST,0);
    pd_heater_logout();
    settings_error=-405; reading_reply=boost;
    int prior=settings_reads;
    heater_login(); s=fetch_heater();
    assert(!s.errors[PD_HEATER] && s.heater.reading.temperature==47 && !s.heater.reading.has_target);
    s=fetch_heater();
    assert(!s.errors[PD_HEATER] && !s.heater.reading.has_target && settings_reads==prior+1);
    settings_error=0; pd_network_stop(); assert(!rmdir(path));
    mode_account=0;
    puts("PASS: all six mode transitions, actual Boost target, interrupted changes, offline, timeout and capability checks");
}
static State start_saved(const Config *c,const char *dir) {
    const unsigned char seed[32]={1,2,3};
    State s;
    assert(pd_accounts_open(dir,seed,"reader","profile"));
    assert(pd_network_start(c,dir));
    pd_network_snapshot(&s);
    assert(!s.sources[PD_HEATER].valid && !s.heater.busy && !s.heater.switching);
    assert(!pd_heater_command(PD_HEAT_BOOST,s.heater.sample));
    return s;
}
static void test_saved_heater(void) {
    char dir[]="build/restart-XXXXXX"; assert(mkdtemp(dir));
    Config c; pd_config_defaults(&c);
    c.prefs.enabled=PD_BIT(PD_HEATER);
    int before=commands,logins=signins;
    ariston_error=delay_readback=0;
    plants_reply="[{\"gw\":\"A-12\",\"wheType\":6},{\"gw\":\"B\",\"wheType\":1}]";
    reading_reply="{\"gw\":\"A-12\",\"temp\":52.5,\"on\":1}";
    State s=start_saved(&c,dir);
    assert(!s.heater.connected);
    heater_login(); s=fetch_heater();
    assert(s.heater.connected && s.heater.devices==2 && pd_heater_next());
    s=fetch_heater(); assert(s.heater.index==1 && s.sources[PD_HEATER].valid);
    pd_network_stop();
    int lists=discoveries;
    s=start_saved(&c,dir); assert(s.heater.connected);
    unsigned mask=pd_network_due(PD_AUTO); assert(mask==PD_BIT(PD_HEATER));
    pd_network_dispatch(mask,0);
    pd_network_snapshot(&s); assert(s.heater.connected && s.errors[PD_HEATER]==PD_ERR_WIFI);
    pd_network_stop();
    s=start_saved(&c,dir); assert(s.heater.connected);
    s=fetch_heater();
    assert(s.heater.index==1 && s.sources[PD_HEATER].valid && discoveries==lists+1);
    assert(signins==logins+1 && commands==before);
    pd_heater_logout(); pd_network_stop();
    s=start_saved(&c,dir); assert(!s.heater.connected && !pd_network_due(PD_AUTO));
    heater_login(); s=fetch_heater(); assert(s.heater.connected);
    pd_network_stop();
    s=start_saved(&c,dir); assert(s.heater.connected);
    ariston_error=-401;
    s=fetch_heater();
    assert(s.heater.connected && s.errors[PD_HEATER]==-401);
    pd_network_stop();
    ariston_error=0;
    s=start_saved(&c,dir); assert(s.heater.connected);
    s=fetch_heater(); assert(!s.errors[PD_HEATER] && signins==logins+2);
    /* A v0.7.1 installation has only the original token and selection. */
    struct { char token[4096],gateway[80]; int type; } legacy={"session.test","A-12",6};
    assert(pd_account_save(PD_ACCOUNT_ARISTON,&legacy,sizeof(legacy)));
    pd_network_stop(); s=start_saved(&c,dir);
    assert(s.heater.connected && !s.heater.renewable && !pd_account_notice());
    list_error=-405; s=fetch_heater();
    assert(s.errors[PD_HEATER]==-405 && s.heater.failed_step==PD_AR_LIST && signins==logins+2);
    list_error=0;
    ariston_error=-401; s=fetch_heater();
    assert(s.heater.connected && s.errors[PD_HEATER]==-401);
    ariston_error=0; list_error=-401;
    s=fetch_heater();
    assert(!s.heater.connected && s.errors[PD_HEATER]==PD_ERR_SESSION);
    assert(!pd_network_due(PD_REFRESH) && !pd_network_due(PD_AUTO));
    pd_network_stop();
    list_error=0;
    s=start_saved(&c,dir); assert(!s.heater.connected);
    heater_login(); s=fetch_heater(); assert(s.heater.connected);
    Preferences p=c.prefs; p.enabled=PD_BIT(PD_WEATHER);
    pd_network_configure(&p); pd_network_stop();
    s=start_saved(&c,dir); assert(!s.heater.connected && commands==before);
    pd_network_stop();
    assert(!rmdir(dir));
    puts("PASS: Ariston restart, selected gateway, lost Wi-Fi, logout, expired token and hiding the widget");
}
static void test_renewal(void) {
    char dir[]="build/test-renewal-XXXXXX"; assert(mkdtemp(dir));
    Config c; pd_config_defaults(&c); c.prefs.enabled=PD_BIT(PD_HEATER);
    c.prefs.quiet_enabled=0;
    int writes=commands,logins=signins;
    simulated_clock=600;
    const char *both="[{\"gw\":\"A-12\",\"wheType\":6},{\"gw\":\"B\",\"wheType\":1}]";
    plants_reply=both; reading_reply="{\"gw\":\"A-12\",\"temp\":54,\"on\":1}";
    State s=start_saved(&c,dir);
    heater_login(); s=fetch_heater();
    assert(s.heater.renewable && s.heater.reading.temperature==54);
    assert(pd_heater_next());
    pd_network_stop();
    s=start_saved(&c,dir); assert(s.heater.renewable && s.heater.connected);
    token_expired=1;
    s=fetch_heater();
    assert(!s.errors[PD_HEATER] && s.heater.index==1 && s.heater.reading.temperature==44);
    assert(s.requests==4 && signins==logins+2 && renewed && s.heater.renewable);
    pd_network_stop();
    s=start_saved(&c,dir); s=fetch_heater();
    assert(s.heater.index==1 && !s.errors[PD_HEATER] && s.heater.renewable);
    /* Interrupted service, offline and throttling must never send credentials. */
    int problems[]={-500,-503,28,-429,-403};
    for (size_t i=0;i<sizeof(problems)/sizeof(problems[0]);i++) {
        ariston_error=problems[i]; s=fetch_heater();
        assert(s.errors[PD_HEATER]==ariston_error && s.heater.renewable && signins==logins+2);
    }
    ariston_error=0; s=fetch_heater(); assert(!s.errors[PD_HEATER]);
    /* A fresh sign-in which still receives 405 must stop and request help. */
    renewed=0; /* simulate a newly entered login below */
    pd_heater_logout();
    heater_login(); s=fetch_heater();
    assert(!s.errors[PD_HEATER] && s.heater.renewable);
    ariston_error=-405; s=fetch_heater();
    assert(s.errors[PD_HEATER]==-405 && s.heater.failed_step==PD_AR_READING);
    assert(!s.heater.renewable && s.heater.connected && s.sources[PD_HEATER].failed);
    assert(signins==logins+4 && !pd_heater_command(PD_HEAT_OFF,s.heater.sample));
    pd_network_stop(); simulated_clock+=7200;
    s=start_saved(&c,dir); s=fetch_heater();
    assert(!s.heater.renewable && signins==logins+4 && !pd_network_due(PD_AUTO));
    ariston_error=0; heater_login(); s=fetch_heater();
    assert(s.heater.renewable && !s.errors[PD_HEATER]);
    token_expired=1; reject_login=-400; s=fetch_heater();
    assert(s.heater.connected && !s.heater.renewable && s.errors[PD_HEATER]==PD_ERR_LOGIN);
    assert(signins==logins+6 && s.heater.reading.temperature==54);
    simulated_clock+=7200; s=fetch_heater(); assert(signins==logins+6);
    reject_login=0; token_expired=0; heater_login(); s=fetch_heater();
    assert(s.heater.renewable && !s.errors[PD_HEATER]);
    /* Reassignment must not silently follow another heater after sign-in. */
    token_expired=1; plants_reply="[{\"gw\":\"B\",\"wheType\":1}]";
    s=fetch_heater();
    assert(s.errors[PD_HEATER]==PD_ERR_NO_HEATER && s.heater.reading.temperature==54);
    assert(!s.heater.renewable && !pd_heater_command(PD_HEAT_OFF,s.heater.sample));
    assert(!pd_heater_command(PD_HEAT_BOOST,s.heater.sample) && commands==writes);
    pd_heater_logout(); renewed=0;
    plants_reply=both;
    heater_login(); s=fetch_heater(); assert(s.heater.renewable);
    int before=signins;
    token_expired=1;
    unsigned prior=s.requests;
    s=fetch_heater(); /* rejection on telemetry, replacement login, list and same heater */
    assert(!s.errors[PD_HEATER] && s.heater.renewable && s.requests==prior+4);
    assert(s.heater.reading.temperature==54 && signins==before+1 && commands==writes);
    /* No fast loop, even if another rejection arrives while the screen is open. */
    token_expired=1; s=fetch_heater();
    assert(s.heater.connected && s.errors[PD_HEATER]==-405 && signins==before+1);
    simulated_clock+=3601; token_expired=2;
    s=fetch_heater(); assert(s.errors[PD_HEATER]==-401 && signins==before+1);
    s=fetch_heater(); assert(!s.errors[PD_HEATER] && signins==before+2 && s.heater.renewable);
    simulated_clock+=3601; s=fetch_heater();
    token_expired=1;
    s=heater_action(PD_HEAT_OFF,s); /* preflight fails, no switch, no login */
    assert(s.errors[PD_HEATER]==-405 && commands==writes && signins==before+2);
    s=fetch_heater();
    assert(!s.errors[PD_HEATER] && commands==writes && signins==before+3);
    pd_heater_logout(); pd_network_stop(); renewed=0;
    assert(!rmdir(dir)); simulated_clock=0;
    puts("PASS: encrypted renewal, 405 on list or temperature, restart, rejected password, pinned gateway and no command replay");
}
static void test_ariston_outage(void) {
    char dir[]="build/test-outage-XXXXXX"; assert(mkdtemp(dir));
    Config c; pd_config_defaults(&c); c.prefs.enabled=PD_BIT(PD_HEATER);
    int writes=commands,logins=signins;
    const char *online="[{\"gw\":\"A-12\",\"wheType\":6}]";
    plants_reply=online; reading_reply="{\"gw\":\"A-12\",\"temp\":53,\"on\":true}";
    wall_override=pd_iso_time("2026-12-14T23:30:00+02:00");
    simulated_clock=10000;
    assert(pd_network_start(&c,dir));
    heater_login(); State s=fetch_heater(); assert(s.heater.connected);
    unsigned calls=s.requests, sample=s.heater.sample;
    /* The boiler loses power overnight. No extra wake or login at 07:00. */
    wall_override+=1800; simulated_clock+=1800;
    pd_network_pause(1,0);
    for (int m=0;m<420;m++) {
        assert(!pd_network_due(PD_AUTO) && !pd_network_due(PD_CHECK_HEATER));
        wall_override+=60; simulated_clock+=60;
    }
    pd_network_pause(0,0);
    assert(!pd_network_blocked() && pd_network_due(PD_AUTO)==PD_BIT(PD_HEATER));
    ariston_error=-401;
    pd_network_dispatch(PD_BIT(PD_HEATER),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.heater.connected && s.errors[PD_HEATER]==-401 && s.requests==calls+1);
    assert(s.sources[PD_HEATER].failed && !pd_heater_command(PD_HEAT_OFF,sample));
    pd_network_recovered(); assert(!pd_network_due(PD_AUTO));
    ariston_error=0;
    plants_reply="[{\"gw\":\"A-12\",\"wheType\":6,\"online\":false}]";
    simulated_clock+=3600; wall_override+=3600;
    unsigned mask=pd_network_due(PD_AUTO); assert(mask==PD_BIT(PD_HEATER));
    pd_network_dispatch(mask,1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE && s.heater.connected);
    assert(s.requests==calls+2 && s.heater.sample==sample);
    plants_reply=online;
    s=fetch_heater(); assert(!s.errors[PD_HEATER] && s.heater.sample!=sample);
    int failures[]={-500,-503,28,-403,-405,-401,-401};
    for (size_t i=0;i<sizeof(failures)/sizeof(failures[0]);i++) {
        ariston_error=failures[i]; s=fetch_heater();
        assert(s.errors[PD_HEATER]==ariston_error && s.heater.connected && s.sources[PD_HEATER].failed);
        assert(!pd_heater_command(PD_HEAT_OFF,s.heater.sample) && !pd_network_due(PD_AUTO));
    }
    /* Even repeated device-level 401s with a successful list keep the login.
       A server failure between list rejections breaks the sequence too. */
    ariston_error=0; list_error=-500;
    s=fetch_heater(); assert(s.heater.connected && s.errors[PD_HEATER]==-500);
    list_error=-401; s=fetch_heater(); assert(s.heater.connected && s.errors[PD_HEATER]==-401);
    list_error=0; s=fetch_heater();
    assert(!s.errors[PD_HEATER] && s.heater.connected && !s.sources[PD_HEATER].failed);
    assert(signins==logins+1 && commands==writes);
    pd_network_stop(); assert(!rmdir(dir));
    simulated_clock=0; wall_override=0;
    puts("PASS: outage, quiet hours, first 401, offline status, HTTP failures, scheduled recovery and no command replay");
}
static void test_quiet_address(void) {
    Config c; State s; char dir[]="build/test-address-XXXXXX"; assert(mkdtemp(dir));
    pd_config_defaults(&c); strcpy(c.address,"Тестова, 20");
    c.street_id=817; c.house_id=39644; /* v0.5.3 installation */
    c.prefs.enabled=PD_BIT(PD_OUTAGES)|PD_BIT(PD_ALERT)|PD_BIT(PD_HEATER);
    time_t midnight=pd_iso_time("2026-12-15T00:00:00+02:00");
    wall_override=midnight;
    assert(pd_network_start(&c,dir));
    for (int i=PD_AUTO;i<=PD_CHECK_HEATER;i++) assert(!pd_network_due(i));
    assert(pd_network_delay_ms()==60000 && pd_network_blocked());
    assert(!pd_heater_login("test","test"));
    pd_network_dispatch(PD_ALL,1);
    pd_network_snapshot(&s);
    assert(!s.requests && !pd_network_busy() && !plan_checks);
    wall_override=midnight+7*3600;
    unsigned plan=pd_network_due(PD_AUTO);
    assert(!pd_network_blocked() && plan==PD_BIT(PD_OUTAGES));
    missing_house=1;
    pd_network_dispatch(plan,1); wait_for_batch(); pd_network_snapshot(&s);
    assert(!s.address_verified && house_checks==1 && plan_checks==1 && !copy_checks && s.errors[PD_OUTAGES]==PD_ERR_ADDRESS);
    missing_house=0;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && s.sources[PD_OUTAGES].valid && !s.errors[PD_OUTAGES]);
    assert(!strcmp(s.outage_group,"47.1") && plan_checks==2 && house_checks==2 && !copy_checks);
    assert(!pd_network_due(PD_AUTO));
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch();
    assert(house_checks==3 && plan_checks==3 && !copy_checks);
    pd_network_pause(1,plan|PD_BIT(PD_ALERT));
    assert(!pd_network_due(PD_REFRESH));
    pd_network_pause(0,0);
    assert(pd_network_due(PD_AUTO)==plan);
    pd_network_stop();
    DIR *d=opendir(dir); assert(d); struct dirent *item;
    while ((item=readdir(d))) if (!strncmp(item->d_name,"cache-",6) || !strcmp(item->d_name,"dtek-address.txt"))
        assert(!unlinkat(dirfd(d),item->d_name,0));
    closedir(d); assert(!rmdir(dir)); wall_override=0;
    puts("PASS: quiet startup, blocked manual requests, one morning batch, legacy YASNO IDs ignored, exact DTEK building");
}
static void test_dtek_reassignment(void) {
    Config c; State s; SlotKind next;
    char dir[]="build/test-remap-XXXXXX"; assert(mkdtemp(dir));
    pd_config_defaults(&c); strcpy(c.address,"Тестова, 20");
    c.street_id=123; c.house_id=456; strcpy(c.group,"47.1");
    c.prefs.enabled=PD_BIT(PD_OUTAGES); c.prefs.outage_minutes=30;
    wall_override=pd_iso_time("2026-12-15T19:00:00+02:00");
    simulated_clock=300; remap=1;
    assert(pd_network_start(&c,dir));
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"47.1"));
    assert(pd_boundary(&s.outages.days[0],19*60,&next)==21*60 && next==SLOT_OFF);
    time_t published=s.outages.published;
    remap=2;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"1.1") && s.outages.published==published);
    assert(s.plan_changed_at && pd_boundary(&s.outages.days[0],19*60,&next)==23*60 && next==SLOT_OFF);
    assert(pd_slot_at(&s.outages.days[0],21*60)==SLOT_ON_PLAN);
    assert(pd_slot_at(&s.outages.days[0],1379)==SLOT_ON_PLAN && pd_slot_at(&s.outages.days[0],1380)==SLOT_OFF);
    assert(pd_boundary(&s.outages.days[0],1380,&next)==-1);
    assert(!pd_network_due(PD_AUTO) && s.requests==4 && !copy_checks && !s.alert_checks);
    /* A scheduled update must resolve IDs again, even inside six hours. */
    remap=1; simulated_clock+=1800; wall_override+=1800;
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"47.1") && s.requests==6 && !copy_checks);
    /* Directory changed but the board lacks that group. Never relabel old slots. */
    remap=3;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(!s.address_verified && s.sources[PD_OUTAGES].failed && s.errors[PD_OUTAGES]==PD_ERR_DTEK);
    assert(!strcmp(s.outage_group,"47.1") && pd_slot_at(&s.outages.days[0],1260)==SLOT_OFF);
    /* The old group must not be used on a later browser check after restart. */
    pd_network_stop();
    time_t previous=wall_override;
    wall_override=pd_iso_time("2026-12-16T11:56:00+02:00"); remap=4;
    assert(pd_network_start(&c,dir));
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && s.outages.mirror && !strcmp(s.outage_group,"1.1") && copy_checks==1);
    pd_network_stop(); wall_override=previous; copy_checks=0;
    assert(pd_network_start(&c,dir));
    remap=2;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"1.1") && !s.sources[PD_OUTAGES].failed);
    pd_network_stop();
    assert(pd_network_start(&c,dir)); pd_network_snapshot(&s);
    assert(!s.address_verified && !s.requests);
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"1.1") && s.requests==2 && !copy_checks);
    pd_network_stop(); simulated_clock=0; wall_override=0; remap=0;
    DIR *d=opendir(dir); assert(d); struct dirent *it;
    while ((it=readdir(d))) if (!strncmp(it->d_name,"cache-",6) || !strcmp(it->d_name,"dtek-address.txt"))
        assert(!unlinkat(dirfd(d),it->d_name,0));
    closedir(d); assert(!rmdir(dir));
    puts("PASS: DTEK daily rows, exact house lookup, group reassignment, manual and scheduled updates, incomplete board and stale cache");
}
static void test_dtek(void) {
    char *body=fixture("dtek");
    time_t now=pd_iso_time("2026-12-15T19:55:00+02:00");
    Outages o;
    assert(pd_parse_dtek(body,"1.1",now,1,&o));
    OutageDay *day=&o.days[0];
    assert(!strcmp(day->date,"2026-12-15") && !strcmp(o.days[1].date,"2026-12-16"));
    assert(!strcmp(o.days[1].status,"WaitingForSchedule") && !o.days[1].count);
    assert(pd_slot_at(day,1109)==SLOT_OFF && pd_slot_at(day,1439)==SLOT_OFF);
    assert(pd_parse_dtek(body,"47.1",now,1,&o));
    assert(pd_slot_at(day,29)==SLOT_ON_PLAN && pd_slot_at(day,30)==SLOT_OFF);
    assert(pd_slot_at(day,60)==SLOT_POSSIBLE && pd_slot_at(day,120)==SLOT_POSSIBLE);
    assert(pd_slot_at(day,150)==SLOT_ON_PLAN && pd_slot_at(day,180)==SLOT_ON_PLAN);
    assert(pd_slot_at(day,210)==SLOT_POSSIBLE && pd_slot_at(day,1110)==SLOT_ON_PLAN);
    assert(!pd_parse_dtek(body,"1.1",now+7200,1,&o));
    assert(!pd_parse_dtek(body,"1.1",now-3601,1,&o));
    assert(!pd_parse_dtek(body,"6.1",now,1,&o));
    assert(!pd_parse_dtek("DisconSchedule.fact={oops","1.1",now,0,&o));
    char *p=strstr(body,"true"); memcpy(p,"null",4);
    assert(!pd_parse_dtek(body,"1.1",now,1,&o)); memcpy(p,"true",4);
    p=strstr(body,"\"first\""); p[1]='x';
    assert(!pd_parse_dtek(body,"1.1",now,1,&o)); p[1]='f';
    p=strstr(body,"1797285600"); p[0]='2';
    assert(!pd_parse_dtek(body,"1.1",now,1,&o)); p[0]='1';
    free(body);
    /* Midnight on the day after the spring transition is only 23 hours later. */
    char html[2048],hours[400]={0};
    time_t spring=pd_iso_time("2026-03-29T12:00:00+03:00");
    long today=(long)pd_iso_time("2026-03-29T00:00:00+02:00");
    long tomorrow=(long)pd_iso_time("2026-03-30T00:00:00+03:00");
    for (int h=1;h<=24;h++) snprintf(hours+strlen(hours),sizeof(hours)-strlen(hours),
        "%s\"%d\":\"yes\"",h==1?"":",",h);
    snprintf(html,sizeof(html),"<div class=\"m-attention__text\">У Києві діють екстрені відключення</div>"
        "<script>DisconSchedule.fact = {\"today\":%ld,\"update\":\"29.03.2026 10:00\","
        "\"data\":{\"%ld\":{\"GPV1.1\":{%s}},\"%ld\":{\"GPV1.1\":{%s}}}};</script>",
        today,today,hours,tomorrow,hours);
    assert(pd_parse_dtek(html,"1.1",spring,0,&o));
    assert(!o.days[0].count && !strcmp(o.days[0].status,"EmergencyShutdowns"));
    assert(!strcmp(o.days[1].date,"2026-03-30") && !strcmp(o.days[1].status,"NoOutages"));
    assert(pd_parse_dtek(strstr(html,"<script>"),"1.1",spring,0,&o));
    assert(o.days[0].count==1 && o.days[0].slots[0].end==1440);
    puts("PASS: DTEK half hours, freshness, missing groups, invalid rows, emergency notice and DST");
}
static void test_quiet_read(void) {
    Config c; State s; char dir[]="build/test-once-XXXXXX"; assert(mkdtemp(dir));
    pd_config_defaults(&c); strcpy(c.address,"Тестова, 20"); c.prefs.enabled=PD_BIT(PD_OUTAGES);
    wall_override=pd_iso_time("2026-12-15T00:10:00+02:00");
    assert(pd_network_start(&c,dir));
    pd_network_pause(1,0);
    assert(pd_network_blocked() && pd_network_once(1));
    assert(!pd_network_due(PD_AUTO) && !pd_network_due(PD_REFRESH));
    assert(!pd_heater_login("test","test") && !pd_heater_command(1,0));
    pd_network_dispatch(PD_ALL,1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && s.requests==2 && !copy_checks);
    assert(!pd_network_once(1));
    pd_network_dispatch(PD_ALL,1);
    assert(!pd_network_busy());
    pd_network_once(0);
    pd_network_dispatch(PD_ALL,1);
    assert(pd_network_blocked() && !pd_network_busy() && !pd_network_due(PD_AUTO));
    assert(pd_network_once(1)); pd_network_pause(1,0);
    assert(pd_network_blocked());
    pd_network_stop(); wall_override=0;
    char binding[256]; snprintf(binding,sizeof(binding),"%s/dtek-address.txt",dir);
    assert(!unlink(binding)); assert(!rmdir(dir));
    puts("PASS: one quiet-hours read, no scheduled work or device commands");
}
static void check_dec16(const Outages *o) {
    const OutageDay *day=o->days;
    const char *expected="111100000000000011111111111100000001111111111100";
    assert(!strcmp(day->date,"2026-12-16") && day->count==6 && pd_total(day,SLOT_OFF)==810);
    for (int i=0;i<48;i++) {
        SlotKind kind=expected[i]=='1'?SLOT_OFF:SLOT_ON_PLAN;
        assert(pd_slot_at(day,i*30)==kind && pd_slot_at(day,i*30+29)==kind);
    }
    assert(o->published==pd_iso_time("2026-12-15T21:37:00+02:00"));
    SlotKind next;
    assert(pd_boundary(day,8*60+15,&next)==840 && next==SLOT_ON_PLAN);
    assert(pd_boundary(day,840,&next)==1050 && next==SLOT_OFF);
}
static void test_verified_kyiv(void) {
    Config c; State s;
    char dir[]="build/test-kyiv-XXXXXX"; assert(mkdtemp(dir));
    pd_config_defaults(&c); c.prefs.enabled=PD_BIT(PD_OUTAGES);
    assert(pd_network_start(&c,dir));
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(!s.requests && !s.address_verified && s.errors[PD_OUTAGES]==PD_ERR_ADDRESS);
    pd_network_stop();
    strcpy(c.address,"Тестова, 20");
    strcpy(c.group,"1.1"); /* prior installation, conflicting YASNO mapping */
    wall_override=pd_iso_time("2026-12-16T11:56:00+02:00");
    simulated_clock=240;
    char binding[256];
    snprintf(binding,sizeof(binding),"%s/dtek-address.txt",dir);
    FILE *fp=fopen(binding,"w"); assert(fp);
    fprintf(fp,"%s\n47.1\n",c.address); assert(!fclose(fp));
    remap=4;
    assert(pd_network_start(&c,dir));
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"47.1") && s.outages.mirror);
    assert(s.requests==2 && copy_checks==1 && !s.outages.started);
    check_dec16(&s.outages);
    remap=5;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !strcmp(s.outage_group,"47.1") && !s.outages.mirror);
    assert(s.requests==4 && copy_checks==1);
    assert(s.outages.started==pd_iso_time("2026-12-16T08:15:00+02:00"));
    assert(s.outages.estimate==pd_iso_time("2026-12-16T14:00:00+02:00"));
    check_dec16(&s.outages);
    time_t received=s.sources[PD_OUTAGES].fetched;
    remap=6; /* fresh check, older publication */
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && s.sources[PD_OUTAGES].failed && s.errors[PD_OUTAGES]==PD_ERR_DTEK_STALE);
    check_dec16(&s.outages);
    remap=4; wall_override+=31*60;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && s.errors[PD_OUTAGES]==PD_ERR_DTEK_STALE);
    assert(s.sources[PD_OUTAGES].failed && s.sources[PD_OUTAGES].fetched==received && !s.outages.mirror);
    check_dec16(&s.outages);
    pd_network_dispatch(pd_network_due(PD_REFRESH),0); pd_network_snapshot(&s);
    assert(s.address_verified && s.sources[PD_OUTAGES].failed && s.errors[PD_OUTAGES]==PD_ERR_WIFI);
    check_dec16(&s.outages);
    remap=5;
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(s.address_verified && !s.sources[PD_OUTAGES].failed && !s.errors[PD_OUTAGES]);
    assert(s.sources[PD_OUTAGES].fetched==wall_override);
    remap=7; /* unknown group is not the same as a delayed update */
    pd_network_dispatch(pd_network_due(PD_REFRESH),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(!s.address_verified && s.errors[PD_OUTAGES]==PD_ERR_DTEK_COPY);
    pd_network_stop();
    /* An expired copy alone cannot establish an initial plan. */
    remap=4;
    assert(pd_network_start(&c,dir));
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(!s.address_verified && !s.sources[PD_OUTAGES].valid && s.errors[PD_OUTAGES]==PD_ERR_DTEK_STALE);
    pd_network_stop();
    strcpy(c.address,"Тестова, 20В");
    assert(pd_network_start(&c,dir));
    pd_network_dispatch(pd_network_due(PD_AUTO),1); wait_for_batch(); pd_network_snapshot(&s);
    assert(!s.address_verified && s.errors[PD_OUTAGES]==PD_ERR_DTEK_ACCESS && s.requests==1);
    pd_network_stop(); assert(!unlink(binding)); assert(!rmdir(dir));
    char group[16]; Outages out;
    const char *ambiguous="{\"result\":true,\"data\":{\"20\":{\"sub_type_reason\":[\"GPV47.1\",\"GPV1.1\"]}}}";
    assert(pd_dtek_address("",ambiguous,"20",wall_override,group,&out)==PD_ERR_ADDRESS);
    assert(pd_dtek_address("","{\"result\":false}","20",wall_override,group,&out)==PD_ERR_DTEK);
    assert(pd_dtek_address("","<html>hcaptcha</html>","20",wall_override,group,&out)==PD_ERR_DTEK_ACCESS);
    simulated_clock=0; wall_override=0; remap=0; copy_checks=0;
    puts("PASS: DTEK building 20, all 48 half-hours, actual 08:15 vs plan 08:00, verified fallback and expiry");
}
int main(void) {
    setenv("TZ","Europe/Kyiv",1); tzset();
    test_quiet_address();
    test_dtek_reassignment();
    test_dtek(); test_quiet_read(); test_verified_kyiv();
    test_heater();
    test_power();
    test_modes();
    test_saved_heater();
    test_renewal();
    test_ariston_outage();
    char path[]="build/check-cache-XXXXXX"; assert(mkdtemp(path));
    Config c; State s; pd_config_defaults(&c); strcpy(c.address,"Тестова, 20");
    assert(pd_network_start(&c,path));
    unsigned mask=pd_network_due(0);
    unsigned automatic=PD_ALL & ~PD_BIT(PD_ALERT) & ~PD_BIT(PD_HEATER);
    assert(mask==automatic);
    pd_network_dispatch(mask,0);
    pd_network_snapshot(&s);
    for (int i=0;i<PD_PROVIDERS;i++) if (i!=PD_ALERT && i!=PD_HEATER) assert(s.errors[i]==PD_ERR_WIFI);
    assert(!pd_network_due(0) && pd_network_delay_ms()>55000);
    pd_network_recovered();
    assert(pd_network_due(0)==automatic);
    pd_network_dispatch(mask,1);
    wait_for_batch();
    pd_network_snapshot(&s);
    for (int i=0;i<PD_PROVIDERS;i++) assert(!s.errors[i] && !s.sources[i].failed);
    assert(archive_requests==2 && s.history.value[0][0]>0 && s.history.value[1][0]>0);
    /* Even after the daily check was booked, recover every source after a
       shared DNS outage. Certificate failures must not create a retry loop. */
    injected_error=6;
    pd_network_dispatch(mask,1);
    wait_for_batch();
    pd_network_snapshot(&s);
    for (int i=0;i<PD_PROVIDERS;i++) if (i!=PD_ALERT && i!=PD_HEATER) assert(s.errors[i]==6 && s.sources[i].failed);
    assert(!pd_network_due(0));
    assert(pd_network_delay_ms()>0 && pd_network_delay_ms()<=5001);
    pd_network_recovered();
    assert(pd_network_due(0)==automatic);
    injected_error=60;
    pd_network_dispatch(mask,1);
    wait_for_batch(); pd_network_recovered();
    assert(!pd_network_due(0));
    pd_network_snapshot(&s);
    for (int i=0;i<PD_PROVIDERS;i++) if (i!=PD_ALERT && i!=PD_HEATER) assert(s.errors[i]==60 && s.sources[i].failed);
    injected_error=0;
    pd_network_dispatch(mask,1);
    wait_for_batch();
    pd_network_snapshot(&s);
    assert(!alert_requests && !map_requests && !s.sources[PD_ALERT].valid);
    assert(pd_network_due(PD_CHECK_ALERT)==PD_BIT(PD_ALERT));
    pd_network_dispatch(PD_BIT(PD_ALERT),1); wait_for_batch();
    pd_network_snapshot(&s);
    assert(alert_requests==1 && map_requests==1 && s.map_id && !s.map_error);
    assert(s.alert_checks==1 && s.requests>2 && s.transfer_seconds>=0);
    unsigned before=s.requests;
    unsigned char pixels[160*100];
    assert(pd_network_map(s.map_id,pixels,160,100,0));
    unsigned old=s.map_id;
    bad_map=1;
    pd_network_dispatch(pd_network_due(PD_CHECK_ALERT),1);
    wait_for_batch(); pd_network_snapshot(&s);
    assert(s.requests==before+2 && s.alert_checks==2);
    assert(s.map_error==-503 && !s.map_id && !pd_network_map(old,pixels,160,100,0));
    bad_map=0;
    for (int i=0; i<PD_PROVIDERS; i++) if (i!=PD_HEATER) assert(s.sources[i].valid && !s.sources[i].failed);
    assert(s.address_verified && s.alert=='A' && s.weather.hourly && s.air.aqi==32);
    assert(!pd_network_due(0) && pd_network_delay_ms()>0);
    mask=pd_network_due(1);
    assert(mask & PD_BIT(PD_NBU));
    assert(mask & PD_BIT(PD_BANK));
    assert(!(mask & PD_BIT(PD_ALERT)));
    pd_network_dispatch(mask,0);
    pd_network_snapshot(&s);
    assert(s.sources[PD_BANK].failed && s.rates.buy[0]==39.9);
    pd_network_pause(1,0); assert(!pd_network_due(1));
    pd_network_pause(0,0); assert(pd_network_due(0)==automatic);
    pd_network_dispatch(automatic,1); wait_for_batch();
    pd_network_snapshot(&s);
    for (int i=0;i<PD_PROVIDERS;i++) if (i!=PD_ALERT && i!=PD_HEATER) assert(!s.errors[i] && !s.sources[i].failed);
    assert(s.sources[PD_ALERT].failed && alert_requests==2 && map_requests==2);
    pd_network_stop();
    assert(pd_network_start(&c,path));
    pd_network_snapshot(&s);
    assert(!s.sources[PD_ALERT].valid && !s.address_verified);
    assert(s.history.value[0][0]>0 && s.history.value[1][0]>0 && archive_requests==2);
    assert(s.sources[PD_BANK].valid && s.rates.buy[0]==39.9 && s.air.aqi==32);
    assert(pd_network_due(0)==PD_BIT(PD_OUTAGES));
    Preferences p=c.prefs;
    p.enabled=0;
    pd_network_configure(&p);
    assert(!pd_network_due(1) && !pd_network_due(0) && pd_network_delay_ms()==60000);
    pd_network_dispatch(PD_ALL,1);
    assert(!pd_network_busy());
    p.enabled=PD_BIT(PD_AIR)|PD_BIT(PD_ALERT); p.alert_seconds=60;
    pd_network_configure(&p);
    assert(pd_network_due(0)==PD_BIT(PD_AIR));
    assert(pd_network_delay_ms()>59000);
    assert(pd_network_due(1)==PD_BIT(PD_AIR));
    assert(pd_network_due(PD_CHECK_ALERT)==PD_BIT(PD_ALERT));
    pd_network_dispatch(PD_BIT(PD_ALERT),0);
    pd_network_recovered();
    assert(!pd_network_due(PD_AUTO) && pd_network_delay_ms()>59000);
    injected_error=6;
    pd_network_dispatch(pd_network_due(PD_CHECK_ALERT),1); wait_for_batch();
    injected_error=0; pd_network_recovered();
    assert(!pd_network_due(PD_AUTO) && pd_network_delay_ms()>59000);
    p.saver=1; pd_network_configure(&p);
    assert(pd_network_due(PD_REFRESH)==PD_BIT(PD_AIR));
    pd_network_dispatch(pd_network_due(PD_CHECK_ALERT),1); wait_for_batch();
    pd_network_snapshot(&s);
    assert(s.alert=='A' && s.map_id && !s.map_error && alert_requests==3 && map_requests==3);
    p.saver=0; pd_network_configure(&p);
    assert(!pd_network_due(PD_AUTO));
    p.enabled=PD_BIT(PD_AIR); pd_network_configure(&p);
    assert(!pd_network_due(PD_CHECK_ALERT));
    pd_network_snapshot(&s);
    assert(!s.sources[PD_ALERT].valid && !s.map_id && !s.alert_cached_at);
    p.enabled|=PD_BIT(PD_ALERT); pd_network_configure(&p);
    assert(!pd_network_due(PD_AUTO));
    pd_network_stop();

    Preferences restored=pd_defaults(60);
    assert(restored.heater_minutes==60);
    assert(!pd_load_prefs(path,&restored));
    p.orientation=0; p.air_minutes=120; p.outage_minutes=15; p.manual_rates=1;
    assert(pd_save_prefs(path,&p) && pd_load_prefs(path,&restored));
    assert(restored.enabled==p.enabled && !restored.orientation && restored.air_minutes==120);
    for (int m=0;m<=70;m+=5) {
        p.heater_minutes=m;
        int valid=m>=10 && m<=60 && !(m%10);
        assert(pd_save_prefs(path,&p)==valid);
        if (valid) assert(pd_load_prefs(path,&restored) && restored.heater_minutes==m);
    }
    p.heater_minutes=60;
    assert(restored.alert_seconds==60 && restored.manual_rates && restored.outage_minutes==15);
    p.alert_seconds=3; assert(!pd_save_prefs(path,&p));
    p.alert_seconds=30; p.enabled=PD_BIT(PD_BANK); assert(!pd_save_prefs(path,&p));
    assert(pd_load_prefs(path,&restored) && restored.alert_seconds==60);
    char prefs_file[256];
    snprintf(prefs_file,sizeof(prefs_file),"%s/preferences.json",path);
    FILE *file=fopen(prefs_file,"wb"); assert(file);
    fputs("{\"version\":1,\"enabled\":0",file); fclose(file);
    restored=pd_defaults(60); assert(!pd_load_prefs(path,&restored));
    assert(restored.enabled==PD_ALL && restored.orientation==1);
    file=fopen(prefs_file,"wb"); assert(file);
    fputs("{\"version\":1,\"enabled\":63,\"orientation\":0,\"weather_minutes\":120,"
          "\"air_minutes\":60,\"outage_minutes\":15,\"alert_seconds\":30,\"manual_rates\":1}",file);
    fclose(file);
    assert(pd_load_prefs(path,&restored) && restored.alert_seconds==60 && !restored.saver);
    assert(restored.enabled==PD_ALL && restored.orientation==0 && restored.weather_minutes==120);
    assert(restored.manual_rates && restored.outage_minutes==15);
    restored.alert_seconds=30; restored.saver=1;
    assert(pd_save_prefs(path,&restored));
    restored=pd_defaults(60);
    assert(pd_load_prefs(path,&restored) && restored.alert_seconds==30 && restored.saver);
    assert(!restored.night && !restored.light_auto && restored.brightness==3);
    file=fopen(prefs_file,"wb"); assert(file);
    fputs("{\"version\":2,\"enabled\":63,\"orientation\":0,\"weather_minutes\":120,"
          "\"air_minutes\":60,\"outage_minutes\":30,\"alert_seconds\":30,\"manual_rates\":0,\"saver\":true}",file);
    fclose(file);
    assert(pd_load_prefs(path,&restored) && restored.saver && restored.alert_seconds==30);
    assert(!restored.light_auto && !restored.night && restored.light_start==1080);
    restored.light_auto=restored.night=1; restored.light_end=30; restored.brightness=57;
    assert(pd_save_prefs(path,&restored)); restored=pd_defaults(60);
    assert(pd_load_prefs(path,&restored) && restored.light_auto && restored.night);
    assert(restored.light_end==30 && restored.brightness==57 && restored.saver);
    for (int low=1;low<3;low++) {
        file=fopen(prefs_file,"wb"); assert(file);
        fprintf(file,"{\"version\":3,\"enabled\":63,\"orientation\":0,\"weather_minutes\":120,"
                     "\"air_minutes\":60,\"outage_minutes\":30,\"alert_seconds\":30,\"manual_rates\":0,"
                     "\"saver\":true,\"night\":true,\"light_auto\":true,\"light_start\":990,"
                     "\"light_end\":25,\"brightness\":%d}",low);
        fclose(file);
        restored=pd_defaults(60);
        assert(pd_load_prefs(path,&restored) && restored.brightness==3);
        assert(restored.light_auto && restored.night && restored.light_start==990 && restored.light_end==25);
        assert(restored.saver && !restored.orientation && restored.alert_seconds==30);
        restored.brightness=low; assert(!pd_save_prefs(path,&restored));
    }
    restored.brightness=0; assert(!pd_save_prefs(path,&restored));
    restored.brightness=101; assert(!pd_save_prefs(path,&restored));
    restored.brightness=12; restored.light_end=restored.light_start;
    assert(!pd_save_prefs(path,&restored));
    assert(restored.quiet_enabled && !restored.quiet_start && restored.quiet_end==420);
    file=fopen(prefs_file,"wb"); assert(file);
    fputs("{\"version\":4,\"enabled\":127,\"orientation\":0,\"weather_minutes\":60,"
          "\"air_minutes\":60,\"outage_minutes\":60,\"alert_seconds\":60,\"manual_rates\":0,"
          "\"saver\":false,\"night\":true,\"light_auto\":true,\"light_start\":1080,"
          "\"light_end\":0,\"brightness\":3,\"heater_minutes\":60}",file);
    fclose(file);
    assert(pd_load_prefs(path,&restored) && restored.quiet_enabled && !restored.quiet_start &&
           restored.quiet_end==420 && !restored.orientation && restored.light_auto && restored.night &&
           restored.outage_minutes==60 && restored.heater_minutes==60);
    restored.quiet_start=22*60+45; restored.quiet_end=5*60+5; restored.quiet_enabled=0;
    assert(pd_save_prefs(path,&restored));
    Preferences roundtrip; assert(pd_load_prefs(path,&roundtrip));
    assert(!roundtrip.quiet_enabled && roundtrip.quiet_start==1365 && roundtrip.quiet_end==305);
    restored.quiet_end=restored.quiet_start; assert(!pd_save_prefs(path,&restored));
    assert(!unlink(prefs_file));
    char archive[256]; snprintf(archive,sizeof(archive),"%s/nbu-history-v1.txt",path);
    file=fopen(archive,"w"); assert(file); fputs("12.12.2026 1.1\n",file); fclose(file);
    RateHistory h; assert(!pd_history_load(&h,path,time(NULL)) && !h.value[0][29]);
    assert(!unlink(archive));
    DIR *dir=opendir(path); assert(dir); struct dirent *item; int files=0;
    assert(!unlinkat(dirfd(dir),"dtek-address.txt",0));
    while ((item=readdir(dir))) if (!strncmp(item->d_name,"cache-",6)) {
        assert(!strstr(item->d_name,"-3.json") && !strstr(item->d_name,"-4.json"));
        assert(!unlinkat(dirfd(dir),item->d_name,0)); files++;
    }
    assert(files==4); closedir(dir); assert(!rmdir(path));
    puts("PASS: manual alert and map, no retries, threaded batches, DNS and offline recovery, TLS failures, cache restart, manual refresh, hidden providers and preference recovery");
    return 0;
}
