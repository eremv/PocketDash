#define _GNU_SOURCE
#include "dashboard.h"
#include "json.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

double pd_monotonic(void) {
    struct timespec t;
    /* Count time in standby on kernels that support it. Older readers fall
       back to the monotonic clock and still check wall-clock snapshot ages. */
#ifdef CLOCK_BOOTTIME
    if (!clock_gettime(CLOCK_BOOTTIME, &t)) return t.tv_sec + t.tv_nsec / 1e9;
#endif
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return t.tv_sec + t.tv_nsec / 1e9;
}
static int num(const Json *j, int parent, const char *key, double *out) { return j_number(j, j_get(j, parent, key), out); }
static int str(const Json *j, int parent, const char *key, char *out, size_t size) { return j_string(j, j_get(j, parent, key), out, size); }
static int integer(double n, int low, int high) { return n >= low && n <= high && n == floor(n); }
static int optional_string(const Json *j, const char *key, char *dest, size_t size) {
    int t = j_get(j, 0, key); return t < 0 || j_string(j, t, dest, size);
}
static int optional_int(const Json *j, const char *key, int *dest) {
    double n; int t = j_get(j, 0, key);
    if (t < 0) return 1;
    if (!j_number(j, t, &n) || !integer(n, 1, 10000000)) return 0;
    *dest = (int)n; return 1;
}

void pd_config_defaults(Config *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->city, sizeof(c->city), "Київ");
    snprintf(c->group, sizeof(c->group), "1.1");
    snprintf(c->ca_bundle, sizeof(c->ca_bundle), "cacert.pem");
    c->weather_minutes = 60;
    c->prefs = pd_defaults(c->weather_minutes);
    c->latitude = 50.4501; c->longitude = 30.5234;
    snprintf(c->alert_region, sizeof(c->alert_region), "м. Київ");
    c->region_id = 25; c->dso_id = 902;
}
int pd_parse_config(const char *text, Config *out) {
    Json j; Config c; int ok, i; double n;
    pd_config_defaults(&c);
    if (!j_parse(&j, text, strlen(text))) return 0;
    ok = j.tokens[0].type == J_OBJECT
        && optional_string(&j, "city", c.city, sizeof(c.city))
        && optional_string(&j, "address", c.address, sizeof(c.address))
        && optional_string(&j, "yasno_group", c.group, sizeof(c.group))
        && optional_string(&j, "alerts_region", c.alert_region, sizeof(c.alert_region))
        && optional_string(&j, "ca_bundle", c.ca_bundle, sizeof(c.ca_bundle))
        && optional_int(&j, "weather_minutes", &c.weather_minutes)
        && (c.weather_minutes == 60 || c.weather_minutes == 120)
        && optional_int(&j, "yasno_region_id", &c.region_id)
        && optional_int(&j, "yasno_dso_id", &c.dso_id)
        && optional_int(&j, "yasno_street_id", &c.street_id)
        && optional_int(&j, "yasno_house_id", &c.house_id);
    /* Older configs used numeric provider IDs. Only 31 identifies the default city. */
    if (j_get(&j, 0, "alerts_region") < 0 && j_get(&j, 0, "alerts_region_uid") >= 0 &&
        (!num(&j, 0, "alerts_region_uid", &n) || n != 31)) c.alert_region[0] = 0;
    if (j_get(&j, 0, "latitude") >= 0) {
        if (!num(&j, 0, "latitude", &n) || fabs(n) > 90) ok = 0; else c.latitude = n;
    }
    if (j_get(&j, 0, "longitude") >= 0) {
        if (!num(&j, 0, "longitude", &n) || fabs(n) > 180) ok = 0; else c.longitude = n;
    }
    if (!c.city[0] || !c.group[0]) ok = 0;
    for (i = 0; c.group[i]; i++) if (!isdigit((unsigned char)c.group[i]) && c.group[i] != '.') ok = 0;
    c.prefs = pd_defaults(c.weather_minutes);
    j_free(&j); if (ok) *out = c; return ok;
}

time_t pd_iso_time(const char *text) {
    int y, mo, d, h, m, s, used = 0, oh = 0, om = 0, sign = 1;
    long days = 0; int year, month, leap; const char *p;
    const int month_days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &m, &s, &used) != 6 ||
        y < 2020 || y > 2037 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || h < 0 || m < 0 || m > 59 || s < 0 || s > 59) return 0;
    p = text + used;
    if (*p == '.') { p++; if (!isdigit((unsigned char)*p)) return 0; while (isdigit((unsigned char)*p)) p++; }
    if (*p == '+' || *p == '-') {
        int n = 0; sign = *p++ == '-' ? -1 : 1;
        if (sscanf(p, "%2d:%2d%n", &oh, &om, &n) != 2 || oh < 0 || oh > 14 || om < 0 || om > 59 || p[n]) return 0;
    } else if (*p != 'Z' || p[1]) return 0;
    leap = y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
    if (d > month_days[mo - 1] + (mo == 2 && leap)) return 0;
    for (year = 1970; year < y; year++) days += 365 + (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    for (month = 1; month < mo; month++) days += month_days[month - 1] + (month == 2 && leap);
    days += d - 1;
    return (time_t)(days * 86400L + h * 3600 + m * 60 + s - sign * (oh * 3600 + om * 60));
}

int pd_parse_weather(const char *text, Weather *out) {
    Json j; Weather w; double n; int c, daily, array, i, ok = 1;
    memset(&w, 0, sizeof(w));
    if (!j_parse(&j, text, strlen(text))) return 0;
    c = j_get(&j, 0, "current"); daily = j_get(&j, 0, "daily"); array = j_get(&j, daily, "time");
    ok = num(&j, c, "temperature_2m", &w.temp) && w.temp >= -100 && w.temp <= 70
        && num(&j, c, "apparent_temperature", &w.feels) && w.feels >= -120 && w.feels <= 90
        && num(&j, c, "wind_speed_10m", &w.wind) && w.wind >= 0 && w.wind <= 150
        && num(&j, c, "weather_code", &n) && integer(n, 0, 99);
    if (ok) w.code = (int)n;
    if (!num(&j, c, "relative_humidity_2m", &w.humidity) || w.humidity < 0 || w.humidity > 100) w.humidity = -1;
    if (!num(&j, c, "surface_pressure", &w.pressure) || w.pressure < 300 || w.pressure > 1200) w.pressure = -1;
    if (!num(&j, c, "time", &n) || n < 1577836800 || n > 2145916799) ok = 0; else w.observed = (time_t)n;
    for (i = 0; i < 5 && j_at(&j, array, i) >= 0; i++) {
        Forecast *day = &w.days[i];
        if (!j_number(&j, j_at(&j, array, i), &n) || n < 1577836800 || n > 2145916799) { ok = 0; break; }
        day->at = (time_t)n;
        if (!j_number(&j, j_at(&j, j_get(&j, daily, "temperature_2m_max"), i), &day->high)
            || !j_number(&j, j_at(&j, j_get(&j, daily, "temperature_2m_min"), i), &day->low)
            || !j_number(&j, j_at(&j, j_get(&j, daily, "precipitation_probability_max"), i), &day->rain)
            || day->rain < 0 || day->rain > 100 || day->high < day->low || day->low < -100 || day->high > 70
            || !j_number(&j, j_at(&j, j_get(&j, daily, "weather_code"), i), &n) || !integer(n, 0, 99)) { ok = 0; break; }
        day->code = (int)n; w.count++;
        if (j_number(&j, j_at(&j, j_get(&j, daily, "sunrise"), i), &n) && integer(n, 1577836800, 2145916799)) day->rise = (time_t)n;
        if (j_number(&j, j_at(&j, j_get(&j, daily, "sunset"), i), &n) && integer(n, 1577836800, 2145916799)) day->set = (time_t)n;
    }
    if (w.count < 3) ok = 0;
    /* Keep a small rolling forecast. A missing hour never shifts a later reading. */
    int hourly = j_get(&j, 0, "hourly");
    array = j_get(&j, hourly, "time");
    for (i = 0; i < 130 && w.hourly < 18 && j_at(&j, array, i) >= 0; i++) {
        Hour *hour = &w.hours[w.hourly];
        if (!j_number(&j, j_at(&j, array, i), &n) || !integer(n, 1577836800, 2145916799)
            || n <= w.observed || n > w.observed + 19 * 3600 || (w.hourly && n <= w.hours[w.hourly - 1].at)) continue;
        hour->at = (time_t)n;
        if (!j_number(&j, j_at(&j, j_get(&j, hourly, "temperature_2m"), i), &hour->temp)
            || hour->temp < -100 || hour->temp > 70
            || !j_number(&j, j_at(&j, j_get(&j, hourly, "weather_code"), i), &n) || !integer(n, 0, 99)) continue;
        hour->code = (int)n;
        hour->rain = j_number(&j, j_at(&j, j_get(&j, hourly, "precipitation_probability"), i), &n)
            && integer(n, 0, 100) ? (int)n : -1;
        w.hourly++;
    }
    j_free(&j); if (ok) *out = w; return ok;
}

int pd_parse_nbu(const char *text, Rates *out) {
    Json j; Rates r = *out; int i, found = 0;
    if (!j_parse(&j, text, strlen(text))) return 0;
    for (i = 0; j_at(&j, 0, i) >= 0; i++) {
        int row = j_at(&j, 0, i), code = j_get(&j, row, "cc");
        int currency = j_equal(&j, code, "USD") ? 0 : j_equal(&j, code, "EUR") ? 1 : -1;
        if (currency < 0) continue;
        if (!num(&j, row, "rate", &r.official[currency]) || r.official[currency] <= 0 || r.official[currency] > 10000
            || !str(&j, row, "exchangedate", r.date[currency], sizeof(r.date[currency]))) { j_free(&j); return 0; }
        found |= 1 << currency;
    }
    j_free(&j); if (found == 3) *out = r; return found == 3;
}
int pd_parse_bank(const char *text, Rates *out) {
    Json j; Rates r = *out; int i, found = 0;
    if (!j_parse(&j, text, strlen(text))) return 0;
    for (i = 0; j_at(&j, 0, i) >= 0; i++) {
        int row = j_at(&j, 0, i), code = j_get(&j, row, "ccy");
        int currency = j_equal(&j, code, "USD") ? 0 : j_equal(&j, code, "EUR") ? 1 : -1;
        if (currency < 0 || !j_equal(&j, j_get(&j, row, "base_ccy"), "UAH")) continue;
        if (!num(&j, row, "buy", &r.buy[currency]) || !num(&j, row, "sale", &r.sell[currency])
            || r.buy[currency] <= 0 || r.sell[currency] < r.buy[currency] || r.sell[currency] > 10000) { j_free(&j); return 0; }
        found |= 1 << currency;
    }
    j_free(&j); if (found == 3) *out = r; return found == 3;
}
static time_t local_stamp(const char *stamp) {
    struct tm local = {0}; char canonical[32]; time_t result;
    if (!strptime(stamp, "%Y-%m-%d %H:%M:%S", &local)) return 0;
    local.tm_isdst = -1;
    result = mktime(&local);
    if (result <= 0 || !strftime(canonical, sizeof(canonical), "%Y-%m-%d %H:%M:%S", &local)
        || strcmp(canonical, stamp)) return 0;
    return result;
}
int pd_parse_alert(const char *text, const char *region, char *status, time_t *cached_at, time_t *changed) {
    Json j; char stamp[32]; int row, alert, ok; time_t cached = 0, event = 0;
    if (!region[0] || !j_parse(&j, text, strlen(text))) return 0;
    row = j_get(&j, j_get(&j, 0, "states"), region);
    ok = j_bool(&j, j_get(&j, row, "alertnow"), &alert)
        && str(&j, 0, "cachedat", stamp, sizeof(stamp)) && (cached = local_stamp(stamp));
    if (ok && str(&j, row, "changed", stamp, sizeof(stamp))) event = local_stamp(stamp);
    j_free(&j);
    if (!ok) return 0;
    *status = alert ? 'A' : 'N';
    *cached_at = cached;
    if (changed) *changed = event <= cached ? event : 0;
    return 1;
}
/* Search results are prefix matches. Only a single exact, positive ID
   is safe to use, even when a similarly numbered house appears first. */
int pd_yasno_id(const char *text,const char *value) {
    Json j;
    if (!value || !*value || !j_parse(&j,text,strlen(text))) return 0;
    int id=0;
    if (j.tokens[0].type==J_ARRAY) for (int i=0;i<j.tokens[0].count;i++) {
        int row=j_at(&j,0,i);
        if (!j_equal(&j,j_get(&j,row,"value"),value)) continue;
        double n;
        if (id || !num(&j,row,"id",&n) || !integer(n,1,10000000)) { id=0; break; }
        id=(int)n;
    }
    j_free(&j);
    return id;
}
int pd_parse_group(const char *text, char *group, size_t size) {
    Json j; double g, sub; int ok;
    if (!j_parse(&j, text, strlen(text))) return 0;
    ok = num(&j, 0, "group", &g) && integer(g, 1, 1000) && num(&j, 0, "subgroup", &sub) && integer(sub, 1, 10);
    if (ok) { int len = snprintf(group, size, "%d.%d", (int)g, (int)sub); ok = len > 0 && (size_t)len < size; }
    j_free(&j); return ok;
}
int pd_is_fresh(const Freshness *s, double now, int max_age) {
    return s->valid && !s->failed && s->checked_mono > 0 && now >= s->checked_mono && now - s->checked_mono <= max_age;
}
char pd_effective_alert(const State *s, double now, time_t wall) {
    double age = difftime(wall, s->alert_cached_at);
    return age >= 0 && age <= PD_ALERT_MAX_AGE && pd_is_fresh(&s->sources[PD_ALERT], now, PD_ALERT_MAX_AGE)
        ? s->alert : '?';
}
SlotKind pd_slot_at(const OutageDay *day, int minute) {
    int i; for (i = 0; i < day->count; i++) if (day->slots[i].start <= minute && minute < day->slots[i].end) return day->slots[i].kind;
    return SLOT_UNKNOWN;
}
const char *pd_weather_name(int code) {
    if (code == 0) return "Ясно";
    if (code == 1 || code == 2) return "Мінлива хмарність";
    if (code == 3) return "Хмарно";
    if (code == 45 || code == 48) return "Туман";
    if (code >= 51 && code <= 57) return "Мряка";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "Дощ";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Сніг";
    if (code == 95 || code == 96 || code == 99) return "Гроза";
    return "Невідомо";
}

int pd_parse_air(const char *text, Air *out) {
    Json j; Air a = {0}; int c, ok; double n;
    if (!j_parse(&j, text, strlen(text))) return 0;
    c = j_get(&j, 0, "current");
    ok = num(&j, c, "time", &n) && integer(n, 1577836800, 2145916799)
        && num(&j, c, "european_aqi", &a.aqi) && a.aqi >= 0 && a.aqi <= 2000
        && num(&j, c, "pm2_5", &a.pm25) && a.pm25 >= 0 && a.pm25 <= 10000
        && num(&j, c, "pm10", &a.pm10) && a.pm10 >= 0 && a.pm10 <= 10000;
    j_free(&j);
    if (ok) { a.observed = (time_t)n; *out = a; }
    return ok;
}
const char *pd_air_label(double index) {
    if (index <= 20) return "Добра";
    if (index <= 40) return "Задовільна";
    if (index <= 60) return "Помірна";
    if (index <= 80) return "Погана";
    if (index <= 100) return "Дуже погана";
    return "Вкрай погана";
}
int pd_total(const OutageDay *day, SlotKind kind) {
    int i, total = 0;
    for (i = 0; i < day->count; i++)
        if (day->slots[i].kind == kind) total += day->slots[i].end - day->slots[i].start;
    return total;
}
int pd_boundary(const OutageDay *day, int minute, SlotKind *next) {
    int i; SlotKind kind = pd_slot_at(day, minute);
    *next = SLOT_UNKNOWN;
    if (kind == SLOT_UNKNOWN) return -1;
    for (i = 0; i < day->count; i++) {
        if (day->slots[i].start > minute && day->slots[i].kind != kind) {
            *next = day->slots[i].kind;
            return day->slots[i].start;
        }
    }
    return -1; /* Midnight is not evidence of a restoration. */
}
int pd_same_day(time_t a, time_t b) {
    struct tm x, y;
    return a > 0 && b > 0 && localtime_r(&a, &x) && localtime_r(&b, &y)
        && x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}
Preferences pd_defaults(int weather_minutes) {
    return (Preferences){PD_ALL, 1, weather_minutes, weather_minutes, 30, 60, 0, 0, 0, 0, 18*60, 0, PD_LIGHT_MIN, 60, 1, 0, 7*60};
}
/* The saver is an overlay. Keep the user's normal widget choices intact. */
unsigned pd_enabled(const Preferences *p) {
    return p->enabled;
}
static int preferences_valid(const Preferences *p) {
    unsigned rates=p->enabled & PD_RATES_MASK;
    return !(p->enabled & ~PD_ALL) && (rates==0 || rates==PD_RATES_MASK)
        && (p->orientation>=0 && p->orientation<=3)
        && (p->weather_minutes==60 || p->weather_minutes==120)
        && (p->air_minutes==60 || p->air_minutes==120)
        && (p->outage_minutes==15 || p->outage_minutes==30 || p->outage_minutes==60)
        && p->heater_minutes>=10 && p->heater_minutes<=60 && p->heater_minutes%10==0
        && (p->alert_seconds==30 || p->alert_seconds==60)
        && (p->manual_rates==0 || p->manual_rates==1)
        && (p->saver==0 || p->saver==1)
        && (p->night==0 || p->night==1) && (p->light_auto==0 || p->light_auto==1)
        && p->light_start>=0 && p->light_start<1440 && p->light_end>=0 && p->light_end<1440
        && (p->quiet_enabled==0 || p->quiet_enabled==1)
        && p->quiet_start>=0 && p->quiet_start<1440 && p->quiet_end>=0 && p->quiet_end<1440
        && p->quiet_start!=p->quiet_end
        && p->light_start!=p->light_end && p->brightness>=PD_LIGHT_MIN && p->brightness<=PD_LIGHT_MAX;
}
static int in_window(int start,int end,int minute) {
    return start<end ? minute>=start && minute<end : start>end && (minute>=start || minute<end);
}
int pd_quiet_at(const Preferences *p,time_t wall) {
    struct tm tm;
    return p->quiet_enabled && localtime_r(&wall,&tm) &&
        in_window(p->quiet_start,p->quiet_end,tm.tm_hour*60+tm.tm_min);
}
/* Negative means leave the system setting alone. End is exclusive. */
int pd_light_target(const Preferences *p,int minute) {
    if (!p->light_auto || p->light_start==p->light_end) return -1;
    int on=in_window(p->light_start,p->light_end,minute);
    return on ? (p->brightness<PD_LIGHT_MIN ? PD_LIGHT_MIN : p->brightness) : 0;
}
int pd_load_prefs(const char *dir, Preferences *out) {
    const char *keys[]={"version","enabled","orientation","weather_minutes","air_minutes",
                        "outage_minutes","alert_seconds","manual_rates"};
    int values[8],i; char path[768],buf[1024]; FILE *file; size_t size; Json j;
    if (snprintf(path,sizeof(path),"%s/preferences.json",dir)>=(int)sizeof(path)) return 0;
    file=fopen(path,"rb"); if (!file) return 0;
    size=fread(buf,1,sizeof(buf),file); fclose(file);
    if (!size || size==sizeof(buf) || !j_parse(&j,buf,size)) return 0;
    for (i=0;i<8;i++) {
        double n;
        int field=j_get(&j,0,keys[i]);
        if (field<0 || j.tokens[field].type!=J_NUMBER ||
            !j_number(&j,field,&n) || !integer(n,0,i==1?PD_ALL:120)) break;
        values[i]=(int)n;
    }
    Preferences p=pd_defaults(60);
    if (i!=8 || values[0]<1 || values[0]>5) { j_free(&j); return 0; }
    if (values[0]>=2) {
        int t=j_get(&j,0,"saver");
        if (t<0 || !j_bool(&j,t,&p.saver)) { j_free(&j); return 0; }
    }
    if (values[0]>=3) {
        const char *names[]={"light_start","light_end","brightness"};
        int *fields[]={&p.light_start,&p.light_end,&p.brightness};
        if (!j_bool(&j,j_get(&j,0,"night"),&p.night) ||
            !j_bool(&j,j_get(&j,0,"light_auto"),&p.light_auto)) { j_free(&j); return 0; }
        for (i=0;i<3;i++) {
            double n;
            if (!num(&j,0,names[i],&n) || !integer(n,0,1439)) { j_free(&j); return 0; }
            *fields[i]=(int)n;
        }
    }
    if (values[0]>=4) {
        double minutes;
        if (!num(&j,0,"heater_minutes",&minutes) || !integer(minutes,10,60)) { j_free(&j); return 0; }
        p.heater_minutes=(int)minutes;
    } else {
        /* The new tile makes no requests until the owner signs in. */
        values[1]|=PD_BIT(PD_HEATER);
    }
    if (values[0]>=5) {
        double start,end;
        if (!j_bool(&j,j_get(&j,0,"quiet_enabled"),&p.quiet_enabled) ||
            !num(&j,0,"quiet_start",&start) || !integer(start,0,1439) ||
            !num(&j,0,"quiet_end",&end) || !integer(end,0,1439)) { j_free(&j); return 0; }
        p.quiet_start=(int)start; p.quiet_end=(int)end;
    }
    j_free(&j);
    p.enabled=(unsigned)values[1]; p.orientation=values[2]; p.weather_minutes=values[3];
    p.air_minutes=values[4]; p.outage_minutes=values[5]; p.alert_seconds=values[6]; p.manual_rates=values[7];
    /* v0.4.0 accepted 1 and 2, which leave the 626 dark. */
    if (p.brightness>0 && p.brightness<PD_LIGHT_MIN) p.brightness=PD_LIGHT_MIN;
    if (!preferences_valid(&p)) return 0;
    /* Move v0.3 installs to the new one-minute default on upgrade. Once the
       user explicitly saves 30 seconds in v2, honor it on every launch. */
    if (values[0]==1) p.alert_seconds=60;
    *out=p; return 1;
}
int pd_save_prefs(const char *dir,const Preferences *p) {
    char path[768],tmp[780]; FILE *file; int ok;
    if (!preferences_valid(p) ||
        snprintf(path,sizeof(path),"%s/preferences.json",dir)>=(int)sizeof(path)) return 0;
    snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    file=fopen(tmp,"wb"); if (!file) return 0;
    ok=fprintf(file,"{\n  \"version\": 5,\n  \"enabled\": %u,\n  \"orientation\": %d,\n"
                    "  \"weather_minutes\": %d,\n  \"air_minutes\": %d,\n  \"outage_minutes\": %d,\n"
                    "  \"alert_seconds\": %d,\n  \"manual_rates\": %d,\n  \"saver\": %s,\n"
                    "  \"night\": %s,\n  \"light_auto\": %s,\n  \"light_start\": %d,\n"
                    "  \"light_end\": %d,\n  \"brightness\": %d,\n  \"heater_minutes\": %d,\n"
                    "  \"quiet_enabled\": %s,\n  \"quiet_start\": %d,\n  \"quiet_end\": %d\n}\n",
               p->enabled,p->orientation,p->weather_minutes,p->air_minutes,
               p->outage_minutes,p->alert_seconds,p->manual_rates,p->saver?"true":"false",
               p->night?"true":"false",p->light_auto?"true":"false",
               p->light_start,p->light_end,p->brightness,p->heater_minutes,
               p->quiet_enabled?"true":"false",p->quiet_start,p->quiet_end)>0;
    if (fclose(file)!=0) ok=0;
    if (ok && !rename(tmp,path)) return 1;
    unlink(tmp); return 0;
}
int pd_period(int id, const Preferences *p) {
    if (id==PD_ALERT) return 0; /* Old alert_seconds is kept for preferences compatibility only. */
    if (id==PD_HEATER) return p->heater_minutes*60;
    if (id==PD_OUTAGES) return 60*p->outage_minutes;
    if (p->saver && (id==PD_WEATHER || id==PD_AIR)) return 7200;
    if (id==PD_WEATHER) return 60*p->weather_minutes;
    if (id==PD_AIR) return 60*p->air_minutes;
    return 86400;
}
unsigned pd_due(Schedule *plan, double mono, time_t wall, const Preferences *p, int manual) {
    if (pd_quiet_at(p,wall)) return 0;
    if (manual==PD_CHECK_ALERT) return pd_enabled(p) & PD_BIT(PD_ALERT);
    if (manual==PD_CHECK_HEATER) return pd_enabled(p) & PD_BIT(PD_HEATER);
    unsigned mask = 0; int id;
    for (id = 0; id < PD_PROVIDERS; id++) {
        if (id==PD_ALERT || !(pd_enabled(p) & PD_BIT(id))) continue;
        if (id==PD_HEATER && !plan->heater_ready) continue;
        if (id == PD_NBU || id == PD_BANK) {
            if (p->manual_rates && !manual) continue;
            /* A local calendar date also handles 23- and 25-hour days. */
            if (!manual && pd_same_day(plan->rate_day[id - PD_NBU], wall)) continue;
            plan->rate_day[id - PD_NBU] = wall;
        } else {
            double deadline = plan->next[id];
            int period = pd_period(id, p);
            if (mono < deadline && !manual) continue;
            /* Count from the planned start, never from completion of a slow transfer. */
            plan->next[id] = deadline > 0 && deadline <= mono && mono - deadline < period
                ? deadline + period : mono + period;
        }
        mask |= PD_BIT(id);
    }
    return mask;
}
