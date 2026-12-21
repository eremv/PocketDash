#include "dashboard.h"
#include "json.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
#define CHECK(condition) do { checks++; if (!(condition)) { fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); exit(1); } } while (0)
static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb"); long size; char *text;
    assert(f); fseek(f, 0, SEEK_END); size = ftell(f); rewind(f);
    text = calloc((size_t)size + 1, 1); assert(text); assert(fread(text, 1, (size_t)size, f) == (size_t)size); fclose(f); return text;
}
static void map_cases(void) {
    const char *file="tests/fixtures/rednight.png";
    FILE *f=fopen(file,"rb"); assert(f);
    fseek(f,0,SEEK_END); long n=ftell(f); fclose(f);
    unsigned char *png=(unsigned char*)read_file(file);
    CHECK(!pd_decode_map(NULL,0) && !pd_decode_map(png,n-1));
    CHECK(!pd_decode_map(png,1024*1024+1));
    png[100]^=1; CHECK(!pd_decode_map(png,n)); png[100]^=1;
    AlertMap *m=pd_decode_map(png,n); CHECK(m!=NULL); free(png);
    int lines=0, active=0;
    for (int y=0;y<PD_MAP_H;y++) for (int x=0;x<PD_MAP_W;x++) {
        lines+=m->pixel[y][x]==2; active+=m->pixel[y][x]==1;
    }
    CHECK(lines>1000 && active>10000);
    unsigned char a[240*160],b[240*160];
    CHECK(pd_render_map(m,a,240,160,0) && pd_render_map(m,b,240,160,1));
    CHECK(!pd_render_map(m,a,0,15,0) && !pd_render_map(m,a,1001,1,0));
    int ink=0;
    for (unsigned i=0;i<sizeof(a);i++) {
        assert(a[i]+b[i]==255);
        ink+=!a[i];
    }
    CHECK(ink>1000 && ink<240*160/2);
    free(m);
}
static void json_cases(void) {
    const char *bad[] = {"", "{", "[1,]", "{\"a\" 1}", "{\"a\":}", "01", "1e", "1.", "true false", "\"bad\nstring\"", "{null:1}", "[NaN]"};
    Json j; char out[80]; size_t i; double number;
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) CHECK(!j_parse(&j, bad[i], strlen(bad[i])));
    CHECK(j_parse(&j, "{\"nested\":[{\"x\":2}],\"city\":\"\\u041a\\u0438\\u0457\\u0432\",\"price\":\"40.12\"}", strlen("{\"nested\":[{\"x\":2}],\"city\":\"\\u041a\\u0438\\u0457\\u0432\",\"price\":\"40.12\"}")));
    CHECK(j_string(&j, j_get(&j, 0, "city"), out, sizeof(out)) && !strcmp(out, "Київ"));
    CHECK(j_number(&j, j_get(&j, 0, "price"), &number) && fabs(number - 40.12) < 0.001);
    CHECK(j_number(&j, j_get(&j, j_at(&j, j_get(&j, 0, "nested"), 0), "x"), &number) && number == 2);
    CHECK(j_get(&j, 0, "missing") == -1); CHECK(!j_number(&j, -1, &number)); j_free(&j);
}
static void alert_cases(void) {
    State s = {0};
    const char *city = "м. Київ";
    char *sample = read_file("tests/fixtures/ubilling.json");
    char status = '?';
    time_t stamp = 0, fetched = pd_iso_time("2026-12-12T10:00:00+02:00");
    setenv("TZ", "Europe/Kyiv", 1);
    tzset();
    CHECK(pd_parse_alert(sample, city, &status, &stamp, NULL) && status == 'A' && stamp == fetched);
    CHECK(pd_parse_alert(sample, "Київська область", &status, &stamp, NULL) && status == 'N');
    CHECK(!pd_parse_alert(sample, "Київ", &status, &stamp, NULL));
    free(sample);
    CHECK(!pd_parse_alert("{\"cachedat\":\"2026-12-12 10:00:00\",\"states\":{\"м. Київ\":{\"alertnow\":\"false\"}}}", city, &status, &stamp, NULL));
    CHECK(!pd_parse_alert("{\"states\":{\"м. Київ\":{\"alertnow\":true}}}", city, &status, &stamp, NULL));
    CHECK(!pd_parse_alert("{\"cachedat\":\"2026-02-31 10:00:00\",\"states\":{\"м. Київ\":{\"alertnow\":true}}}", city, &status, &stamp, NULL));
    CHECK(!pd_parse_alert("{\"cachedat\":\"2026-12-12 10:00:00\",\"states\":{\"м. Київ\":{}}}", city, &status, &stamp, NULL));
    s.alert = 'N'; s.alert_cached_at = fetched; s.sources[PD_ALERT] = (Freshness){fetched, 100, 0, 1};
    CHECK(pd_effective_alert(&s, 175, fetched + 75) == 'N');
    CHECK(pd_effective_alert(&s, 176, fetched + 75) == '?');
    CHECK(pd_effective_alert(&s, 101, fetched - 1) == '?');
    // Re-fetching the same upstream snapshot must not renew its lifetime.
    CHECK(pd_effective_alert(&s, 101, fetched + 76) == '?');
    s.sources[PD_ALERT].failed = 1; CHECK(pd_effective_alert(&s, 101, fetched) == '?');
    s.sources[PD_ALERT].failed = 0; CHECK(pd_effective_alert(&s, 99, fetched) == '?');
    s.alert = 'A'; s.sources[PD_ALERT].checked_mono = 0; CHECK(pd_effective_alert(&s, 1, fetched) == '?');
}
static void schedule_cases(void) {
    char *text = read_file("tests/fixtures/dtek-day.json"), *changed, group[16]; Outages o; SlotKind kind;
    CHECK(pd_yasno_id("[{\"id\":9,\"value\":\"20В\"},{\"id\":44,\"value\":\"20\"}]","20")==44);
    CHECK(!pd_yasno_id("[{\"id\":9,\"value\":\"20В\"}]","20"));
    CHECK(!pd_yasno_id("[{\"id\":7,\"value\":\"20\"},{\"id\":8,\"value\":\"20\"}]","20"));
    CHECK(!pd_yasno_id("[{\"id\":0,\"value\":\"20\"}]","20"));
    CHECK(!pd_yasno_id("{\"message\":\"unavailable\"}","20"));
    CHECK(pd_parse_group("{\"group\":47,\"subgroup\":1}", group, sizeof(group)) && !strcmp(group, "47.1"));
    CHECK(!pd_parse_group("{\"group\":0,\"subgroup\":1}", group, sizeof(group)));
    time_t stamp=pd_iso_time("2026-12-12T10:00:00+02:00");
    CHECK(pd_parse_dtek(text,"47.1",stamp,1,&o)); CHECK(o.days[0].count == 5);
    CHECK(pd_slot_at(&o.days[0], 209) == SLOT_OFF); CHECK(pd_slot_at(&o.days[0], 210) == SLOT_ON_PLAN);
    CHECK(pd_slot_at(&o.days[0], 570) == SLOT_OFF); CHECK(pd_slot_at(&o.days[0], 930) == SLOT_ON_PLAN);
    CHECK(pd_slot_at(&o.days[0], 1439) == SLOT_OFF); CHECK(pd_slot_at(&o.days[0], 1440) == SLOT_UNKNOWN);
    CHECK(o.days[1].count == 0 && !strcmp(o.days[1].status, "WaitingForSchedule"));
    kind = pd_slot_at(&o.days[1], 720); CHECK(kind == SLOT_UNKNOWN);
    CHECK(!pd_parse_dtek(text,"49.1",stamp,1,&o));
    changed=strdup(text); assert(changed); memcpy(strstr(changed,"first"),"other",5);
    CHECK(!pd_parse_dtek(changed,"47.1",stamp,1,&o)); free(changed);
    changed=strdup(text); assert(changed); memcpy(strstr(changed,"\"24\":"),"\"25\":",5);
    CHECK(!pd_parse_dtek(changed,"47.1",stamp,1,&o)); free(changed); free(text);
    text=read_file("tests/fixtures/yasno.json");
    CHECK(!pd_parse_dtek(text,"47.1",stamp,1,&o)); free(text);
    text=read_file("tests/fixtures/yasno-remap.json");
    CHECK(!pd_parse_dtek(text,"1.1",stamp,0,&o)); free(text);
    CHECK(pd_iso_time("2026-12-12T00:00:00+02:00") == pd_iso_time("2026-12-11T22:00:00Z"));
    CHECK(pd_iso_time("2026-12-12T00:00:00.123+02:00") == pd_iso_time("2026-12-12T00:00:00+02:00"));
    CHECK(!pd_iso_time("2026-02-31T00:00:00Z")); CHECK(!pd_iso_time("2026-12-12T00:00:00"));
}
static void provider_cases(void) {
    char *text; Weather w, old_weather; Rates r, saved; Config c;
    memset(&w, 0, sizeof(w)); memset(&r, 0, sizeof(r));
    text = read_file("tests/fixtures/weather.json"); CHECK(pd_parse_weather(text, &w) && w.count == 5 && w.temp == 2.5); free(text);
    old_weather = w; CHECK(!pd_parse_weather("{\"current\":{\"temperature_2m\":null}}", &w)); CHECK(!memcmp(&w, &old_weather, sizeof(w)));
    text = read_file("tests/fixtures/nbu.json"); CHECK(pd_parse_nbu(text, &r) && r.official[0] == 40.1234); free(text);
    text = read_file("tests/fixtures/bank.json"); CHECK(pd_parse_bank(text, &r) && r.buy[0] == 39.9 && r.official[0] == 40.1234); free(text);
    saved = r; CHECK(!pd_parse_bank("[{\"ccy\":\"USD\",\"base_ccy\":\"UAH\",\"buy\":\"-1\",\"sale\":\"40\"}]", &r)); CHECK(!memcmp(&r, &saved, sizeof(r)));
    CHECK(!pd_parse_nbu("[{\"cc\":\"USD\",\"rate\":\"NaN\",\"exchangedate\":\"12.12.2026\"}]", &r));
    text = read_file("config/config.example.json"); CHECK(pd_parse_config(text, &c) && !strcmp(c.group, "1.1") && !c.address[0] && !c.street_id && !c.house_id && !strcmp(c.alert_region, "м. Київ")); free(text);
    CHECK(!pd_parse_config("{\"latitude\":91}", &c)); CHECK(!pd_parse_config("{\"alerts_region\":\"test\\nInjected\"}", &c));
    CHECK(pd_parse_config("{\"alerts_region_uid\":31,\"alerts_api_token\":\"old\"}", &c) && !strcmp(c.alert_region, "м. Київ"));
    CHECK(pd_parse_config("{\"alerts_region_uid\":14}", &c) && !c.alert_region[0]);
    CHECK(pd_parse_config("{\"alerts_region_uid\":14,\"alerts_region\":\"Київська область\"}", &c) && !strcmp(c.alert_region, "Київська область"));
}
static void cadence_cases(void) {
    Schedule plan = {0}, slow = {0}, day = {0};
    Preferences normal=pd_defaults(60), long_interval=pd_defaults(120);
    normal.alert_seconds=30; /* Even legacy 30-second preferences must not poll. */
    time_t wall = pd_iso_time("2026-12-12T10:00:00+02:00");
    unsigned all = (1U << PD_PROVIDERS) - 1, rates = PD_BIT(PD_BANK) | PD_BIT(PD_NBU);
    unsigned forecast = PD_BIT(PD_WEATHER) | PD_BIT(PD_AIR);
    unsigned alert = PD_BIT(PD_ALERT), power = PD_BIT(PD_OUTAGES);
    all &= ~(alert|PD_BIT(PD_HEATER));
    CHECK(normal.heater_minutes==60);
    for (int minutes=10;minutes<=60;minutes+=10) {
        Schedule schedule={0};
        Preferences boiler=normal;
        unsigned heater=PD_BIT(PD_HEATER);
        boiler.enabled=heater; boiler.heater_minutes=minutes;
        CHECK(!pd_due(&schedule,100,wall,&boiler,PD_AUTO));
        CHECK(!pd_due(&schedule,100,wall,&boiler,PD_REFRESH));
        CHECK(pd_due(&schedule,100,wall,&boiler,PD_CHECK_HEATER)==heater);
        schedule.heater_ready=1;
        CHECK(pd_due(&schedule,100,wall,&boiler,PD_AUTO)==heater);
        CHECK(!pd_due(&schedule,99+60*minutes,wall,&boiler,PD_AUTO));
        CHECK(pd_due(&schedule,100+60*minutes,wall,&boiler,PD_AUTO)==heater);
        CHECK(pd_due(&schedule,101+60*minutes,wall,&boiler,PD_CHECK_HEATER)==heater);
        boiler.enabled=0;
        CHECK(!pd_due(&schedule,200+120*minutes,wall,&boiler,PD_CHECK_HEATER));
    }
    CHECK(pd_due(&plan, 100, wall, &normal, PD_CHECK_ALERT)==alert);
    CHECK(!plan.next[PD_ALERT] && !plan.next[PD_OUTAGES]);
    CHECK(pd_due(&plan, 100, wall, &normal, 0) == all);
    CHECK(!pd_due(&plan, 129.99, wall+29, &normal, 0));
    CHECK(pd_due(&plan, 130, wall+30, &normal, 0) == 0);
    CHECK(pd_due(&plan, 1900, wall+1800, &normal, 0) == power);
    CHECK(pd_due(&plan, 3700, wall+3600, &normal, 0) == (power|forecast));
    CHECK(pd_due(&plan, 3701, wall+3601, &normal, 1) == (rates|power|forecast));
    CHECK(!pd_due(&plan, 3702, wall+3602, &normal, 0));
    CHECK(pd_due(&plan, 3730, wall+3630, &normal, 0) == 0);
    CHECK(pd_due(&slow, 0, wall, &long_interval, 0) == all);
    CHECK(pd_due(&slow, 3600, wall+3600, &long_interval, 0) == power);
    CHECK(pd_due(&slow, 7200, wall+7200, &long_interval, 0) == (power|forecast));
    normal.quiet_enabled=0; /* Exercise the original uninterrupted daily schedule. */
    time_t near_midnight = pd_iso_time("2026-12-12T23:59:58+02:00");
    CHECK(pd_due(&day, 10, near_midnight, &normal, 0) == all);
    CHECK(pd_due(&day, 11, near_midnight+1, &normal, 1) == (rates|forecast|power));
    CHECK(pd_due(&day, 12, near_midnight+2, &normal, 0) == rates);
    CHECK(!pd_due(&day, 13, near_midnight+3, &normal, 0));
    CHECK(pd_due(&day, 40.4, near_midnight+30, &normal, 0) == 0);
    CHECK(pd_due(&day, 70, near_midnight+60, &normal, 0) == 0);
    CHECK(!pd_due(&day, 70, near_midnight+60, &normal, 0));
    Config c;
    CHECK(pd_parse_config("{}", &c) && c.weather_minutes == 60);
    CHECK(pd_parse_config("{\"weather_minutes\":120}", &c) && c.weather_minutes == 120);
    CHECK(!pd_parse_config("{\"weather_minutes\":1}", &c));
}
static void preferences_cases(void) {
    Schedule plan={0};
    Preferences p=pd_defaults(60);
    Config c;
    time_t wall=pd_iso_time("2026-12-12T10:00:00+02:00");
    CHECK(pd_parse_config("{\"weather_minutes\":120}",&c) && c.prefs.weather_minutes==120 && c.prefs.air_minutes==120);
    CHECK(c.prefs.enabled==PD_ALL && c.prefs.orientation==1 && !c.prefs.manual_rates);
    CHECK(pd_period(PD_ALERT,&p)==0 && pd_period(PD_OUTAGES,&p)==1800);
    p.alert_seconds=60; p.outage_minutes=15; p.air_minutes=120; p.manual_rates=1;
    CHECK(pd_period(PD_WEATHER,&p)==3600 && pd_period(PD_AIR,&p)==7200);
    CHECK(pd_due(&plan,100,wall,&p,0)==(PD_ALL & ~PD_RATES_MASK & ~PD_BIT(PD_ALERT) & ~PD_BIT(PD_HEATER)));
    CHECK(!pd_due(&plan,130,wall+30,&p,0));
    CHECK(!pd_due(&plan,160,wall+60,&p,0));
    CHECK(pd_due(&plan,1000,wall+900,&p,0)==PD_BIT(PD_OUTAGES));
    CHECK(!(pd_due(&plan,3700,wall+3600,&p,0)&PD_BIT(PD_AIR)));
    CHECK((pd_due(&plan,3701,wall+3601,&p,1)&PD_RATES_MASK)==PD_RATES_MASK);
    p.enabled=0;
    CHECK(!pd_due(&plan,9000,wall+8900,&p,PD_CHECK_ALERT));
    CHECK(!pd_due(&plan,9000,wall+8900,&p,0));
    CHECK(!pd_due(&plan,9000,wall+8900,&p,1));
    p.enabled=PD_RATES_MASK;
    CHECK(!pd_due(&plan,9000,wall+86400,&p,0));
    CHECK(pd_due(&plan,9000,wall+86400,&p,1)==PD_RATES_MASK);
    p.manual_rates=0;
    CHECK(!pd_due(&plan,9001,wall+86401,&p,0));
    CHECK(pd_due(&plan,95400,wall+172800,&p,0)==PD_RATES_MASK);
}
static void saver_cases(void) {
    Preferences p=pd_defaults(60); Schedule plan={0};
    time_t wall=pd_iso_time("2026-12-12T10:00:00+02:00");
    CHECK(!p.saver && p.alert_seconds==60);
    CHECK(pd_due(&plan,100,wall,&p,0)==(PD_ALL & ~PD_BIT(PD_ALERT) & ~PD_BIT(PD_HEATER)));
    CHECK(!pd_due(&plan,130,wall+30,&p,0));
    CHECK(!pd_due(&plan,160,wall+60,&p,0));
    p.saver=1;
    CHECK(pd_enabled(&p)==PD_ALL);
    CHECK(pd_due(&plan,160,wall+60,&p,PD_CHECK_ALERT)==PD_BIT(PD_ALERT));
    CHECK(pd_period(PD_WEATHER,&p)==7200 && pd_period(PD_AIR,&p)==7200);
    CHECK(pd_period(PD_OUTAGES,&p)==1800);
    plan=(Schedule){0};
    int batches=0, alerts=0;
    for (int minute=0;minute<120;minute++) {
        unsigned mask=pd_due(&plan,100+minute*60,wall+minute*60,&p,0);
        if (mask) batches++;
        if (mask & PD_BIT(PD_ALERT)) alerts++;
    }
    CHECK(batches==4 && alerts==0);
    CHECK(!(pd_due(&plan,7400,wall+7300,&p,1)&PD_BIT(PD_ALERT)));
    p.saver=0;
    CHECK(pd_period(PD_WEATHER,&p)==3600 && pd_period(PD_AIR,&p)==3600);
    CHECK(!pd_due(&plan,7401,wall+7301,&p,0));
    plan=(Schedule){0};
    p.outage_minutes=p.weather_minutes=p.air_minutes=60;
    int requests=0, manual=0;
    for (int minute=0;minute<480;minute++) {
        double mono=100+60*minute;
        time_t now=wall+minute*60;
        unsigned mask=pd_due(&plan,mono,now,&p,PD_AUTO);
        CHECK(!(mask & PD_BIT(PD_ALERT)));
        if (mask) requests++;
        if (minute==5 || minute==320) {
            CHECK(pd_due(&plan,mono,now,&p,PD_CHECK_ALERT)==PD_BIT(PD_ALERT));
            manual++;
        }
    }
    CHECK(requests==8 && manual==2 && plan.next[PD_ALERT]==0);
}
static void widget_cases(void) {
    char *body; Weather w; Air a; Outages o; SlotKind kind;
    body=read_file("tests/fixtures/weather.json");
    CHECK(pd_parse_weather(body,&w) && w.hourly==18);
    CHECK(w.hours[0].at==w.observed+3600 && w.hours[0].rain==5);
    CHECK(w.days[0].rise<w.days[0].set && w.days[0].rise>0 && w.pressure==1008 && w.humidity==79);
    free(body);
    body=read_file("tests/fixtures/air.json");
    CHECK(pd_parse_air(body,&a) && a.aqi==32 && a.pm25==11.2 && a.pm10==23.4);
    free(body);
    CHECK(!pd_parse_air("{\"current\":{\"time\":1797062400,\"european_aqi\":null,\"pm10\":2,\"pm2_5\":1}}",&a));
    CHECK(!pd_parse_air("{\"current\":{\"time\":1797062400,\"european_aqi\":21,\"pm10\":2,\"pm2_5\":-1}}",&a));
    CHECK(a.aqi==32 && a.pm25==11.2);
    CHECK(!strcmp(pd_air_label(20),"Добра") && !strcmp(pd_air_label(21),"Задовільна"));
    CHECK(!strcmp(pd_air_label(101),"Вкрай погана"));
    body=read_file("tests/fixtures/dtek-day.json");
    CHECK(pd_parse_dtek(body,"47.1",pd_iso_time("2026-12-12T10:00:00+02:00"),1,&o)); free(body);
    CHECK(pd_total(o.days,SLOT_OFF)==810);
    CHECK(pd_boundary(o.days,569,&kind)==570 && kind==SLOT_OFF);
    CHECK(pd_boundary(o.days,570,&kind)==930 && kind==SLOT_ON_PLAN);
    CHECK(pd_boundary(o.days,930,&kind)==1200 && kind==SLOT_OFF);
    CHECK(pd_boundary(o.days,1200,&kind)==-1 && kind==SLOT_UNKNOWN);
    CHECK(pd_boundary(o.days+1,123,&kind)==-1 && kind==SLOT_UNKNOWN);
    o.days->slots[2].kind=SLOT_POSSIBLE;
    CHECK(pd_total(o.days,SLOT_OFF)==450);
    CHECK(pd_boundary(o.days,569,&kind)==570 && kind==SLOT_POSSIBLE);
    o.days->slots[2].kind=SLOT_ON_PLAN;
    CHECK(pd_boundary(o.days,211,&kind)==1200 && kind==SLOT_OFF);
    char status; time_t changed, cached;
    body=read_file("tests/fixtures/ubilling.json");
    CHECK(pd_parse_alert(body,"м. Київ",&status,&cached,&changed) && cached-changed==5400);
    free(body);
    CHECK(pd_parse_alert("{\"cachedat\":\"2026-12-12 10:00:00\",\"states\":{\"м. Київ\":{\"alertnow\":false,\"changed\":\"2026-12-12 11:00:00\"}}}",
          "м. Київ",&status,&cached,&changed) && !changed && status=='N');
}
static void quiet_cases(void) {
    Preferences p=pd_defaults(60);
    Schedule plan={.heater_ready=1};
    time_t midnight=pd_iso_time("2026-12-15T00:00:00+02:00");
    CHECK(p.quiet_enabled && p.quiet_start==0 && p.quiet_end==420);
    CHECK(!pd_quiet_at(&p,midnight-1) && pd_quiet_at(&p,midnight));
    CHECK(pd_quiet_at(&p,midnight+25199) && !pd_quiet_at(&p,midnight+25200));
    unsigned reads=PD_ALL & ~PD_BIT(PD_ALERT);
    CHECK(pd_due(&plan,1000,midnight-60,&p,PD_AUTO)==reads);
    Schedule before=plan;
    for (int m=0;m<420;m++) {
        for (int action=PD_AUTO;action<=PD_CHECK_HEATER;action++)
            CHECK(!pd_due(&plan,1060+m*60,midnight+m*60,&p,action));
    }
    CHECK(!memcmp(&plan,&before,sizeof(plan)));
    CHECK(pd_due(&plan,26260,midnight+25200,&p,PD_AUTO)==reads);
    CHECK(!pd_due(&plan,26261,midnight+25201,&p,PD_AUTO));
    p.quiet_start=22*60+55; p.quiet_end=5*60+5;
    CHECK(pd_quiet_at(&p,midnight-3900) && !pd_quiet_at(&p,midnight-3901));
    CHECK(pd_quiet_at(&p,midnight+304*60) && !pd_quiet_at(&p,midnight+305*60));
    p.quiet_enabled=0;
    CHECK(!pd_quiet_at(&p,midnight) && pd_due(&plan,26262,midnight,&p,PD_CHECK_ALERT));
}
static void display_cases(void) {
    Preferences p=pd_defaults(60);
    CHECK(!p.night && !p.light_auto && p.brightness==3);
    CHECK(p.light_start==1080 && p.light_end==0 && pd_light_target(&p,1110)==-1);
    p.light_auto=1;
    CHECK(pd_light_target(&p,1079)==0 && pd_light_target(&p,1080)==3);
    CHECK(pd_light_target(&p,1439)==3 && pd_light_target(&p,0)==0);
    p.light_end=90; p.brightness=100;
    CHECK(pd_light_target(&p,89)==100 && pd_light_target(&p,90)==0);
    p.light_start=30;
    CHECK(pd_light_target(&p,29)==0 && pd_light_target(&p,30)==100);
    CHECK(pd_light_target(&p,89)==100 && pd_light_target(&p,90)==0);
    p.light_start=90; CHECK(pd_light_target(&p,90)==-1);
}
static void history_cases(void) {
    RateHistory h={0}; char url[400];
    time_t today=pd_iso_time("2024-03-01T10:00:00+02:00");
    pd_history_align(&h,today);
    CHECK(!strcmp(h.dates[0],"01.02.2024") && !strcmp(h.dates[28],"29.02.2024"));
    CHECK(pd_history_query(&h,0,url,sizeof(url)) && strstr(url,"start=20240201&end=20240301&valcode=usd"));
    CHECK(pd_history_parse(&h,0,"[{\"cc\":\"USD\",\"exchangedate\":\"01.03.2024\",\"rate_per_unit\":40.8},"
                                "{\"cc\":\"USD\",\"exchangedate\":\"28.02.2024\",\"rate\":40.6}]"));
    CHECK(h.value[0][27]==40.6 && !h.value[0][28] && h.value[0][29]==40.8);
    CHECK(!pd_history_parse(&h,1,"[{\"cc\":\"USD\",\"exchangedate\":\"29.02.2024\",\"rate\":40.8}]"));
    CHECK(!pd_history_parse(&h,0,"[{\"cc\":\"USD\",\"exchangedate\":\"01.03.2024\",\"rate\":4},"
                                 "{\"cc\":\"USD\",\"exchangedate\":\"30.02.2024\",\"rate\":5}]"));
    CHECK(!pd_history_parse(&h,0,"[{\"cc\":\"USD\",\"exchangedate\":\"01.03.2024\",\"rate\":1},"
                                 "{\"cc\":\"USD\",\"exchangedate\":\"01.03.2024\",\"rate\":2}]"));
    CHECK(!pd_history_parse(&h,0,"[]") && !pd_history_parse(&h,0,"{") && h.value[0][29]==40.8);
    Rates rates={.date={"01.03.2024","01.03.2024"},.official={41.1,44.3}};
    pd_history_current(&h,&rates);
    CHECK(h.value[0][29]==41.1 && h.value[1][29]==44.3);
    CHECK(pd_history_query(&h,1,url,sizeof(url)) && strstr(url,"end=20240229&valcode=eur"));
    for (int i=0;i<PD_DAYS;i++) h.value[0][i]=40.0+i;
    CHECK(!pd_history_query(&h,0,url,sizeof(url)));
    pd_history_align(&h,today+86400);
    CHECK(h.value[0][0]==41.0 && h.value[0][28]==69 && !h.value[0][29]);
    CHECK(pd_history_query(&h,0,url,sizeof(url)) && strstr(url,"start=20240302&end=20240302"));
    pd_history_align(&h,pd_iso_time("2026-03-30T00:01:00+03:00"));
    CHECK(!strcmp(h.dates[28],"29.03.2026") && !strcmp(h.dates[0],"01.03.2026"));
    pd_history_align(&h,pd_iso_time("2027-01-01T12:00:00+02:00"));
    CHECK(!strcmp(h.dates[28],"31.12.2026") && !strcmp(h.dates[29],"01.01.2027"));
}
int main(void) {
    display_cases(); history_cases();
    map_cases(); json_cases(); alert_cases(); quiet_cases(); schedule_cases(); provider_cases(); cadence_cases(); preferences_cases(); saver_cases(); widget_cases();
    printf("PASS: %d checks (PNG map, JSON, providers, manual alerts, 8 hours, alert expiry, outage boundaries, cadence, configuration, air quality, history, lighting)\n", checks);
    return 0;
}
