#ifndef PD_DASHBOARD_H
#define PD_DASHBOARD_H
#include <time.h>
#include <stddef.h>

#define PD_ALERT_MAX_AGE 75
#define PD_LIGHT_MIN 3
#define PD_LIGHT_MAX 100
#define PD_COPY_MAX_AGE (30*60)

enum { PD_WEATHER, PD_NBU, PD_BANK, PD_ALERT, PD_OUTAGES, PD_AIR, PD_HEATER, PD_PROVIDERS };
#define PD_ALL ((1U << PD_PROVIDERS) - 1)
#define PD_RATES_MASK ((1U << PD_BANK) | (1U << PD_NBU))
typedef struct {
    unsigned enabled;
    int orientation, weather_minutes, air_minutes, outage_minutes, alert_seconds, manual_rates, saver;
    int night, light_auto, light_start, light_end, brightness, heater_minutes;
    int quiet_enabled, quiet_start, quiet_end;
} Preferences;
typedef struct {
    Preferences prefs;
    char city[80], address[160], group[16], alert_region[96], ca_bundle[256];
    double latitude, longitude;
    int weather_minutes, region_id, dso_id, street_id, house_id;
} Config;
typedef struct { time_t at, rise, set; double high, low, rain; int code; } Forecast;
typedef struct { time_t at; double temp; int rain, code; } Hour;
typedef struct {
    double temp, feels, wind, humidity, pressure;
    int code; time_t observed; Forecast days[5]; int count;
    Hour hours[18]; int hourly;
} Weather;
typedef struct { time_t observed; double aqi, pm25, pm10; } Air;
typedef struct { double next[PD_PROVIDERS]; time_t rate_day[2]; int heater_ready; } Schedule;
#define PD_BIT(id) (1U << (id))
typedef struct { double official[2], buy[2], sell[2]; char date[2][16]; } Rates;
typedef enum { SLOT_UNKNOWN, SLOT_ON_PLAN, SLOT_OFF, SLOT_POSSIBLE } SlotKind;
typedef struct { int start, end; SlotKind kind; } Slot;
typedef struct { char date[11], status[48]; Slot slots[48]; int count; } OutageDay;
typedef struct { OutageDay days[2]; time_t published,started,estimate,copy_at; int mirror; } Outages;
#define PD_DAYS 30
typedef struct {
    char dates[PD_DAYS][11];  /* NBU effective dates, DD.MM.YYYY, oldest first */
    double value[2][PD_DAYS]; /* USD and EUR. Zero denotes a missing quote. */
} RateHistory;
void pd_history_align(RateHistory *h,time_t wall);
void pd_history_current(RateHistory *h,const Rates *rates);
int pd_history_parse(RateHistory *h,int currency,const char *body);
int pd_history_query(const RateHistory *h,int currency,char *url,size_t capacity);
int pd_history_load(RateHistory *h,const char *dir,time_t wall);
int pd_history_save(const RateHistory *h,const char *dir);
typedef struct { time_t fetched; double checked_mono; int failed, valid; } Freshness;
/* Positive codes are libcurl errors, HTTP responses use -status. */
enum { PD_ERR_WIFI=-1, PD_ERR_DATA=-2, PD_ERR_EMPTY=-3, PD_ERR_CA=-4, PD_ERR_LOGIN=-5,
       PD_ERR_NO_HEATER=-6, PD_ERR_HEATER_OFFLINE=-7, PD_ERR_SESSION=-8,
       PD_ERR_POWER_UNKNOWN=-9, PD_ERR_POWER_UNCONFIRMED=-10, PD_ERR_MODE_UNKNOWN=-11,
       PD_ERR_MODE_UNCONFIRMED=-12, PD_ERR_ADDRESS=-13, PD_ERR_DTEK=-14, PD_ERR_DTEK_ACCESS=-15, PD_ERR_DTEK_COPY=-16,
       PD_ERR_DTEK_STALE=-17 };
/* A map is shared separately from the frequently copied UI state. */
enum { PD_AUTO, PD_REFRESH, PD_CHECK_ALERT, PD_CHECK_HEATER };
enum { PD_MAP_W=1000, PD_MAP_H=670 };
typedef struct { unsigned char pixel[PD_MAP_H][PD_MAP_W]; } AlertMap;
AlertMap *pd_decode_map(const unsigned char *png, size_t n);
int pd_render_map(const AlertMap *map, unsigned char *pixels, int w, int h, int night);
int pd_network_map(unsigned id, unsigned char *pixels, int w, int h, int night);
/* UI actions use separate values from the Ariston wire protocol. */
enum { PD_HEAT_OFF, PD_HEAT_ON, PD_HEAT_ECO, PD_HEAT_MANUAL, PD_HEAT_BOOST, PD_HEAT_ACTIONS };
typedef struct {
    double temperature, target;
    int has_target, heating, power, showers, no_temperature;
    int mode, eco, can_boost;
} HeaterReading;
enum { PD_AR_NONE, PD_AR_LOGIN, PD_AR_LIST, PD_AR_READING };
typedef struct {
    HeaterReading reading;
    char name[96];
    int connected, devices, index, busy, switching, failed_step, renewable;
    unsigned sample;
} Heater;
int pd_heater_login(const char *email,const char *password);
int pd_heater_next(void);
int pd_heater_current_mode(const HeaterReading *r);
int pd_heater_can_change(const HeaterReading *r,int action);
int pd_heater_command(int action,unsigned sample);
void pd_network_heater_detail(int opened);
#define PD_DETAIL_MINUTES 10
void pd_heater_logout(void);
void pd_wipe(void *memory,size_t n);
typedef struct {
    Heater heater;
    unsigned map_id, requests, alert_checks;
    double transfer_seconds;
    int map_error, alert_busy;
    int errors[PD_PROVIDERS]; RateHistory history; Weather weather; Air air; Rates rates; double prior[2]; time_t prior_at, plan_changed_at; Outages outages; time_t alert_cached_at, alert_changed; char alert; char outage_group[16]; int address_verified; Freshness sources[PD_PROVIDERS]; unsigned revision; } State;

void pd_config_defaults(Config *config);
int pd_parse_config(const char *json, Config *config);
int pd_parse_weather(const char *json, Weather *weather);
int pd_parse_nbu(const char *json, Rates *rates);
int pd_parse_bank(const char *json, Rates *rates);
int pd_parse_alert(const char *json, const char *region, char *status, time_t *cached_at, time_t *changed);
int pd_dtek_form(const char *page,const char *address,char token[256],char house[48],char post[1024]);
int pd_dtek_address(const char *page,const char *reply,const char *house,time_t now,
                    char group[16],Outages *out);
int pd_dtek_valid_group(const char *name);
int pd_dtek_copy(const char *body,const char *group,time_t now,Outages *out);
int pd_parse_dtek(const char *body,const char *group,time_t now,int mirror,Outages *out);
int pd_yasno_id(const char *text,const char *value);
int pd_parse_group(const char *json, char *group, size_t size);
int pd_is_fresh(const Freshness *source, double now_mono, int max_age);
char pd_effective_alert(const State *state, double now_mono, time_t wall);
SlotKind pd_slot_at(const OutageDay *day, int minute);
time_t pd_iso_time(const char *text);
const char *pd_weather_name(int code);
double pd_monotonic(void);

int pd_network_start(const Config *config, const char *directory);
void pd_network_snapshot(State *state);
int pd_parse_air(const char *json, Air *out);
const char *pd_air_label(double index);
int pd_same_day(time_t a, time_t b);
Preferences pd_defaults(int weather_minutes);
unsigned pd_enabled(const Preferences *p);
int pd_load_prefs(const char *dir, Preferences *out);
int pd_quiet_at(const Preferences *p,time_t wall);
int pd_light_target(const Preferences *prefs, int minute);
int pd_save_prefs(const char *dir, const Preferences *p);
void pd_network_configure(const Preferences *p);
int pd_period(int id, const Preferences *p);
unsigned pd_due(Schedule *plan, double mono, time_t wall, const Preferences *p, int manual);
int pd_total(const OutageDay *day, SlotKind kind);
int pd_boundary(const OutageDay *day, int minute, SlotKind *next);
unsigned pd_network_due(int manual);
int pd_network_delay_ms(void);
void pd_network_dispatch(unsigned mask, int connected);
void pd_network_recovered(void);
int pd_network_busy(void);
int pd_network_blocked(void);
int pd_network_once(int enable);
void pd_network_pause(int paused,unsigned waiting);
void pd_network_stop(void);
#endif
