#define _GNU_SOURCE
#include <inkview.h>
#include "dashboard.h"
#include "accounts.h"
#include <limits.h>
#include <stdarg.h>

typedef struct { int x, y, w, h; } Box;
typedef struct {
    int width, height;
    Box header, weather, rates, outage, air, heater, footer;
} Layout;
static const Layout landscape = {
    .width = 1024, .height = 758, .header = {12, 12, 1000, 98},
    .weather = {12, 120, 552, 265}, .rates = {576, 120, 436, 265},
    .outage = {12, 464, 1000, 206}, .air = {12, 395, 1000, 59}, .footer = {12, 682, 1000, 76}
};
static const Layout portrait = {
    .width = 758, .height = 1024, .header = {12, 12, 734, 111},
    .weather = {12, 133, 734, 265}, .rates = {12, 476, 734, 217},
    .outage = {12, 703, 734, 233}, .air = {12, 408, 734, 58}, .footer = {12, 948, 734, 76}
};
static const Layout *layout = &landscape;
static Box detail_box(void) {
    Box b = layout->weather;
    b.w = layout->header.w;
    b.h = layout->outage.y + layout->outage.h - b.y;
    return b;
}
static int contains(Box b, int x, int y) {
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}
static Config config;
static State shown;
static ifont *fonts[7];
static int active = 1, tomorrow, page, original_orientation, network_started;
static time_t last_minute;
static char last_alert = 0, data_dir[512];
static double scale_x = 1, scale_y = 1, last_power = -100;
static const char *days[] = {"Неділя", "Понеділок", "Вівторок", "Середа", "Четвер", "П’ятниця", "Субота"};
static const char *short_days[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
static const char *months[] = {"січня", "лютого", "березня", "квітня", "травня", "червня", "липня", "серпня", "вересня", "жовтня", "листопада", "грудня"};
static int sx(int n) { return (int)(n * scale_x); }
static int sy(int n) { return (int)(n * scale_y); }
static int ink(int color) { return config.prefs.night ? (color==BLACK?WHITE:BLACK) : color; }
static void fill(int x, int y, int w, int h, int color) { FillArea(sx(x), sy(y), sx(w), sy(h), ink(color)); }
static void rect(int x, int y, int w, int h) { DrawRect(sx(x), sy(y), sx(w), sy(h), ink(BLACK)); }
static void line(int x, int y, int x2, int y2) { DrawLine(sx(x), sy(y), sx(x2), sy(y2), ink(BLACK)); }
static void text(int x, int y, int w, int h, int font, int color, const char *format, ...) {
    char buffer[512]; va_list args; va_start(args, format); vsnprintf(buffer, sizeof(buffer), format, args); va_end(args);
    SetFont(fonts[font], ink(color)); DrawTextRect(sx(x), sy(y), sx(w), sy(h), buffer, ALIGN_LEFT | VALIGN_TOP);
}
static void update(Box b) { PartialUpdate(sx(b.x), sy(b.y), sx(b.w), sy(b.h)); }
static void panel(Box b, const char *title) {
    fill(b.x, b.y, b.w, b.h, WHITE); rect(b.x, b.y, b.w, b.h); fill(b.x, b.y, b.w, 29, BLACK);
    text(b.x + 10, b.y + 3, b.w - 20, 26, 0, WHITE, "%s", title);
}
static void button(Box b, const char *label, int selected) {
    fill(b.x, b.y, b.w, b.h, selected ? BLACK : WHITE);
    rect(b.x, b.y, b.w, b.h);
    SetFont(fonts[1], ink(selected ? WHITE : BLACK));
    DrawTextRect(sx(b.x + 2), sy(b.y), sx(b.w - 4), sy(b.h), label, ALIGN_CENTER | VALIGN_MIDDLE);
}

#ifdef PD_SIMULATOR
time_t pd_sim_time(void);
#define wall_now() pd_sim_time()
#else
#define wall_now() time(NULL)
#endif
enum { HOME, FORECAST, RATES, PLAN, AIR_DETAIL, ALERT_DETAIL, HEATER_DETAIL, INFO, SETTINGS, DEVICES, ECOFLOW, PAGES };
static int list_offset, last_battery, refreshing;
static int wifi_online, connecting;
static int initial_battery;
static time_t session_start;
static unsigned wifi_attempts;
static unsigned last_fresh, waiting;
static double connect_until;
static Layout home;
/* The 5.19 SDK exports these calls. Older firmware can lack some of them. */
#if defined(__linux__) && !defined(PD_SIMULATOR)
#pragma weak GetFrontlightState
#pragma weak GetFrontlightEnabled
#pragma weak SetFrontlightEnabled
#pragma weak SetFrontlightState
#pragma weak IsCharging
#endif
enum { OPTIONS_MENU, WIDGET_OPTIONS, LIGHT_OPTIONS, SAVER_OPTIONS, QUIET_OPTIONS,
       ROTATE_OPTIONS, SOURCE_OPTIONS, RESET_OPTIONS };
/* InkView IDs are not in clockwise order. Preserve existing saved IDs. */
static const int rotation_ids[]={0,2,3,1};
static const char *angles[]={"0°","90°","180°","270°"};
static int rotation_index(void) {
    for (int i=0;i<4;i++) if (rotation_ids[i]==config.prefs.orientation) return i;
    return 0;
}
static int display_options,quiet;
static void manual_read(unsigned mask,unsigned tapo_mask,int eco);
static int quiet_notice(void) {
    if (!pd_quiet_at(&config.prefs,wall_now())) return 0;
    char message[196]; int end=config.prefs.quiet_end;
    snprintf(message,sizeof(message),"Пауза до %02d:%02d. Для разової перевірки натисніть «Оновити». Керування на паузі.",end/60,end%60);
    Message(ICON_INFORMATION,"PocketDash",message,3500);
    return 1;
}
/* 'window' tracks the schedule, independently of the actual switch.
   A manual choice holds until the next change between day and night. */
static struct { int owned, saved_on, saved_level, window, on; } lamp;
static int dragging_light, preview_level;
static int light_api(void) {
#if defined(__linux__) && !defined(PD_SIMULATOR)
    return GetFrontlightState && GetFrontlightEnabled &&
           SetFrontlightState && SetFrontlightEnabled;
#else
    return 1;
#endif
}
/* The enable flag is not necessarily 1. A failed level query (including
   INT_MIN) does not mean the *setters* stopped working. Keep the last switch
   command for ambiguous replies, but honor a real system/Home switch-off. */
static int read_light(int *level_out) {
    if (!light_api()) return 0;
    int enabled=GetFrontlightEnabled(), level=GetFrontlightState();
    int usable=level>=PD_LIGHT_MIN && level<=PD_LIGHT_MAX;
    if (level_out) *level_out=usable ? level : -1;
    if (enabled<0 || (!enabled && (level< -1 || level>PD_LIGHT_MAX)))
        return lamp.owned ? lamp.on : (enabled<0 && usable);
    int on=enabled>0;
    /* A saved 0–2% on the 626 can leave the panel physically dark. */
    if (!lamp.owned && level>=0 && level<PD_LIGHT_MIN) on=0;
    if (lamp.owned) lamp.on=on;
    return on;
}
static int claim_light(void) {
    if (!light_api()) return 0;
    if (!lamp.owned) {
        lamp.saved_on=read_light(&lamp.saved_level);
        lamp.on=lamp.saved_on;
        lamp.window=-1;
        lamp.owned=1;
    }
    return 1;
}
/* Power changes and live brightness adjustments are separate operations. */
static void switch_light(int level) {
    lamp.on=level>0;
    SetFrontlightEnabled(lamp.on);
    if (lamp.on) SetFrontlightState(level);
}
static void release_light(void) {
    dragging_light=0;
    if (!lamp.owned) return;
    if (lamp.saved_on) {
        SetFrontlightEnabled(1);
        if (lamp.saved_level>=PD_LIGHT_MIN) SetFrontlightState(lamp.saved_level);
    } else {
        if (lamp.saved_level>=PD_LIGHT_MIN && GetFrontlightState()!=lamp.saved_level)
            SetFrontlightState(lamp.saved_level);
        if (lamp.on || read_light(NULL)) SetFrontlightEnabled(0);
    }
    lamp.owned=0;
}
static int brightness(void) {
    return dragging_light ? preview_level : config.prefs.brightness;
}
static void sync_light(time_t wall) {
    if (!active || !config.prefs.light_auto) return;
    struct tm tm;
    if (!localtime_r(&wall,&tm)) return;
    int target=pd_light_target(&config.prefs,tm.tm_hour*60+tm.tm_min);
    if (target<0 || (lamp.owned && lamp.window==(target>0))) return;
    if (!claim_light()) return;
    if (target) switch_light(brightness());
    else if (lamp.on || read_light(NULL)) switch_light(0);
    lamp.window=target>0;
}
/* Only compare samples from one continuous period on battery power. */
static struct { int initial, last, charging; double since; } drain;
static double meter_time(void) {
#ifdef PD_SIMULATOR
    return (double)pd_sim_time();
#else
    return pd_monotonic();
#endif
}
static void sample_power(void) {
    int level=GetBatteryPower(), charging;
#if defined(__linux__) && !defined(PD_SIMULATOR)
    charging=IsCharging ? IsCharging() : -1;
#else
    charging=IsCharging();
#endif
    double now=meter_time();
    if (charging || level<0 || level>100) {
        drain.since=0;
        drain.charging=charging?charging:-1;
        return;
    }
    if (!drain.since || now<drain.since || level>drain.last) {
        drain.since=now;
        drain.initial=level;
    }
    drain.last=level;
    drain.charging=0;
}
static void drain_label(char out[128]) {
    double elapsed=meter_time()-drain.since;
    if (drain.charging>0) strcpy(out,"Заряджання · вимірювання призупинено");
    else if (drain.charging<0 || !drain.since) strcpy(out,"Немає даних про розряд");
    else if (elapsed<1800) snprintf(out,128,"Середній розряд · вимірювання %d з 30 хв",(int)(elapsed/60));
    else snprintf(out,128,"Середній розряд   %.2f в.п./год   ·   за %d год %02d хв",
                  3600.0*(drain.initial-drain.last)/elapsed,(int)(elapsed/3600),(int)(elapsed/60)%60);
}

static int visible(int id) { return (pd_enabled(&config.prefs) & PD_BIT(id))!=0; }
static int page_visible(int p) {
    if (p==FORECAST) return visible(PD_WEATHER);
    if (p==RATES) return visible(PD_BANK);
    if (p==PLAN) return visible(PD_OUTAGES);
    if (p==AIR_DETAIL) return visible(PD_AIR);
    if (p==ALERT_DETAIL) return visible(PD_ALERT);
    if (p==HEATER_DETAIL) return visible(PD_HEATER);
    return 1;
}
static void split_air_row(void) {
    if (!visible(PD_HEATER)) return;
    home.heater=home.air;
    if (visible(PD_AIR)) {
        int width=layout==&portrait ? 299 : 358;
        home.air.w-=width+10;
        home.heater.x+=home.air.w+10;
        home.heater.w=width;
    } else home.air=(Box){0};
}
static void reflow(void) {
    /* Compact the stack when widgets are hidden. Keep detail pages full size. */
    Box area=detail_box();
    int w=visible(PD_WEATHER), r=visible(PD_BANK), a=visible(PD_AIR)||visible(PD_HEATER), o=visible(PD_OUTAGES);
    int pair=layout==&landscape && w && r;
    int rows=w+r+a+o-pair;
    home=*layout;
    if (w && r && a && o) { split_air_row(); return; }
    if (!w) home.weather=(Box){0};
    if (!r) home.rates=(Box){0};
    if (!a) home.air=(Box){0};
    if (!o) home.outage=(Box){0};
    if (!rows) return;
    if (!pair) {
        if (w) home.weather.w=area.w;
        if (r) home.rates.w=area.w;
        home.rates.x=area.x;
    }
    int used=home.weather.h+(pair?0:home.rates.h)+home.air.h+home.outage.h;
    int gap=(area.h-used)/(rows+1);
    int y=area.y+gap;
    if (w) { home.weather.y=y; y+=home.weather.h+gap; }
    if (pair) home.rates.y=home.weather.y;
    if (a) { home.air.y=y; y+=home.air.h+gap; }
    if (r && !pair) { home.rates.y=y; y+=home.rates.h+gap; }
    if (o) home.outage.y=y;
    split_air_row();
}
static void period_text(char out[40], int id) {
    const Preferences *p=&config.prefs;
    if (id==PD_NBU || id==PD_BANK) strcpy(out,p->manual_rates?"Вручну":"Щодня");
    else if (id==PD_ALERT) strcpy(out,"Вручну");
    else snprintf(out,40,"%d хв",pd_period(id,p)/60);
}
static void stamp(time_t instant, const char *fmt, char out[32]) {
    struct tm tm;
    if (!instant || !localtime_r(&instant, &tm) || !strftime(out, 32, fmt, &tm)) strcpy(out, "—");
}
static int fresh(const State *s, int id, double mono) {
    const Freshness *f = &s->sources[id];
    time_t wall = wall_now();
    int period = pd_period(id, &config.prefs);
    if (!visible(id)) return 0;
    if (id == PD_ALERT) return pd_effective_alert(s, mono, wall) != '?';
    if (!f->valid || f->failed || wall < f->fetched) return 0;
    if (id == PD_NBU || id == PD_BANK) return pd_same_day(wall, f->fetched);
    if (id==PD_HEATER) {
        int limit=(page==HEATER_DETAIL ? 60*PD_DETAIL_MINUTES : period)+300;
        return s->heater.connected && difftime(wall,f->fetched)<=limit && pd_is_fresh(f,mono,limit);
    }
    if (difftime(wall, f->fetched) > period + 300 ||
        (f->checked_mono && !pd_is_fresh(f, mono, period + 300))) return 0;
    /* The 30-minute source limit is checked at download. Once accepted,
       use the reader's refresh interval above, including transfer grace. */
    if (id==PD_OUTAGES) return s->address_verified && s->outages.published>0 &&
        difftime(s->outages.published,wall)<=300;
    time_t obs = id == PD_AIR ? s->air.observed : s->weather.observed;
    return difftime(wall, obs) <= period + 3600 && difftime(obs, wall) <= 300;
}
static unsigned freshness(const State *s, double mono) {
    unsigned mask = 0; int id;
    for (id = 0; id < PD_PROVIDERS; id++) if (fresh(s, id, mono)) mask |= PD_BIT(id);
    return mask;
}
static void center(Box b, int font, int color, const char *label) {
    SetFont(fonts[font], ink(color));
    DrawTextRect(sx(b.x), sy(b.y), sx(b.w), sy(b.h), label, ALIGN_CENTER | VALIGN_MIDDLE);
}
/* Drawing and hit testing must use the same rectangle in both orientations. */
static Box alert_badge(void) {
    Box b=layout->header;
    int w=layout==&portrait ? 304 : 380;
    return (Box){b.x+b.w-w-6, b.y+6, w, b.h-12};
}
static Box clock_box(void) {
    Box b=layout->header;
    int sep=layout==&portrait ? 193 : 245;
    return (Box){b.x+1,b.y+1,sep-2,b.h-2};
}
static void draw_clock(time_t wall) {
    Box box=clock_box(); char label[32];
    stamp(wall,"%H:%M",label);
    fill(box.x,box.y,box.w,box.h,WHITE);
    center(box,layout==&portrait?5:4,BLACK,label);
}
static Box alert_refresh(void) {
    Box a=alert_badge();
    int w=layout==&portrait ? 105 : 118;
    return (Box){a.x+a.w-w-6,a.y+10,w,a.h-20};
}
static void draw_badge(const State *s,double mono,time_t wall) {
    Box a=alert_badge(), action=alert_refresh();
    fill(a.x,a.y,a.w,a.h,WHITE);
    if (!visible(PD_ALERT)) {
        center(a,1,BLACK,"Перевірку тривог вимкнено");
        return;
    }
    char status=pd_effective_alert(s,mono,wall);
    int busy=s->alert_busy;
    int old=status=='?' && s->sources[PD_ALERT].valid;
    char check[32], line2[96], region[128];
    stamp(s->alert_cached_at,pd_same_day(wall,s->alert_cached_at)?"%H:%M":"%d.%m %H:%M",check);
    const char *title=status=='A'?"ТРИВОГА":status=='N'?"Без тривоги":
        old?"Застаріло":"Тривоги";
    if (s->sources[PD_ALERT].failed) strcpy(line2,"Помилка оновлення");
    else if (s->alert_cached_at) snprintf(line2,sizeof(line2),"Стан на %s",check);
    else strcpy(line2,busy?"Запит даних…":"Немає даних");
    snprintf(region,sizeof(region),"%s  ›",config.alert_region);
    int w=action.x-a.x-6, color=status=='A'?WHITE:BLACK;
    if (status=='A') fill(a.x,a.y,w,a.h,BLACK);
    rect(a.x,a.y,a.w,a.h);
    center((Box){a.x,a.y+3,w,22},0,color,region);
    center((Box){a.x,a.y+(a.h-33)/2,w,33},2,color,title);
    center((Box){a.x,a.y+a.h-26,w,22},0,color,line2);
    button(action,busy?"Запит…":"Оновити",0);
}
static void header(const State *s,double mono,time_t wall) {
    Box b=layout->header, banner=alert_badge();
    struct tm tm;
    int sep=b.x+clock_box().w+2, date=sep+16;
    localtime_r(&wall,&tm);
    fill(b.x,b.y,b.w,b.h,WHITE); rect(b.x,b.y,b.w,b.h);
    draw_clock(wall);
    line(sep,b.y+12,sep,b.y+b.h-12);
    text(date,b.y+10,banner.x-date-4,36,2,BLACK,"%s",days[tm.tm_wday]);
    text(date,b.y+48,banner.x-date-4,32,1,BLACK,"%d %s %d",tm.tm_mday,months[tm.tm_mon],tm.tm_year+1900);
    draw_badge(s,mono,wall);
}
/* Opaque strokes keep symbols legible on a four-bit E Ink panel. */
static void disk(int x, int y, int r, int color) {
    int j, i = r;
    for (j = 0; j <= r; j++) {
        while (i*i + j*j > r*r) i--;
        fill(x - i, y + j, 2*i+1, 1, color);
        if (j) fill(x - i, y - j, 2*i+1, 1, color);
    }
}
static void sky(int x, int y, int code, int night, int k) {
    int i;
    if (code < 3) {
        int a = x + (code ? 6*k : 0), b = y - (code ? 6*k : 0);
        disk(a,b,6*k,BLACK);
        if (night) disk(a+3*k,b-3*k,5*k,WHITE);
        else {
            disk(a,b,4*k,WHITE);
            for (i = -1; i <= 1; i += 2) {
                fill(a-k,b+i*10*k-2*k,2*k,4*k,BLACK);
                fill(a+i*10*k-2*k,b-k,4*k,2*k,BLACK);
                int j; for (j = -1; j <= 1; j += 2) {
                    line(a+i*6*k,b+j*6*k,a+i*8*k,b+j*8*k);
                    line(a+i*6*k+1,b+j*6*k,a+i*8*k+1,b+j*8*k);
                }
            }
        }
        if (!code) return;
    }
    int base = y + (code < 4 ? 5 : 0)*k;
    for (i=0;i<2;i++) {
        int ink = i ? WHITE : BLACK, d = 2*i*k;
        disk(x-8*k,base-2*k,5*k-d,ink); disk(x,base-5*k,8*k-d,ink);
        disk(x+8*k,base-2*k,5*k-d,ink);
        fill(x-8*k,base-4*k,16*k,7*k-d,ink);
    }
    if (code == 45 || code == 48) {
        fill(x-11*k,y+6*k,22*k,2*k,BLACK); fill(x-8*k,y+10*k,16*k,2*k,BLACK);
    } else if (code >= 95) {
        line(x+3*k,y+4*k,x-4*k,y+9*k); fill(x-4*k,y+9*k,8*k,2*k,BLACK); line(x+3*k,y+10*k,x-4*k,y+15*k);
    } else if (code >= 51) for (i=-1;i<=1;i++) {
        int a = x + i*8*k;
        if ((code>=71 && code<=77) || code>=85) {
            fill(a-k,y+6*k,2*k,6*k,BLACK); fill(a-3*k,y+8*k,6*k,2*k,BLACK);
        } else {
            line(a+k,y+6*k,a-2*k,y+11*k); line(a+k+1,y+6*k,a-2*k+1,y+11*k);
        }
    }
}
static const Forecast *daily(const Weather *w, time_t t) {
    int i;
    for (i=0;i<w->count;i++) if (pd_same_day(w->days[i].at,t)) return &w->days[i];
    return NULL;
}
static int night_at(const Weather *w,time_t t) {
    const Forecast *d = daily(w,t);
    return d && d->rise && d->set && (t < d->rise || t >= d->set);
}
static void hourly(const Weather *w, Box b, int count) {
    int n = 0, i; char str[32]; time_t wall = wall_now();
    line(b.x,b.y,b.x+b.w,b.y);
    for (i=0; i<w->hourly && n<count; i++) {
        const Hour *h = &w->hours[i];
        if (h->at <= wall || h->at > wall+12*3600) continue;
        if (count == 6 && (h->at-wall-1)/3600 % 2) continue;
        int col=b.w/count, x=b.x+n*col;
        if (n) line(x,b.y+6,x,b.y+b.h-5);
        stamp(h->at,"%H:%M",str);
        center((Box){x,b.y+4,col,22},0,BLACK,str);
        sky(x+col/2,b.y+43,h->code,night_at(w,h->at),1);
        snprintf(str,sizeof(str),"%.0f°",h->temp);
        center((Box){x,b.y+61,col,27},6,BLACK,str);
        if (h->rain >= 0) {
            snprintf(str,sizeof(str),"%d%%",h->rain);
            center((Box){x,b.y+90,col,22},0,BLACK,str);
        }
        n++;
    }
    if (!n) center(b,1,BLACK,"Погодинний прогноз недоступний");
}
static void weather_panel(const State *s, double mono, int expanded) {
    const Weather *w=&s->weather;
    Box b=expanded ? detail_box() : home.weather;
    char title[160], at[32], rise[32], set[32], temp[32], stats[96]="";
    int x=b.x+12, y=b.y+34, i;
    stamp(w->observed,"%H:%M",at);
    snprintf(title,sizeof(title),"ПОГОДА   /   %s     %s   %s",config.city,at,
             !s->sources[PD_WEATHER].valid ? "" : fresh(s,PD_WEATHER,mono) ? "" : "ЗАСТАРІЛО");
    panel(b,title);
    if (!s->sources[PD_WEATHER].valid) { center((Box){b.x,y,b.w,b.h-34},1,BLACK,"Прогноз поки недоступний"); return; }
    const Forecast *d=daily(w,wall_now());
    stamp(d?d->rise:0,"%H:%M",rise); stamp(d?d->set:0,"%H:%M",set);
    sky(x+42,y+52,w->code,night_at(w,w->observed),3);
    snprintf(temp,sizeof(temp),"%.0f°",w->temp);
    center((Box){x+86,y+8,129,86},5,BLACK,temp);
    text(x+218,y+4,b.w-240,32,2,BLACK,"%s",pd_weather_name(w->code));
    text(x+218,y+42,b.w-240,28,1,BLACK,"Відчувається %.0f°  ·  %.1f м/с",w->feels,w->wind);
    if (d) text(x+218,y+76,b.w-240,25,0,BLACK,"Мін. %.0f°    Макс. %.0f°    Опади %.0f%%",d->low,d->high,d->rain);
    if (expanded) {
        if (w->humidity >= 0 && w->pressure >= 0)
            snprintf(stats,sizeof(stats),"Вологість %.0f%%     Тиск %.0f гПа",w->humidity,w->pressure);
        text(x,y+109,b.w-24,30,1,BLACK,"Схід %s     Захід %s       %s",rise,set,stats);
    }
    hourly(w,(Box){x,y+(expanded?145:110),b.w-24,116},expanded?12:6);
    if (expanded) {
        int top=y+266, row=(b.h-305)/5;
        for (i=0;i<w->count;i++) {
            const Forecast *f=&w->days[i];
            struct tm local; localtime_r(&f->at,&local); int yy=top+row*i, mid=yy+row/2;
            line(x,yy,b.x+b.w-12,yy);
            text(x,mid-14,130,32,1,BLACK,"%s  %02d.%02d",short_days[local.tm_wday],local.tm_mday,local.tm_mon+1);
            sky(x+144,mid,f->code,0,1);
            text(x+176,mid-14,229,32,1,BLACK,"%s",pd_weather_name(f->code));
            text(x+b.w*56/100,mid-14,150,36,6,BLACK,"%.0f° / %.0f°",f->low,f->high);
            text(x+b.w-166,mid-14,145,32,1,BLACK,"Опади %.0f%%",f->rain);
        }
    }
}
static void air_panel(const State *s,double mono) {
    Box b=home.air; const Air *a=&s->air;
    int w=b.w>740 ? 176 : b.w<500 ? 95 : 118;
    fill(b.x,b.y,b.w,b.h,WHITE); rect(b.x,b.y,b.w,b.h); fill(b.x,b.y,w,b.h,BLACK);
    center((Box){b.x,b.y,w,b.h},0,WHITE,w>130?"ЯКІСТЬ ПОВІТРЯ":"ПОВІТРЯ");
    if (!s->sources[PD_AIR].valid) {
        center((Box){b.x+w,b.y,b.w-w,b.h},1,BLACK,"Немає даних про якість повітря"); return;
    }
    int x=b.x+w+16;
    if (b.w<700) {
        text(x,b.y+3,b.w-w-20,29,1,BLACK,"AQI %.0f   %s",a->aqi,
             fresh(s,PD_AIR,mono)?pd_air_label(a->aqi):"Застаріло");
        text(x,b.y+32,b.w-w-20,24,0,BLACK,"PM2.5  %.1f    PM10  %.1f  мкг/м³",a->pm25,a->pm10);
        return;
    }
    text(x,b.y+12,b.w-w-20,35,6,BLACK,"AQI %.0f   %s",a->aqi,
        fresh(s,PD_AIR,mono)?pd_air_label(a->aqi):"Застаріло");
    text(x+(w>130?310:253),b.y+16,b.w-w-(w>130?330:274),30,1,BLACK,
        "PM2.5  %.1f     PM10  %.1f  мкг/м³",a->pm25,a->pm10);
}

static int chart_days=7, chart_pick=-1;
static int rate_row(void) { return layout==&portrait ? 67 : 50; }
static Box chart_area(void) {
    Box b=detail_box();
    int y=b.y+65+2*rate_row()+64;
    return (Box){b.x+12,y,b.w-24,b.y+b.h-y-12};
}
static Box range_button(int duration) {
    Box a=chart_area();
    return (Box){a.x+a.w-(duration==7?236:114),a.y+4,114,47};
}
static Box chart_box(int c) {
    Box a=chart_area();
    a.y+=62; a.h-=62;
    if (layout==&landscape) {
        a.w=(a.w-12)/2; a.x+=c*(a.w+12);
    } else {
        a.h=(a.h-12)/2; a.y+=c*(a.h+12);
    }
    return a;
}
static Box plot_box(Box b) { return (Box){b.x+88,b.y+68,b.w-120,b.h-108}; }
static void chart(const RateHistory *h,int c) {
    Box b=chart_box(c), g=plot_box(b);
    const double *v=h->value[c];
    int start=PD_DAYS-chart_days, end=PD_DAYS-1;
    int pick=chart_pick<0 ? end : chart_pick, count=0;
    double lo=0,hi=0;
    char value[40],change[40],label[24];
    for (int i=start;i<=end;i++) if (v[i]>0) {
        if (!count || lo>v[i]) lo=v[i];
        if (!count || hi<v[i]) hi=v[i];
        count++;
    }
    rect(b.x,b.y,b.w,b.h);
    fill(b.x+1,b.y+1,80,45,BLACK);
    center((Box){b.x+1,b.y+1,80,45},6,WHITE,c?"EUR":"USD");
    if (v[pick]>0) snprintf(value,sizeof(value),"%.4f",v[pick]);
    else strcpy(value,"—");
    if (v[pick] && v[start] && pick!=start) snprintf(change,sizeof(change),"%+.4f",v[pick]-v[start]);
    else strcpy(change,"");
    text(b.x+95,b.y+7,154,36,2,BLACK,"%s",value);
    text(b.x+245,b.y+12,b.w-327,30,1,BLACK,"%s",change);
    text(b.x+b.w-72,b.y+13,68,30,1,BLACK,"%.5s",h->dates[pick]);
    line(b.x+1,b.y+46,b.x+b.w-2,b.y+46);
    if (!count) {
        center((Box){b.x+4,b.y+52,b.w-8,b.h-56},1,BLACK,"Немає історії · натисніть «Оновити»");
        return;
    }
    if (hi-lo<0.0001) { lo-=0.01; hi+=0.01; }
    for (int i=0;i<3;i++) {
        int y=g.y+i*g.h/2;
        text(b.x+9,y-10,78,23,0,BLACK,"%.4f",hi-i*(hi-lo)/2);
        for (int x=g.x;x<g.x+g.w;x+=9) fill(x,y,3,1,BLACK);
        int j=i==0?start:i==2?end:start+(chart_days-1)/2;
        int xx=g.x+(j-start)*g.w/(chart_days-1);
        snprintf(label,sizeof(label),"%.5s",h->dates[j]);
        center((Box){xx-32,g.y+g.h+9,64,24},0,BLACK,label);
    }
    int px=0,py=0;
    for (int i=start;i<=end;i++) {
        int x=g.x+(i-start)*g.w/(chart_days-1);
        if (i==pick && chart_pick>=0)
            for (int y=g.y-5;y<=g.y+g.h+5;y+=6) fill(x,y,1,3,BLACK);
        if (!v[i]) { px=0; continue; }
        int y=g.y+(int)((hi-v[i])*g.h/(hi-lo)+0.5);
        if (px) { line(px,py,x,y); line(px,py+1,x,y+1); }
        int r=i==pick?5:chart_days==7?3:2;
        fill(x-r,y-r,2*r+1,2*r+1,BLACK);
        if (i==pick) fill(x-2,y-2,5,5,WHITE);
        px=x; py=y;
    }
    if (count<chart_days)
        text(g.x+g.w-96,b.y+48,120,19,0,BLACK,"Дані %d/%d",count,chart_days);
}
static void charts(const State *s) {
    Box a=chart_area();
    RateHistory h=s->history;
    pd_history_align(&h,wall_now());
    pd_history_current(&h,&s->rates);
    fill(a.x,a.y,a.w,a.h,WHITE);
    text(a.x+2,a.y+14,a.w-244,34,6,BLACK,"Історія НБУ   ·   %.5s – %.5s",h.dates[PD_DAYS-chart_days],h.dates[PD_DAYS-1]);
    button(range_button(7),"7 днів",chart_days==7);
    button(range_button(30),"30 днів",chart_days==30);
    chart(&h,0); chart(&h,1);
}
static int chart_tap(int x,int y) {
    if (contains(range_button(chart_days),x,y) && chart_pick<0) return 1;
    if (contains(range_button(7),x,y) || contains(range_button(30),x,y)) {
        chart_days=contains(range_button(7),x,y)?7:30;
        chart_pick=-1;
    } else {
        int c=contains(chart_box(0),x,y)?0:contains(chart_box(1),x,y)?1:-1;
        if (c<0) return 0;
        Box g=plot_box(chart_box(c));
        int dx=x<g.x?0:x>g.x+g.w?g.w:x-g.x;
        int index=PD_DAYS-chart_days+(dx*(chart_days-1)+g.w/2)/g.w;
        chart_pick=chart_pick==index?-1:index;
    }
    charts(&shown); update(chart_area()); return 1;
}
static void rates_panel(const State *s,double mono,int expanded) {
    Box b=expanded ? detail_box() : home.rates;
    int x=b.x+12, wide=b.w>500, col=(b.w-24)/4, row=expanded?rate_row():wide?59:76;
    int i; char date[32], prior[32], rate[40], bank[32];
    const Rates *r=&s->rates;
    stamp(s->sources[PD_BANK].fetched,"%d.%m %H:%M",bank);
    stamp(s->sources[PD_NBU].fetched,"%d.%m %H:%M",date);
    stamp(s->prior_at,"%d.%m",prior);
    panel(b,expanded && config.prefs.manual_rates?"КУРС ВАЛЮТ   /   ГРН     ·     РУЧНЕ ОНОВЛЕННЯ":"КУРС ВАЛЮТ   /   ГРН");
    const char *labels[]={"Валюта","Купівля","Продаж","НБУ"};
    for (i=0;i<4;i++) center((Box){x+i*col,b.y+33,col,28},0,BLACK,labels[i]);
    for (i=0;i<2;i++) {
        int y=b.y+65+i*row,j;
        line(x,y,x+4*col,y);
        for (j=0;j<4;j++) {
            if (!j) strcpy(rate,i?"EUR":"USD");
            else if (!s->sources[j==3?PD_NBU:PD_BANK].valid) strcpy(rate,"—");
            else snprintf(rate,sizeof(rate),j==3 && wide ? "%.4f":"%.2f",
                          j==3?r->official[i]:j==1?r->buy[i]:r->sell[i]);
            center((Box){x+col*j,y+4,col,row-10},j==3 ? (wide?2:6) : wide?3:2,BLACK,rate);
        }
    }
    int y=b.y+65+2*row;
    line(x,y,x+4*col,y);
    int stale=!fresh(s,PD_NBU,mono)||!fresh(s,PD_BANK,mono);
    if (!expanded) {
        text(x,y+6,b.w-22,28,0,BLACK,"%s",stale ? "Неповні або застарілі дані" : "ПриватБанк  ·  готівка        НБУ  ·  офіційний");
        return;
    }
    text(x,y+6,b.w-24,26,0,BLACK,"ПриватБанк  %s   ·   НБУ  %s   ·   %s",bank,date,
         stale?"Застарілі дані":r->date[0]);
    if (s->prior_at && s->prior_at<s->sources[PD_NBU].fetched && !pd_same_day(s->prior_at,s->sources[PD_NBU].fetched))
        text(x,y+32,b.w-24,26,0,BLACK,"Зміна НБУ від %s     USD  %+.4f     EUR  %+.4f",prior,
             r->official[0]-s->prior[0],r->official[1]-s->prior[1]);
    else text(x,y+32,b.w-24,26,0,BLACK,"Торкніться графіка, щоб побачити курс на обрану дату.");
    charts(s);
}
static const OutageDay *selected_day(const State *state, char date[11],time_t wall) {
    struct tm local; int i;
    localtime_r(&wall, &local); local.tm_mday += tomorrow; local.tm_hour = 12; local.tm_isdst = -1; mktime(&local);
    strftime(date, 11, "%Y-%m-%d", &local);
    /* A trusted row can still be shown as a dated plan if a later
       refresh is overdue. Never move it to a different date or address. */
    const Freshness *f=&state->sources[PD_OUTAGES];
    if (!f->valid || !state->address_verified || f->fetched>wall ||
        !state->outages.published || difftime(state->outages.published,wall)>300) return NULL;
    for (i = 0; i < 2; i++) if (!strcmp(state->outages.days[i].date, date)) return &state->outages.days[i];
    return NULL;
}

static Box plan_box(void) { return page == PLAN ? detail_box() : home.outage; }
static Box day_button(int day) {
    Box b=plan_box();
    return (Box){b.x+b.w-236+day*112,b.y+36,108,46};
}
static const char *slot_name(SlotKind kind) {
    if (kind==SLOT_OFF) return "Відключення";
    if (kind==SLOT_POSSIBLE) return "Можливе відключення";
    return "Без планового відключення";
}
/* Clip each stripe to [left,right) without changing its phase when restoring
   the narrow strip underneath the old time marker. */
static void hatch(int x,int y,int w,int h,int left,int right) {
    for (int j=1-h;j<w;j+=7) {
        int from=left-x-j, to=right-1-x-j;
        if (from<0) from=0;
        if (to>=h) to=h-1;
        if (from<=to) line(x+j+from,y+h-1-from,x+j+to,y+h-1-to);
    }
}
static int timeline_x(Box g,int minute) { return g.x+minute*g.w/1440; }
static void timeline_strip(Box g,const OutageDay *day,int left,int right) {
    fill(left,g.y,right-left,g.h,WHITE);
    if (left<g.x) left=g.x;
    if (right>g.x+g.w) right=g.x+g.w;
    for (int i=0;i<day->count;i++) {
        Slot t=day->slots[i];
        int x=timeline_x(g,t.start), end=timeline_x(g,t.end);
        int a=x>left?x:left, b=end<right?end:right;
        if (a>=b) continue;
        if (t.kind==SLOT_OFF) fill(a,g.y,b-a,g.h,BLACK);
        if (t.kind==SLOT_POSSIBLE) hatch(x,g.y,end-x,g.h,a,b);
    }
    fill(left,g.y,right-left,1,BLACK);
    fill(left,g.y+g.h-1,right-left,1,BLACK);
    if (right==g.x+g.w) fill(right-1,g.y,1,g.h,BLACK);
    for (int i=0;i<24;i++) {
        int x=timeline_x(g,i*60);
        if (x>=left && x<right) fill(x,g.y,1,g.h,BLACK);
        if (x+1>=left && x+1<right && pd_slot_at(day,i*60)==SLOT_OFF)
            fill(x+1,g.y+3,1,g.h-6,WHITE);
    }
}
static void draw_marker(Box g,int x) {
    for (int i=0;i<10;i++) fill(x-9+i,g.y-11+i,19-2*i,1,BLACK);
    fill(x-2,g.y,5,g.h,WHITE);
    fill(x-1,g.y,3,g.h,BLACK);
}
static void move_marker(Box g,const OutageDay *day,int previous,int minute) {
    int old=timeline_x(g,previous), x=timeline_x(g,minute);
    if (old==x) return;
    fill(old-9,g.y-11,19,10,WHITE);
    timeline_strip(g,day,old-2,old+3);
    draw_marker(g,x);
    int lo=old<x?old:x, hi=old>x?old:x;
    if (hi-lo<=19) update((Box){lo-9,g.y-11,19+hi-lo,g.h+11});
    else {
        /* After a time jump leave the intervening part of the chart alone. */
        update((Box){old-9,g.y-11,19,g.h+11});
        update((Box){x-9,g.y-11,19,g.h+11});
    }
}
static void outage_message(Box b,const State *s,const OutageDay *day,int live,
                           time_t wall,struct tm tm,int partial) {
    static char displayed[160];
    char msg[160];
    int minute=tm.tm_hour*60+tm.tm_min;
    if (!live && day && day->count) {
        char checked[32];
        stamp(s->outages.mirror?s->outages.copy_at:s->sources[PD_OUTAGES].fetched,"%d.%m %H:%M",checked);
        snprintf(msg,sizeof(msg),"План застарів  ·  Стан на %s",checked);
    } else if (!live) snprintf(msg,sizeof(msg),"%s",s->sources[PD_OUTAGES].valid ? "Поточний план невідомий" : "Графік недоступний");
    else if (!day->count) snprintf(msg,sizeof(msg),"%s",!strcmp(day->status,"EmergencyShutdowns") ?
         "Екстрені відключення · графік не діє":"Графік ще не оприлюднено");
    else if (!strcmp(day->status,"NoOutages")) snprintf(msg,sizeof(msg),"Відключень не заплановано");
    else if (tomorrow) {
        int total=pd_total(day,SLOT_OFF);
        snprintf(msg,sizeof(msg),"За планом без світла  %d год %02d хв",total/60,total%60);
    }
    else {
        SlotKind next; int at=pd_boundary(day,minute,&next);
        const char *what=slot_name(pd_slot_at(day,minute));
        if (at<0) snprintf(msg,sizeof(msg),"%s до кінця доби",pd_slot_at(day,minute)==SLOT_ON_PLAN?"Без відключень":what);
        else {
            const char *action=next==SLOT_OFF?"Відключення":next==SLOT_POSSIBLE?"Можливе відкл.":
                    pd_slot_at(day,minute)==SLOT_OFF?"Увімкнення":"Кінець вікна";
            struct tm target=tm;
            target.tm_hour=at/60; target.tm_min=at%60; target.tm_isdst=-1;
            int left=(int)(difftime(mktime(&target),wall)/60);
            if (left<=0) left=at-minute;
            snprintf(msg,sizeof(msg),"%s о %02d:%02d  ·  через %d год %02d хв",action,at/60,at%60,left/60,left%60);
        }
    }
    if (partial && !strcmp(displayed,msg)) return;
    Box label={b.x+16,b.y+43,b.w-265,36};
    if (partial) fill(label.x,label.y,label.w,label.h,WHITE);
    text(label.x,label.y,label.w,label.h,b.w>800?2:1,BLACK,"%s",msg);
    strcpy(displayed,msg);
    if (partial) update(label);
}
static void interval_rows(Box b,Box graph,const OutageDay *day,int minute,int previous) {
    int rows=(b.h-300)/38;
    if (list_offset>=day->count) list_offset=0;
    for (int i=0;i<rows && i+list_offset<day->count;i++) {
        Slot t=day->slots[i+list_offset]; int y=b.y+251+38*i;
        int current=!tomorrow && t.start<=minute && minute<t.end;
        if (previous>=0 && current==(t.start<=previous && previous<t.end)) continue;
        fill(graph.x,y,graph.w,37,current?BLACK:WHITE);
        if (!current) fill(graph.x,y,graph.w,1,BLACK);
        text(graph.x+10,y+4,185,30,1,current?WHITE:BLACK,"%02d:%02d – %02d:%02d",t.start/60,t.start%60,t.end/60,t.end%60);
        text(graph.x+210,y+4,graph.w-220,30,1,current?WHITE:BLACK,"%s",slot_name(t.kind));
        if (previous>=0) update((Box){graph.x,y,graph.w,37});
    }
    if (previous<0 && day->count>rows)
        button((Box){graph.x,b.y+b.h-48,graph.w,42},"Наступні інтервали",0);
}
static Box timeline_box(Box b) { return (Box){b.x+16,b.y+119,b.w-32,34}; }
static void advance_outage(const State *s,time_t wall,int live) {
    char date[11];
    const OutageDay *day=selected_day(s,date,wall);
    if (!day || !day->count) return;
    Box b=plan_box(), graph=timeline_box(b);
    time_t old=last_minute*60;
    struct tm tm, prior;
    localtime_r(&wall,&tm); localtime_r(&old,&prior);
    int minute=tm.tm_hour*60+tm.tm_min, previous=prior.tm_hour*60+prior.tm_min;
    move_marker(graph,day,previous,minute);
    if (live) outage_message(b,s,day,1,wall,tm,1);
    if (page==PLAN) interval_rows(b,graph,day,minute,previous);
}
static void outage_panel(const State *s,double mono,time_t wall) {
    Box b=plan_box(), graph=timeline_box(b);
    struct tm tm; localtime_r(&wall,&tm);
    int minute=tm.tm_hour*60+tm.tm_min;
    char date[11],title[192],updated[32],summary[64];
    const OutageDay *day=selected_day(s,date,wall);
    int live=day && fresh(s,PD_OUTAGES,mono), known=day && day->count;
    int i, total=known?pd_total(day,SLOT_OFF):0;
    stamp(s->outages.published,"%d.%m %H:%M",updated);
    snprintf(title,sizeof(title),"ГРАФІК ВІДКЛЮЧЕНЬ    /    %s     ·     %s     ·     %s",
             s->address_verified?s->outage_group:"—",config.address,date);
    if ((known || live) && s->outages.mirror) {
        char stamp_copy[32]; stamp(s->outages.copy_at,"%H:%M",stamp_copy);
        snprintf(title,sizeof(title),"ГРАФІК ВІДКЛЮЧЕНЬ   /   %s   ·   %s   ·   %s   ·   КОПІЯ %s",
                 s->outage_group,config.address,date,stamp_copy);
    } else if (live && pd_same_day(wall,s->plan_changed_at)) {
        char change[32]; size_t len=strlen(title);
        stamp(s->plan_changed_at,"%H:%M",change);
        snprintf(title+len,sizeof(title)-len,"    ·    Зміна %s",change);
    }
    panel(b,title);
    button(day_button(0),"Сьогодні",!tomorrow); button(day_button(1),"Завтра",tomorrow);
    outage_message(b,s,day,live,wall,tm,0);
    if (known) {
        timeline_strip(graph,day,graph.x,graph.x+graph.w);
        for (i=0;i<24;i++)
            text(timeline_x(graph,i*60)-8,graph.y-34,graph.w/24,22,0,BLACK,"%02d",i);
        if (!tomorrow) draw_marker(graph,timeline_x(graph,minute));
        int y=b.y+172, x=graph.x;
        fill(x,y,18,18,BLACK); text(x+25,y-2,125,24,0,BLACK,"Відключення");
        hatch(x+150,y,18,18,x+150,x+168); rect(x+150,y,18,18); text(x+174,y-2,116,24,0,BLACK,"Можливо");
        rect(x+287,y,18,18); text(x+311,y-2,184,24,0,BLACK,"Без відключень");
        snprintf(summary,sizeof(summary),"За добу  %d год %02d хв",total/60,total%60);
        text(b.x+b.w-205,y-2,198,26,0,BLACK,"%s",summary);
    } else {
        rect(graph.x,b.y+100,graph.w,72);
        center((Box){graph.x,b.y+100,graph.w,72},1,BLACK,s->errors[PD_OUTAGES]==PD_ERR_DTEK_ACCESS?
            "ДТЕК вимагає перевірки у браузері":"Немає підтверджених даних для цієї дати");
    }
    if (page!=PLAN) return;
    if (known && !live)
        text(graph.x,b.y+209,graph.w,32,1,BLACK,"ДТЕК · План %s   ·   Можливі зміни. Натисніть «Оновити».",updated);
    else if (!live) text(graph.x,b.y+209,graph.w,32,1,BLACK,"ДТЕК   ·   Перевірте графік за адресою на сайті ДТЕК");
    else if (!tomorrow && s->outages.started && s->outages.estimate &&
             pd_same_day(wall,s->outages.started)) {
        char from[32],until[32];
        stamp(s->outages.started,"%H:%M",from); stamp(s->outages.estimate,"%H:%M",until);
        text(graph.x,b.y+209,graph.w,32,1,BLACK,"ДТЕК   ·   Початок %s   ·   Прогноз до %s   ·   План %s",from,until,updated);
    } else if (s->outages.mirror) {
        char at[32]; stamp(s->outages.copy_at,"%H:%M",at);
        text(graph.x,b.y+209,graph.w,32,1,BLACK,"ДТЕК · копія на %s   ·   План %s   ·   Можлива затримка",at,updated);
    } else text(graph.x,b.y+209,graph.w,32,1,BLACK,"ДТЕК · за адресою   ·   План %s   ·   Можливі зміни",updated);
    if (known) interval_rows(b,graph,day,minute,-1);
}
static void detail_row(Box b, int y, int h, const char *name, const char *value) {
    int mid=b.x+b.w/2;
    line(b.x+22,y,b.x+b.w-22,y);
    text(b.x+30,y+h/2-15,b.w/2-38,32,1,BLACK,"%s",name);
    text(mid,y+h/2-16,b.w/2-32,36,6,BLACK,"%s",value);
}
static void air_detail(const State *s, double now) {
    Box b=detail_box();
    const Freshness *f=&s->sources[PD_AIR];
    const Air *a=&s->air;
    char value[80], at[32], title[160];
    int live=fresh(s,PD_AIR,now);
    int top=b.y+38, split=b.w/3, row=(b.h-272)/4;
    snprintf(title,sizeof(title),"ЯКІСТЬ ПОВІТРЯ   /   %s   /   EU AQI",config.city);
    panel(b,title);
    if (!f->valid) {
        center((Box){b.x,top,b.w,b.h-112},2,BLACK,"Немає даних про якість повітря");
    } else {
        snprintf(value,sizeof(value),"%.0f",a->aqi);
        center((Box){b.x+6,top,split-12,102},4,BLACK,value);
        line(b.x+split,top+15,b.x+split,top+100);
        text(b.x+split+28,top+14,b.w-split-48,46,live?3:2,BLACK,"%s",
             live?pd_air_label(a->aqi):"ЗАСТАРІЛІ ДАНІ");
        text(b.x+split+28,top+68,b.w-split-48,32,1,BLACK,"Європейський індекс якості повітря");
        top+=126;
        snprintf(value,sizeof(value),"%.1f мкг/м³",a->pm25);
        detail_row(b,top,row,"Частинки PM2.5",value);
        snprintf(value,sizeof(value),"%.1f мкг/м³",a->pm10);
        detail_row(b,top+row,row,"Частинки PM10",value);
        stamp(a->observed,"%d.%m.%Y    %H:%M",at);
        detail_row(b,top+row*2,row,"Час оцінки",at);
        stamp(f->fetched,"%d.%m.%Y    %H:%M",at);
        detail_row(b,top+row*3,row,"Отримано",at);
    }
    line(b.x+22,b.y+b.h-99,b.x+b.w-22,b.y+b.h-99);
    center((Box){b.x+12,b.y+b.h-88,b.w-24,36},1,BLACK,"Модельна оцінка для міста");
    center((Box){b.x+12,b.y+b.h-46,b.w-24,30},0,BLACK,"Open-Meteo   ·   CAMS ENSEMBLE");
}
/* The national image is fetched only alongside the manual regional check.
   It is an independent provider image, never evidence of the local status. */
static void map_panel(const State *s,Box b,int old) {
    int w=sx(b.w),h=sy(b.h),ok=0;
    if (s->map_id && w>0 && w<=PD_MAP_W && h>0 && h<=PD_MAP_H) {
        ibitmap *bm=calloc(1,sizeof(*bm)+(size_t)w*h);
        if (bm) {
            bm->width=w; bm->height=h; bm->scanline=w; bm->depth=8;
            ok=pd_network_map(s->map_id,bm->data,w,h,config.prefs.night);
            if (ok) DrawBitmap(sx(b.x),sy(b.y),bm);
            free(bm);
        }
    }
    if (!ok) {
        center((Box){b.x,b.y+b.h/2-46,b.w,40},2,BLACK,
               s->alert_busy?"Завантаження мапи…":s->map_error?"Мапа недоступна":"Мапа тривог");
        center((Box){b.x,b.y+b.h/2,b.w,36},1,BLACK,
               s->alert_busy?"Ubilling":"Натисніть «Оновити» вгорі");
        return;
    }
    int y=b.y+b.h+14;
    int x=b.x+6;
    rect(x,y,32,16);
    for (int d=0;d<24;d+=8)
        for (int k=0;k<4;k++) line(x+d+k+12,y+1,x+d+k,y+14);
    text(x+45,y-4,b.w-45,26,1,BLACK,old?"Тривога на час знімка   ·   Дані застаріли":"Тривога на час знімка   ·   Ubilling");
}
static void alert_detail(const State *s,double now) {
    Box b=detail_box();
    time_t wall=wall_now();
    const Freshness *f=&s->sources[PD_ALERT];
    char status=pd_effective_alert(s,now,wall);
    int old=f->valid && status=='?', vertical=layout==&portrait;
    char title[160], at[32], duration[64]="—", cached[32], received[32];
    snprintf(title,sizeof(title),"МАПА ТРИВОГ    /    УКРАЇНА    ·    Ubilling%s",old?"    /    ЗАСТАРІЛИЙ ЗНІМОК":"");
    panel(b,title);
    Box map=vertical ? (Box){b.x+42,b.y+45,650,436} : (Box){b.x+15,b.y+53,610,409};
    map_panel(s,map,old);
    Box info=vertical ? (Box){b.x+16,b.y+531,b.w-32,256} : (Box){b.x+660,b.y+46,322,484};
    if (vertical) line(info.x,info.y,info.x+info.w,info.y);
    else line(info.x-19,info.y,info.x-19,info.y+info.h);
    center((Box){info.x,info.y+5,info.w,27},1,BLACK,config.alert_region);
    const char *summary=status=='A'?"ПОВІТРЯНА ТРИВОГА":status=='N'?"Тривогу не зафіксовано":"СТАТУС НЕВІДОМИЙ";
    center((Box){info.x,info.y+34,info.w,38},status=='N'?6:2,BLACK,summary);
    const char *note=f->failed?"Помилка оновлення":old?"Дані застаріли · оновіть вручну":
        s->alert_busy?"Оновлення…":f->valid?"Лише ручне оновлення":"Натисніть «Оновити» вгорі";
    center((Box){info.x,info.y+74,info.w,24},0,BLACK,note);
    /* Duration never runs past expiry. A dated map can remain visible,
       but an unconfirmed event is never presented as still in progress. */
    stamp(status=='?'?0:s->alert_changed,"%d.%m.%Y  %H:%M",at);
    if (status=='A' && s->alert_changed && s->alert_changed<=wall) {
        int minutes=(int)(difftime(wall,s->alert_changed)/60);
        snprintf(duration,sizeof(duration),"%d год %02d хв",minutes/60,minutes%60);
    }
    stamp(s->alert_cached_at,"%d.%m.%Y  %H:%M:%S",cached);
    stamp(f->fetched,"%d.%m.%Y  %H:%M:%S",received);
    const char *labels[]={status=='N'?"Остання зміна":"Початок тривоги","Тривалість","Дані Ubilling на","Отримано на пристрої"};
    const char *values[]={at,duration,cached,received};
    for (int i=0;i<4;i++) {
        int w=vertical ? info.w/2-10 : info.w;
        int x=info.x+(vertical && i%2 ? w+20 : 0);
        int y=info.y+105+(vertical ? (i/2)*74 : i*92);
        line(x,y,x+w,y);
        text(x+6,y+(vertical?4:12),w-12,25,0,BLACK,"%s",labels[i]);
        text(x+6,y+(vertical?30:41),w-12,36,i==1?2:6,BLACK,"%s",values[i]);
    }
}
/* Some 5.x firmware reports the ready flag before GetNetState changes. */
static int link_state(void) {
    int status=GetNetState();
    if (status==CONNECTED) return CONNECTED;
    int flags=QueryNetwork();
    return flags>0 && (flags&NET_CONNECTED) ? CONNECTED : status;
}
static const char *failure_text(int error,char buffer[40]) {
    switch (error) {
        case PD_ERR_LOGIN: return "Перевірте вхід";
        case PD_ERR_SESSION: return "Увійдіть (401)";
        case PD_ERR_NO_HEATER: return "Немає Velis";
        case PD_ERR_HEATER_OFFLINE: return "Бойлер офлайн";
        case PD_ERR_MODE_UNKNOWN: return "Перевірте режим";
        case PD_ERR_MODE_UNCONFIRMED: return "Режим не підтверджено";
        case PD_ERR_POWER_UNKNOWN: return "Стан невідомий";
        case PD_ERR_POWER_UNCONFIRMED: return "Зміну не підтверджено";
        case -429: return "Ліміт запитів";
        case PD_ERR_WIFI: return "Немає Wi-Fi";
        case PD_ERR_DATA: return "Формат даних";
        case PD_ERR_ADDRESS: return "Адреса ДТЕК";
        case PD_ERR_DTEK_ACCESS: return "Перевірка ДТЕК";
        case PD_ERR_DTEK_COPY: return "Копія недоступна";
        case PD_ERR_DTEK_STALE: return "Копія застаріла";
        case PD_ERR_DTEK: return "Немає плану ДТЕК";
        case PD_ERR_EMPTY: return "Порожня відповідь";
        case PD_ERR_CA: return "Немає CA-файлу";
        case 0: return "Не оновлено";
        case 6: return "DNS (6)";
        case 7: return "З’єднання (7)";
        case 28: return "Тайм-аут (28)";
        case 35: return "TLS (35)";
        case 60: return "Сертифікат (60)";
        case 77: return "CA-файл (77)";
    }
    if (error<0) snprintf(buffer,40,"HTTP %d",-error);
    else snprintf(buffer,40,"cURL %d",error);
    return buffer;
}
static void format_temp(char *out,size_t size,double v) {
    if (v==(int)v) snprintf(out,size,"%d°C",(int)v);
    else snprintf(out,size,"%.1f°C",v);
}
static const char *heat_label(const HeaterReading *v) {
    if (v->power==0) return "Вимкнено";
    if (v->heating==1) return "Нагрів";
    if (v->heating==0) return "Без нагріву";
    return v->power==1 ? "Увімкнено" : "—";
}
static void heater_panel(const State *s,double now) {
    Box b=home.heater;
    const Heater *h=&s->heater;
    const Freshness *f=&s->sources[PD_HEATER];
    char temp[32],at[32],err[40];
    int left=b.w<330?94:112;
    fill(b.x,b.y,b.w,b.h,WHITE); rect(b.x,b.y,b.w,b.h);
    fill(b.x,b.y,left,b.h,BLACK);
    center((Box){b.x,b.y+3,left,27},1,WHITE,"БОЙЛЕР");
    center((Box){b.x,b.y+28,left,24},0,WHITE,"Ariston");
    Box body={b.x+left,b.y,b.w-left,b.h};
    if (!f->valid) {
        const char *label=h->busy?"Оновлення…":f->failed?failure_text(s->errors[PD_HEATER],err):
                          h->connected?"Оновити ›":"Увійти ›";
        center(body,1,BLACK,label);
        return;
    }
    if (h->reading.no_temperature) strcpy(temp,"—");
    else format_temp(temp,sizeof(temp),h->reading.temperature);
    stamp(f->fetched,"%H:%M",at);
    int width=body.w<220?95:110;
    center((Box){body.x,b.y,width,b.h},2,BLACK,temp);
    center((Box){body.x+width,b.y+4,body.w-width,24},0,BLACK,
           h->busy?"Запит…":s->errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE?"Офлайн":
           !fresh(s,PD_HEATER,now)?"Застаріло":heat_label(&h->reading));
    center((Box){body.x+width,b.y+28,body.w-width,24},0,BLACK,at);
}
static Box heater_button(int i) {
    Box b=detail_box();
    int w=(b.w-64)/3;
    return (Box){b.x+20+(w+12)*i,b.y+b.h-80,w,60};
}
/* Keep confirmation in the UI. Only the second, distinct button can
   request a change. No command survives leaving the page or losing focus. */
static int confirming=-1, connecting_command=-1;
static unsigned command_sample;
static double confirm_until, command_until;
static double connection_time(void);
static void cancel_heater_action(void) {
    confirming=connecting_command=-1;
}
static int power_ready(const State *s,double now) {
    int value=s->heater.reading.power;
    return !quiet && !s->heater.busy && (value==0 || value==1) && fresh(s,PD_HEATER,now);
}
static Box power_button(int confirm) {
    Box b=detail_box();
    int w=b.w<800?189:228, y=b.y+42+(b.w<800?232:188);
    return (Box){b.x+b.w-22-w-(confirm?w+14:0),y,w,55};
}
static const char *mode_name(int action) {
    if (action==PD_HEAT_ECO) return "ECO";
    if (action==PD_HEAT_MANUAL) return "Ручний";
    return "BOOST";
}
static Box mode_button(int action) {
    Box b=detail_box();
    int w=b.w<800?175:228, h=b.w<800?64:55;
    return (Box){b.x+b.w-22-w-(PD_HEAT_BOOST-action)*(w+14),power_button(0).y+68,w,h};
}
static int show_modes(const State *s,double now) {
    const HeaterReading *r=&s->heater.reading;
    return power_ready(s,now) && r->power==1 && r->mode &&
           (r->eco>=0 || pd_heater_current_mode(r)==PD_HEAT_BOOST);
}
static void mode_row(const HeaterReading *r) {
    Box b=detail_box(),first=mode_button(PD_HEAT_ECO);
    int current=pd_heater_current_mode(r);
    text(b.x+28,first.y+first.h/2-15,first.x-b.x-30,32,6,BLACK,"%s",
         current<0?"Розклад":"Режим");
    for (int i=PD_HEAT_ECO;i<=PD_HEAT_BOOST;i++) {
        Box cell=mode_button(i);
        if (i==current || pd_heater_can_change(r,i)) button(cell,mode_name(i),i==current);
        else center(cell,0,BLACK,"BOOST недоступний");
    }
}
static void heater_metrics(Box b,int top,const char *showers,const char *at,const char *period,int modes) {
    const char *labels[]={"Доступно душів","Отримано з Ariston NET","Оновлення"};
    const char *values[]={showers,at,period};
    int height=b.y+b.h-94-top;
    if (b.w<800 || !modes) {
        int row=height/3;
        for (int i=0;i<3;i++) detail_row(b,top+i*row,row,labels[i],values[i]);
        return;
    }
    int edge[]={b.x+22,b.x+b.w*25/100,b.x+b.w*60/100,b.x+b.w-22};
    line(edge[0],top,edge[3],top);
    for (int i=0;i<3;i++) {
        int x=edge[i],w=edge[i+1]-x;
        if (i) line(x,top+13,x,top+height-8);
        center((Box){x,top+10,w,26},0,BLACK,labels[i]);
        center((Box){x,top+37,w,38},6,BLACK,values[i]);
    }
}
static void heating_bar(const State *s,Box b,int y,int live) {
    const HeaterReading *r=&s->heater.reading;
    int offline=s->errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE;
    int x=b.x+26,w=b.w-52,h=b.w<800?34:27;
    int ok=live && !r->no_temperature && r->has_target && r->target>0;
    if (!ok) {
        line(x,y+h/2,x+w,y+h/2);
        Box msg={x+w/2-180,y-1,360,h+2};
        fill(msg.x,msg.y,msg.w,msg.h,WHITE);
        center(msg,1,BLACK,offline?"Бойлер офлайн":!live?"Немає актуальних даних":
               r->no_temperature?"Температура невідома":
               pd_heater_current_mode(r)==PD_HEAT_BOOST?"Ціль BOOST невідома":"Ціль не задано");
        return;
    }
    double ratio=r->temperature/r->target;
    if (ratio>1) ratio=1;
    if (ratio<0) ratio=0;
    int filled=(int)((w-8)*ratio+0.5);
    rect(x,y,w,h);
    if (filled) fill(x+4,y+4,filled,h-8,BLACK);
    for (int i=1;i<20;i++) {
        int pos=(w-8)*i/20,wide=i%5==0?3:1;
        fill(x+4+pos,y+4,wide,h-8,pos<filled?WHITE:BLACK);
    }
    char label[96],delta[32];
    if (ratio>=1) strcpy(label,"Цілі досягнуто");
    else {
        format_temp(delta,sizeof(delta),r->target-r->temperature);
        snprintf(label,sizeof(label),"До цілі  %s",delta);
    }
    text(x,y+h+3,w/2,28,0,BLACK,"%s",label);
    int pct=(int)(100*ratio+0.5);
    if (ratio<1 && pct==100) pct=99;
    snprintf(label,sizeof(label),"%d%% від цілі",pct);
    center((Box){x+w-138,y+h+1,138,25},0,BLACK,label);
}
static int heater_signin_button(const State *s) {
    int error=s->errors[PD_HEATER];
    return !s->heater.connected || (!s->heater.renewable && s->heater.devices<=1) ||
           error==-405 || error==PD_ERR_LOGIN || error==PD_ERR_NO_HEATER;
}
static void power_row(const State *s,double now,int live) {
    const Heater *h=&s->heater;
    const Freshness *f=&s->sources[PD_HEATER];
    const HeaterReading *r=&h->reading;
    Box b=detail_box(),control=power_button(0),yes=power_button(1);
    int x=b.x+23,can=power_ready(s,now);
    char status[164],err[40];
    if (confirming>=0 && (!can || h->sample!=command_sample ||
        !pd_heater_can_change(r,confirming) || connection_time()>=confirm_until)) confirming=-1;
    if (confirming>=0) {
        const char *question[]={"Вимкнути бойлер?","Увімкнути бойлер?","Увімкнути ECO?",
                                "Ручний режим?","BOOST до 80°C?"};
        center((Box){x,control.y,yes.x-x-8,55},6,BLACK,question[confirming]);
        button(yes,confirming>=PD_HEAT_ECO?"Підтвердити":
               confirming?"Так, увімкнути":"Так, вимкнути",1);
        button(control,"Скасувати",0);
        return;
    }
    if (h->switching) strcpy(status,"Перевірка стану бойлера…");
    else if (h->busy) strcpy(status,"Оновлення…");
    else if (s->errors[PD_HEATER]==PD_ERR_HEATER_OFFLINE)
        strcpy(status,f->valid?"Дані застаріли   ·   Керування недоступне":"Керування недоступне");
    else if (s->errors[PD_HEATER]==-405) {
        const char *where=h->failed_step==PD_AR_LOGIN?"вхід":h->failed_step==PD_AR_LIST?"список бойлерів":"показники";
        snprintf(status,sizeof(status),"HTTP 405 · %s · Увійдіть знову",where);
    }
    else if (s->errors[PD_HEATER]==-401)
        strcpy(status,"HTTP 401   ·   Натисніть «Оновити» для перевірки входу");
    else if (f->failed) snprintf(status,sizeof(status),"%s%s",failure_text(s->errors[PD_HEATER],err),
                                f->valid?"   ·   Дані застаріли":"");
    else if (!live) strcpy(status,f->valid?"Дані застаріли":"Немає даних");
    else if (r->power<0) strcpy(status,"Стан живлення невідомий");
    else if (!r->power) strcpy(status,"Бойлер вимкнено");
    else if (r->heating<0) strcpy(status,"Бойлер увімкнено");
    else snprintf(status,sizeof(status),"Увімкнено   ·   %s",heat_label(r));
    Box label={x,control.y,(can?control.x-10:b.x+b.w-22)-x,55};
    center(label,f->failed?1:6,BLACK,status);
    if (can) button(control,r->power?"Вимкнути бойлер":"Увімкнути бойлер",0);
}
static void heater_detail(const State *s,double now) {
    Box b=detail_box();
    const Heater *h=&s->heater;
    const HeaterReading *r=&h->reading;
    const Freshness *f=&s->sources[PD_HEATER];
    char title[192],temp[32]="—",target[32]="—",at[32],period[84],showers[24]="—",err[40];
    snprintf(title,sizeof(title),"БОЙЛЕР    /    ARISTON NET    ·    %s",h->name[0]?h->name:"Velis");
    if (h->connected && h->renewable) {
        size_t n=strlen(title);
        snprintf(title+n,sizeof(title)-n,"    ·    Автовхід");
    }
    panel(b,title);
    int y=b.y+42;
    if (!h->connected) {
        int top=y+(b.h-470)/2;
        center((Box){b.x+10,top+12,b.w-20,78},5,BLACK,"Ariston Velis");
        center((Box){b.x+10,top+114,b.w-20,39},2,BLACK,
               h->busy?"Вхід до Ariston NET…":s->errors[PD_HEATER]==-405?"HTTP 405 · вхід до Ariston NET":
               f->failed?failure_text(s->errors[PD_HEATER],err):"Увійдіть до Ariston NET");
        center((Box){b.x+10,top+187,b.w-20,40},1,BLACK,"Температура води, живлення та режими нагріву");
        center((Box){b.x+10,top+228,b.w-20,40},1,BLACK,"Змінити температуру можна в застосунку Ariston NET.");
        center((Box){b.x+10,top+269,b.w-20,40},1,BLACK,"Автовхід · Логін і пароль зберігаються зашифрованими.");
        button(heater_button(1),h->busy?"Запит…":"Увійти",!h->busy);
        return;
    }
    int live=fresh(s,PD_HEATER,now);
    if (f->valid) {
        if (!r->no_temperature) format_temp(temp,sizeof(temp),r->temperature);
        if (r->has_target) format_temp(target,sizeof(target),r->target);
        if (r->showers>=0) snprintf(showers,sizeof(showers),"%d",r->showers);
    }
    int top=power_button(0).y+68;
    int w=(b.w-40)/2;
    for (int i=0;i<2;i++) {
        int x=b.x+20+w*i;
        center((Box){x,y+1,w,32},6,BLACK,i?"Задана температура":"Температура води");
        center((Box){x,y+32,w,87},4,BLACK,i?target:temp);
    }
    line(b.x+b.w/2,y+6,b.x+b.w/2,y+108);
    heating_bar(s,b,y+(b.w<800?142:121),live);
    power_row(s,now,live);
    stamp(f->fetched,"%d.%m.%Y   %H:%M:%S",at);
    snprintf(period,sizeof(period),"%d хв   ·   на головній %d хв",PD_DETAIL_MINUTES,config.prefs.heater_minutes);
    int modes=show_modes(s,now);
    if (modes) {
        mode_row(r);
        top+=mode_button(PD_HEAT_ECO).h+12;
    }
    heater_metrics(b,top,showers,at,period,modes);
    button(heater_button(0),h->busy?"Запит…":"Оновити",!h->busy);
    if (heater_signin_button(s)) {
        button(heater_button(1),h->busy?"Запит…":"Увійти знову",0);
    } else if (h->devices>1) {
        snprintf(title,sizeof(title),"Інший  ·  %d/%d",h->index+1,h->devices);
        button(heater_button(1),title,0);
    }
    button(heater_button(2),"Вийти з акаунта",0);
}
static Box source_back(void) {
    Box b=detail_box();
    return (Box){b.x+b.w-170,b.y+b.h-74,154,60};
}
static void diagnostics(const State *s,double mono) {
    Box b=detail_box();
    const char *names[]={"Погода","НБУ","ПриватБанк","Тривога · Ubilling",s->outages.mirror?"ДТЕК · копія":"ДТЕК","Повітря · EU AQI","Бойлер · Ariston"};
    int i, row=(b.h-235)/PD_PROVIDERS;
    panel(b,"ДЖЕРЕЛА    /    PocketDash 0.7.5");
    for (i=0;i<PD_PROVIDERS;i++) {
        const Freshness *f=&s->sources[i];
        char at[32], period[40], error[40]; int y=b.y+43+i*row;
        stamp(i==PD_ALERT?s->alert_cached_at:i==PD_OUTAGES && s->outages.mirror?
              s->outages.copy_at:f->fetched,"%d.%m %H:%M:%S",at);
        period_text(period,i);
        if (!visible(i)) { strcpy(period,"—"); strcpy(at,"—"); }
        text(b.x+14,y+6,201,36,1,BLACK,"%s",names[i]);
        text(b.x+220,y+6,120,36,1,BLACK,"%s",period);
        text(b.x+340,y+6,188,36,1,BLACK,"%s",at);
        text(b.x+527,y+6,b.w-540,36,1,BLACK,"%s",!visible(i)?"Вимкнено":i==PD_HEATER && !s->heater.connected && !f->failed?"Увійдіть":fresh(s,i,mono)?(i==PD_OUTAGES && s->outages.mirror?"Копія графіка":"Актуально"):f->failed?failure_text(s->errors[i],error):f->valid?"Застаріло":"Немає даних");
        line(b.x+14,y+row-4,b.x+b.w-14,y+row-4);
    }
    int y=b.y+b.h-176;
    char consumption[128]; sample_power(); drain_label(consumption);
    double elapsed=difftime(wall_now(),session_start);
    int minutes=elapsed>0 ? (int)(elapsed/60) : 0;
    text(b.x+14,y,b.w-28,33,1,BLACK,"За %d год %02d хв   ·   АКБ %d%% → %d%%   ·   Спроб Wi-Fi %u   ·   %s",
         minutes/60,minutes%60,initial_battery,GetBatteryPower(),wifi_attempts,
         quiet?"Пауза":link_state()==CONNECTED?"Є зв’язок":waiting?"Підключення…":"Без зв’язку");
    text(b.x+14,y+33,b.w-28,31,6,BLACK,"%s",consumption);
    text(b.x+14,y+65,b.w-28,24,0,BLACK,
         "Запитів HTTPS  %u    ·    Перевірок тривог  %u    ·    Час запитів  %.1f с",
         s->requests,s->alert_checks,s->transfer_seconds);
    y+=53;
    text(b.x+14,y+39,b.w-28,25,0,BLACK,"Погода та якість повітря   ·   Open-Meteo, CAMS ENSEMBLE   ·   CC BY 4.0");
    text(b.x+14,y+65,b.w-28,25,0,BLACK,"Дані про тривоги можуть надходити із затримкою.");
    text(b.x+14,y+91,b.w-192,25,0,BLACK,"ДТЕК Київ   ·   %s   ·   %s",s->address_verified?s->outage_group:"—",
         s->outages.mirror?"Копія UA Power Guard":"За адресою");
    button(source_back(),"‹  Опції",0);
}
static const int option_ids[]={PD_WEATHER,PD_AIR,PD_NBU,PD_OUTAGES,PD_ALERT,PD_HEATER};
enum { OPTION_ROWS=sizeof(option_ids)/sizeof(option_ids[0]) };
static const char *option_names[]={"Погода","Якість повітря","Курс валют","Графік відключень","Повітряна тривога","Бойлер · Ariston"};
static Box option_box(int row,int column) {
    Box b=detail_box();
    int stride=(b.h-208)/OPTION_ROWS, y=b.y+83+stride*row;
    int x=column==0?b.w*42/100:b.w*70/100;
    return (Box){b.x+x,y+4,b.w*27/100,stride-9};
}
static Box menu_tile(int i) {
    Box b=detail_box();
    int w=(b.w-30)/2, step=(b.h-126)/3;
    return (Box){b.x+19+(i%2)*w,b.y+46+(i/2)*step,w-10,step-12};
}
static Box reset_button(void) {
    Box b=detail_box();
    return (Box){b.x+b.w-285,b.y+b.h-70,265,52};
}
static Box screen_row(int row) {
    Box b=detail_box();
    int step=(b.h-160)/5;
    return (Box){b.x+20,b.y+43+step*row,b.w-40,step-8};
}
static Box screen_control(int row,int col) {
    Box r=screen_row(row);
    int h=r.h>62?62:r.h-4, right=r.x+r.w, w=layout==&portrait?62:72;
    int y=r.y+(r.h-h)/2;
    if (row<2) return (Box){right-228,y,228,h};
    if (row==4) return (Box){right-(col?1:6)*w,y,w,h};
    int offset[]={-7,-5,-3,-1};
    return (Box){right+w*offset[col],y,w,h};
}
static Box light_bar(void) {
    Box c=screen_control(4,0);
    return (Box){c.x+c.w+10,c.y,c.w*4-20,c.h};
}
static Box light_toggle(void) {
    Box r=screen_row(4), c=screen_control(4,0);
    return (Box){r.x+165,c.y,115,c.h};
}
static int displayed_light;
static void draw_light_toggle(int on) {
    displayed_light=on;
    button(light_toggle(),on?"Викл":"Вкл",on);
}
static void update_light_toggle(int on) {
    if (displayed_light!=on) {
        draw_light_toggle(on);
        update(light_toggle());
    }
}
static void draw_brightness(void) {
    Box bar=light_bar();
    char value[16];
    int level=brightness();
    snprintf(value,sizeof(value),"%d%%",level);
    fill(bar.x,bar.y,bar.w,bar.h,WHITE);
    center((Box){bar.x,bar.y,bar.w,bar.h-20},6,BLACK,value);
    rect(bar.x,bar.y+bar.h-19,bar.w,15);
    fill(bar.x+2,bar.y+bar.h-17,1+(bar.w-5)*level/PD_LIGHT_MAX,11,BLACK);
}
static Box display_back(void) {
    Box b=detail_box();
    return (Box){b.x+20,b.y+b.h-82,206,57};
}
static void time_controls(int row,int t) {
    Box c=screen_control(row,0);
    char value[16];
    for (int j=0;j<4;j++) button(screen_control(row,j),j%2?"+":"−",0);
    for (int j=0;j<2;j++) {
        snprintf(value,sizeof(value),"%02d",j?t%60:t/60);
        center((Box){c.x+(1+4*j)*c.w,c.y,c.w,c.h},3,BLACK,value);
    }
    center((Box){c.x+3*c.w,c.y,c.w,c.h},3,BLACK,":");
}
static void quiet_settings(void) {
    const Preferences *p=&config.prefs;
    int start=p->quiet_start,end=p->quiet_end;
    Box b=detail_box(), back=display_back();
    panel(b,"ПАУЗА ОНОВЛЕНЬ    /    ЩОДНЯ");
    Box top=screen_row(0);
    char value[64];
    int duration=(end-start+1440)%1440;
    snprintf(value,sizeof(value),"%02d:%02d  –  %02d:%02d",start/60,start%60,end/60,end%60);
    center((Box){top.x,top.y,top.w/2,top.h},3,BLACK,value);
    snprintf(value,sizeof(value),"%d год %02d хв паузи",duration/60,duration%60);
    center((Box){top.x+top.w/2,top.y,top.w/2,top.h},6,BLACK,p->quiet_enabled?value:"Пауза вимкнена");
    const char *names[]={"","За розкладом","Початок паузи","Відновити о"};
    for (int i=1;i<=3;i++) {
        Box r=screen_row(i),c=screen_control(i,0);
        text(r.x,r.y+r.h/2-14,c.x-r.x-6,32,6,BLACK,"%s",names[i]);
        if (i==1) button(c,p->quiet_enabled?"Увімкнено":"Вимкнено",p->quiet_enabled);
        else time_controls(i,i==2?start:end);
        line(r.x,r.y+r.h+3,r.x+r.w,r.y+r.h+3);
    }
    Box row=screen_row(4);
    int x=row.x+24,w=row.w-48,y=row.y+row.h/2-17;
    rect(x,y,w,18);
    if (p->quiet_enabled) {
        int a=w*start/1440,z=w*end/1440;
        if (a<z) fill(x+a,y,z-a,18,BLACK);
        else {
            fill(x+a,y,w-a,18,BLACK);
            if (z) fill(x,y,z,18,BLACK);
        }
    }
    for (int i=0;i<=4;i++) {
        int tick_x=x+i*w/4;
        line(tick_x,y+18,tick_x,y+22);
        snprintf(value,sizeof(value),"%02d:00",i*6);
        center((Box){tick_x-28,y+22,56,23},0,BLACK,value);
    }
    button(back,"‹  Опції",0);
    text(back.x+225,back.y-1,b.w-260,26,0,BLACK,"«Оновити» працює разово, навіть під час паузи.");
    text(back.x+225,back.y+28,b.w-260,26,0,BLACK,"Автооновлення та керування призупинено.");
}
static void display_settings(void) {
    const Preferences *p=&config.prefs;
    Box b=detail_box(), back=display_back();
    const char *names[]={"Нічний режим","За розкладом","Увімкнути о","Вимкнути о","Яскравість"};
    panel(b,"ЕКРАН ТА ПІДСВІТКА");
    for (int i=0;i<5;i++) {
        Box r=screen_row(i), c=screen_control(i,0);
        text(r.x,r.y+r.h/2-14,(i==4?light_toggle().x:c.x)-r.x-6,32,6,BLACK,"%s",names[i]);
        if (i<2) {
            int on=i==0?p->night:p->light_auto;
            button(c,on?"Увімкнено":"Вимкнено",on);
        } else if (i<4) {
            int t=i==2?p->light_start:p->light_end;
            time_controls(i,t);
        } else {
            draw_light_toggle(read_light(NULL));
            button(c,"−",0); button(screen_control(4,1),"+",0);
            draw_brightness();
        }
        line(r.x,r.y+r.h+3,r.x+r.w,r.y+r.h+3);
    }
    button(back,"‹  Опції",0);
    text(back.x+225,back.y-1,b.w-260,26,0,BLACK,"Розклад діє, поки відкрито PocketDash.");
    text(back.x+225,back.y+28,b.w-260,26,0,BLACK,"Вручну — до наступної зміни за розкладом.");
}
static void settings_menu(void) {
    Box b=detail_box();
    const Preferences *p=&config.prefs;
    int count=0,a=p->quiet_start,z=p->quiet_end;
    const char *titles[]={"Віджети","Екран та підсвітка","Енергозбереження",
                          "Пауза оновлень","Орієнтація","Джерела"};
    char notes[6][96];
    for (int i=0;i<OPTION_ROWS;i++) count+=visible(option_ids[i]);
    snprintf(notes[0],96,"%d із %d  ·  Видимість та інтервали",count,OPTION_ROWS);
    snprintf(notes[1],96,"%s  ·  Яскравість %d",p->night?"Нічний режим":"Денний режим",p->brightness);
    strcpy(notes[2],p->saver?"Увімкнено  ·  120 хв":"Вимкнено");
    if (p->quiet_enabled) snprintf(notes[3],96,"%02d:%02d – %02d:%02d%s",a/60,a%60,z/60,z%60,quiet?"  ·  Пауза":"");
    else strcpy(notes[3],"Вимкнено");
    snprintf(notes[4],96,"%s  ·  %s",angles[rotation_index()],layout==&portrait?"Вертикально":"Горизонтально");
    strcpy(notes[5],"Статус даних та діагностика");
    panel(b,"НАЛАШТУВАННЯ    /    PocketDash 0.7.5");
    for (int i=0;i<6;i++) {
        Box c=menu_tile(i);
        rect(c.x,c.y,c.w,c.h);
        int y=c.y+c.h/2;
        text(c.x+17,y-34,c.w-55,34,6,BLACK,"%s",titles[i]);
        text(c.x+17,y+6,c.w-40,30,0,BLACK,"%s",notes[i]);
        center((Box){c.x+c.w-41,c.y,36,c.h},3,BLACK,"›");
    }
    button(reset_button(),"Типові налаштування",0);
    text(b.x+20,b.y+b.h-57,b.w-318,33,1,BLACK,"Зміни зберігаються автоматично");
}
static void settings(void) {
    if (!display_options) { settings_menu(); return; }
    if (display_options==QUIET_OPTIONS) { quiet_settings(); return; }
    if (display_options==LIGHT_OPTIONS) { display_settings(); return; }
    Box b=detail_box();
    int i;
    if (display_options==ROTATE_OPTIONS) {
        panel(b,"ОРІЄНТАЦІЯ    /    За годинниковою стрілкою");
        const char *labels[]={"Вертикально","Праворуч","Догори дриґом","Ліворуч"};
        for (i=0;i<4;i++) {
            Box c=menu_tile(i);
            int selected=rotation_index()==i, color=selected?WHITE:BLACK;
            fill(c.x,c.y,c.w,c.h,selected?BLACK:WHITE);
            rect(c.x,c.y,c.w,c.h);
            center((Box){c.x,c.y,c.w,c.h*2/3},3,color,angles[i]);
            center((Box){c.x,c.y+c.h*2/3-7,c.w,c.h/3},1,color,labels[i]);
        }
        Box row=menu_tile(4);
        center((Box){b.x,row.y,b.w,row.h},1,BLACK,"Кнопка «Повернути» змінює орієнтацію на 90°.");
    } else if (display_options==SAVER_OPTIONS) {
        panel(b,"ЕНЕРГОЗБЕРЕЖЕННЯ");
        int on=config.prefs.saver;
        button(menu_tile(0),"Вимкнено",!on);
        button(menu_tile(1),"Увімкнено",on);
        Box r=menu_tile(2);
        const char *lines[]={"В економному режимі","Погода та якість повітря оновлюються раз на 120 хв.",
                             "Поточну потужність розетки можна оновити вручну.",
                             "Ваші звичайні інтервали зберігаються."};
        for (i=0;i<4;i++) text(r.x+4,r.y+18+i*48,b.w-46,40,i?1:6,BLACK,"%s",lines[i]);
    } else if (display_options==RESET_OPTIONS) {
        panel(b,"ТИПОВІ НАЛАШТУВАННЯ");
        center(screen_row(0),6,BLACK,"Відновити типові налаштування?");
        center(screen_row(1),1,BLACK,"Акаунти та адреса залишаться без змін.");
        button(menu_tile(2),"Скасувати",0);
        button(menu_tile(3),"Відновити",1);
    } else {
        panel(b,"НАЛАШТУВАННЯ    /    Віджети");
        text(b.x+22,b.y+43,220,31,6,BLACK,"Віджет");
        const char *cols[]={"Показувати","Оновлення"};
        for (i=0;i<2;i++) {
            Box c=option_box(0,i);
            center((Box){c.x,b.y+40,c.w,35},1,BLACK,cols[i]);
        }
        for (i=0;i<OPTION_ROWS;i++) {
            Box c=option_box(i,0);
            int id=option_ids[i]; char label[40];
            period_text(label,id);
            text(b.x+22,c.y+c.h/2-15,c.x-b.x-26,35,6,BLACK,"%s",option_names[i]);
            button(c,visible(id)?"Так":"Ні",visible(id));
            if (id==PD_ALERT) center(option_box(i,1),1,BLACK,label);
            else button(option_box(i,1),label,0);
        }
    }
    button(display_back(),"‹  Опції",0);
}
#include "tapo_ui.inc"
#include "eco_ui.inc"

static Box footer_button(int i) {
    Box b = layout->footer;
    static const int wide[]={12,170,348,544,686,842,1012};
    static const int narrow[]={12,122,245,427,535,642,746};
    const int *x=layout==&portrait?narrow:wide;
    return (Box){x[i],b.y,x[i+1]-x[i]-4,44};
}

/* Round to hours. Do not extrapolate from one step of the integer gauge. */
static int last_hours;
static int battery_hours(void) {
    double elapsed=meter_time()-drain.since;
    int drop=drain.initial-drain.last;
    if (!drain.since || drain.charging || elapsed<1800 || drop<2 || drain.last<=0) return -1;
    double hours=drain.last*elapsed/(3600.0*drop);
    return hours>999 ? 1000 : (int)(hours+0.5);
}
static void battery_line(void) {
    Box b=layout->footer;
    char left[48]="",status[48];
    int end=config.prefs.quiet_end;
    snprintf(status,sizeof(status),"Пауза до %02d:%02d",end/60,end%60);
    last_battery=GetBatteryPower();
    last_hours=battery_hours();
    if (last_hours==0) strcpy(left,"  (<1 год)");
    else if (last_hours>999) strcpy(left,"  (>999 год)");
    else if (last_hours>0) snprintf(left,sizeof(left),"  (~%d год)",last_hours);
    fill(b.x,b.y+47,b.w,28,WHITE);
    text(b.x+2,b.y+48,b.w-4,25,0,BLACK,"АКБ %d%%%s   ·   %s   ·   Стежте за офіційними сповіщеннями",
         last_battery,left,quiet?status:config.prefs.saver?"Економія":"Wi-Fi системи");
}
static void footer(void) {
    const char *buttons[]={"Головна","Пристрої","Повернути",refreshing?"Оновлюю…":"Оновити","Опції","Вихід"};
    Box b=layout->footer;
    int i;
    fill(b.x,b.y,b.w,b.h,WHITE);
    for (i=0;i<6;i++) {
        Box key=footer_button(i);
        int selected=(i==0 && page==HOME)||(i==1 && (page==DEVICES || page==ECOFLOW))||(i==4 && (page==SETTINGS || page==INFO));
        if (layout!=&portrait) button(key,buttons[i],selected);
        else {
            fill(key.x,key.y,key.w,key.h,selected?BLACK:WHITE); rect(key.x,key.y,key.w,key.h);
            center(key,0,selected?WHITE:BLACK,buttons[i]);
        }
    }
    battery_line();
}
static void ui_snapshot(State *s) {
    pd_network_snapshot(s);
    if (waiting & PD_BIT(PD_ALERT)) s->alert_busy=1;
    if (waiting & PD_BIT(PD_HEATER)) s->heater.busy=1;
    if (connecting_command>=0) s->heater.switching=1;
}
static void remember(const State *s,double now,time_t wall) {
    shown=*s; last_minute=wall/60; last_alert=pd_effective_alert(s,now,wall);
    last_fresh=freshness(s,now);
}
static void tick(void);
static int detail_timer;
static void set_detail_timer(int opened) {
    if (opened==detail_timer) return;
    detail_timer=opened;
    if (network_started) pd_network_heater_detail(opened);
    if (!opened) cancel_heater_action();
    if (active && network_started) {
        ClearTimer(tick);
        SetHardTimer("PocketDash",tick,100);
    }
}
/* Only the InkView thread changes the radio schedule. Cancel any UI
   work waiting for DHCP. Resume reads through the normal due queue. */
/* Quiet reads do not open a live device page or advance any auto timers. */
enum { ONCE_NONE, ONCE_WIDGETS, ONCE_TAPO, ONCE_ECO };
static int one_shot;
static void end_read(void) {
    if (!one_shot) return;
    if (one_shot==ONCE_TAPO) { tapo_wait=0; tapo_pause(1); }
    if (one_shot==ONCE_ECO) { eco_wait=0; ef_pause(1); }
    pd_network_once(0);
    one_shot=ONCE_NONE;
    connect_until=0;
}
static void sync_quiet(void) {
    int next=pd_quiet_at(&config.prefs,wall_now());
    if (next==quiet) return;
    if (one_shot) { end_read(); waiting=0; }
    quiet=next;
    if (network_started) pd_network_pause(quiet || !active,waiting);
    if (quiet) {
        waiting=0; refreshing=0; connect_until=0; wifi_online=0;
        cancel_heater_action(); devices_open(0); eco_visible(0);
    }
}
static void redraw(void) {
    sync_quiet();
    if (page!=HEATER_DETAIL) device_parent=0;
    set_detail_timer(page==HEATER_DETAIL);
    devices_open(active && !quiet && page==DEVICES);
    eco_visible(active && !quiet && page==ECOFLOW);
    State s; double now=pd_monotonic();
    ui_snapshot(&s);
    time_t wall=wall_now();
    sync_light(wall);
    ClearScreen();
    if (config.prefs.night) fill(0,0,layout->width,layout->height,WHITE);
    header(&s,now,wall);
    if ((page==HOME && visible(PD_WEATHER)) || page==FORECAST) weather_panel(&s,now,page==FORECAST);
    if ((page==HOME && visible(PD_BANK)) || page==RATES) rates_panel(&s,now,page==RATES);
    if (page==HOME && visible(PD_AIR)) air_panel(&s,now);
    if (page==HOME && visible(PD_HEATER)) heater_panel(&s,now);
    if (page==HEATER_DETAIL) heater_detail(&s,now);
    if ((page==HOME && visible(PD_OUTAGES)) || page==PLAN) outage_panel(&s,now,wall);
    if (page==AIR_DETAIL) air_detail(&s,now);
    if (page==ALERT_DETAIL) alert_detail(&s,now);
    if (page==DEVICES) devices_draw(&s,now);
    if (page==ECOFLOW) eco_draw();
    if (page==INFO) diagnostics(&s,now);
    if (page==SETTINGS) settings();
    if (page==HOME && !(config.prefs.enabled & ~PD_BIT(PD_ALERT)))
        center(detail_box(),1,BLACK,"Увімкніть віджети в меню «Опції»");
    footer(); FullUpdate(); remember(&s,now,wall);
}
static double connection_time(void) {
#ifdef PD_SIMULATOR
    return (double)pd_sim_time();
#else
    return pd_monotonic();
#endif
}
static void sync_batch(int manual) {
    if (!network_started || !active || connecting) return;
    if (!one_shot && (quiet || pd_quiet_at(&config.prefs,wall_now()))) return;
    if (one_shot && !waiting && !tapo_wait && !eco_wait) return;
    int status=link_state();
    if (!one_shot && status==CONNECTED && !wifi_online) pd_network_recovered();
    wifi_online=status==CONNECTED;
    unsigned due=one_shot ? 0 : pd_network_due(manual);
    if (manual==PD_CHECK_HEATER && !(due&PD_BIT(PD_HEATER))) connecting_command=-1;
    waiting|=due;
    if (!waiting && !tapo_wait && !eco_wait) return;

    /* Let InkView manage saved credentials and idle disconnects. Never open
       the password dialog from a refresh or disconnect a system session. */
    if (!wifi_online && !connect_until) {
        connect_until=connection_time()+15;
        if (status!=CONNECTING) {
            wifi_attempts++;
            connecting=1;
            int result=NetConnectSilent(NULL);
            connecting=0;
            if (!active || (!one_shot && pd_quiet_at(&config.prefs,wall_now()))) return;
            status=link_state();
            if (status==CONNECTED) {
                wifi_online=1;
                if (!one_shot) { pd_network_recovered(); waiting|=pd_network_due(0); }
            } else if (result<0 && status!=CONNECTING) {
                connect_until=connection_time()+3;
            }
        }
    }
    /* A successful connect request can return before DHCP has finished.
       Keep the same batch while the firmware still reports disconnected. */
    if (!wifi_online && connection_time()<connect_until) return;
    if (!one_shot && pd_quiet_at(&config.prefs,wall_now())) return;
    if (wifi_online) NetMgrPing();
    if ((device_open || one_shot==ONCE_TAPO) && tapo_wait) devices_send();
    if ((eco_open || one_shot==ONCE_ECO) && eco_wait) eco_send();
    if (!one_shot && connecting_command>=0) {
        int target=connecting_command;
        connecting_command=-1;
        if ((waiting&PD_BIT(PD_HEATER)) && wifi_online && page==HEATER_DETAIL &&
            connection_time()<=command_until && pd_heater_command(target,command_sample))
            waiting&=~PD_BIT(PD_HEATER);
    }
    if (waiting) pd_network_dispatch(waiting,wifi_online);
    waiting=0;
    connect_until=0;
}
/* Stop waking every second when idle. Bound the timer by the next displayed
   minute, scheduled batch, and the local expiry of the alert snapshot. */
static int next_delay(const State *s) {
    if (one_shot) { BanSleep(2); return 1000; }
    if (quiet && pd_effective_alert(s,pd_monotonic(),wall_now())=='?') return (60-wall_now()%60)*1000;
    if (waiting || pd_network_busy()) {
        /* Protect only the current transfer. A one-second timer renews this
           short hold until the work finishes, then firmware manages idle. */
        BanSleep(2);
        return 1000;
    }
    time_t wall=wall_now();
    int delay=pd_network_delay_ms(), minute=(60-wall%60)*1000;
    if (minute<delay) delay=minute;
    if (visible(PD_ALERT) && pd_effective_alert(s,pd_monotonic(),wall)!='?') {
        int expiry=(PD_ALERT_MAX_AGE+1-(int)difftime(wall,s->alert_cached_at))*1000;
        if (expiry<delay) delay=expiry;
    }
    if (confirming>=0) {
        int left=(int)((confirm_until-connection_time())*1000);
        if (left<delay) delay=left;
    }
    delay=eco_delay(device_delay(delay));
    return delay<50 ? 50 : delay;
}
static void tick(void) {
    State s; double now; time_t minute,wall; char alert; unsigned diff; int changed;
    if (!active) return;
#ifndef PD_SIMULATOR
    int notice=pd_account_notice();
    if (notice) {
        const char *message=notice==PD_STORE_DELETE?"Не вдалося видалити збережений вхід. Перевірте пам’ять книги.":
            notice==PD_STORE_INVALID?"Збережений вхід пошкоджено. Увійдіть знову.":
            "Автовхід недоступний. Сеанс діє до закриття програми.";
        Message(ICON_ERROR,"PocketDash",message,4500);
    }
#endif
    now=pd_monotonic(); wall=wall_now(); minute=wall/60;
    int pause_changed=quiet!=pd_quiet_at(&config.prefs,wall);
    if (pause_changed) {
        sync_quiet();
        devices_open(!quiet && page==DEVICES);
        eco_visible(!quiet && page==ECOFLOW);
    }
    if (one_shot && !waiting && !tapo_wait && !eco_wait && !pd_network_busy()) {
        int finished=1;
        if (one_shot==ONCE_TAPO) {
            tapo_snapshot(&devices);
            for (int i=0;i<TAP_COUNT;i++) if (devices.devices[i].busy) finished=0;
        } else if (one_shot==ONCE_ECO) {
            ef_snapshot(&stations);
            finished=!stations.busy;
        }
        if (finished) {
            int origin=one_shot;
            end_read();
            if (origin==ONCE_TAPO && page==DEVICES) {
                devices_draw(&shown,now); update(detail_box());
            } else if (origin==ONCE_ECO && page==ECOFLOW) {
                ef_snapshot(&stations); eco_paint();
            }
        }
    }
    /* Keep the dashboard open without repeatedly blocking idle standby. */
    if (now-last_power>=45) { PostponeTimedPoweroff(); last_power=now; }
    ui_snapshot(&s); alert=pd_effective_alert(&s,now,wall);
    changed=minute!=last_minute;
    if (changed) { sync_light(wall); sample_power(); }
    int new_day=changed && !pd_same_day(wall,last_minute*60);
    if (new_day) { chart_pick=-1; tomorrow=0; list_offset=0; }
    diff=freshness(&s,now)^last_fresh;
    if (new_day) redraw();
    else {
        if (changed) {
            draw_clock(wall);
            update(clock_box());
            if (page==SETTINGS && display_options==LIGHT_OPTIONS) update_light_toggle(read_light(NULL));
        }
        int alert_update=alert!=last_alert || s.alert_busy!=shown.alert_busy ||
            s.alert_cached_at!=shown.alert_cached_at || s.alert_changed!=shown.alert_changed ||
            s.sources[PD_ALERT].failed!=shown.sources[PD_ALERT].failed ||
            s.sources[PD_ALERT].fetched!=shown.sources[PD_ALERT].fetched;
        if (visible(PD_ALERT) && alert_update) {
            draw_badge(&s,now,wall);
            update(alert_badge());
        }
        if (((page==HOME && visible(PD_WEATHER)) || page==FORECAST) && ((diff&PD_BIT(PD_WEATHER)) || minute/60!=last_minute/60 ||
            memcmp(&s.weather,&shown.weather,sizeof(Weather)))) {
            weather_panel(&s,now,page==FORECAST); update(page==HOME?home.weather:detail_box());
        }
        if (((page==HOME && visible(PD_BANK)) || page==RATES) && ((diff&(PD_BIT(PD_BANK)|PD_BIT(PD_NBU))) ||
            memcmp(&s.rates,&shown.rates,sizeof(Rates)) || (page==RATES && (s.sources[PD_NBU].fetched!=shown.sources[PD_NBU].fetched ||
                s.sources[PD_BANK].fetched!=shown.sources[PD_BANK].fetched ||
                memcmp(&s.history,&shown.history,sizeof(RateHistory)))))) {
            rates_panel(&s,now,page==RATES); update(page==HOME?home.rates:detail_box());
        }
        if (((page==HOME && visible(PD_AIR)) || page==AIR_DETAIL) && ((diff&PD_BIT(PD_AIR)) ||
            s.sources[PD_AIR].valid!=shown.sources[PD_AIR].valid ||
            s.sources[PD_AIR].fetched!=shown.sources[PD_AIR].fetched ||
            memcmp(&s.air,&shown.air,sizeof(Air)))) {
            if (page==HOME) { air_panel(&s,now); update(home.air); }
            else { air_detail(&s,now); update(detail_box()); }
        }
        if (visible(PD_HEATER) && (page==HOME || page==HEATER_DETAIL) &&
            ((pause_changed && page==HEATER_DETAIL) || (confirming>=0 && connection_time()>=confirm_until) ||
             (diff&PD_BIT(PD_HEATER)) || memcmp(&s.heater,&shown.heater,sizeof(Heater)) ||
             s.sources[PD_HEATER].fetched!=shown.sources[PD_HEATER].fetched ||
             s.errors[PD_HEATER]!=shown.errors[PD_HEATER])) {
            if (page==HOME) { heater_panel(&s,now); update(home.heater); }
            else { heater_detail(&s,now); update(detail_box()); }
        }
        if (page==ALERT_DETAIL && (alert_update || (changed && alert=='A') ||
            s.map_id!=shown.map_id || s.map_error!=shown.map_error)) {
            alert_detail(&s,now); update(detail_box());
        }
        if ((page==HOME && visible(PD_OUTAGES)) || page==PLAN) {
            int plan_changed=s.errors[PD_OUTAGES]!=shown.errors[PD_OUTAGES] || (diff&PD_BIT(PD_OUTAGES)) || memcmp(&s.outages,&shown.outages,sizeof(Outages)) ||
                s.sources[PD_OUTAGES].valid!=shown.sources[PD_OUTAGES].valid ||
                s.address_verified!=shown.address_verified ||
                s.plan_changed_at!=shown.plan_changed_at || strcmp(s.outage_group,shown.outage_group);
            if (plan_changed) {
                outage_panel(&s,now,wall);
                update(plan_box());
            } else if (changed && !tomorrow) {
                advance_outage(&s,wall,fresh(&s,PD_OUTAGES,now));
            }
        }
        if (quiet && changed && !one_shot && page==DEVICES) {
            for (int i=0;i<TAP_COUNT;i++) {
                double age=now-devices.devices[i].checked;
                if (age>=STATUS_AGE && age<STATUS_AGE+60) { draw_device(i); update(tapo_card(i)); }
            }
        }
        if (quiet && changed && !one_shot && page==ECOFLOW) {
            for (int i=0;i<EF_COUNT;i++) {
                double age=now-stations.station[i].checked;
                if (age>=EF_MAX_AGE && age<EF_MAX_AGE+60) { eco_paint(); break; }
            }
        }
        if (pause_changed && page==DEVICES) { devices_draw(&s,now); update(detail_box()); }
        else if (device_open) device_tick(&s,now,changed);
        if (pause_changed && page==ECOFLOW) eco_paint();
        else if (eco_open) eco_tick();
        if (pause_changed && page==SETTINGS) { settings(); update(detail_box()); }
        if (page==INFO && (changed || s.revision!=shown.revision || diff)) { diagnostics(&s,now); update(detail_box()); }
        if (pause_changed || (refreshing && !one_shot && !waiting && !pd_network_busy())) {
            refreshing=0; footer(); update(layout->footer);
        } else if (changed && (GetBatteryPower()!=last_battery || battery_hours()!=last_hours)) {
            Box f=layout->footer;
            battery_line(); update((Box){f.x,f.y+47,f.w,28});
        }
        remember(&s,now,wall);
    }
    sync_batch(0);
    /* Publish offline failures without waiting for another polling interval. */
    if (!active) return;
    int delay=next_delay(&shown);
    ui_snapshot(&s);
    if (s.revision!=shown.revision || s.alert_busy!=shown.alert_busy ||
        s.heater.busy!=shown.heater.busy || wall_now()/60!=last_minute ||
        (refreshing && !one_shot && !waiting && !pd_network_busy())) delay=100;
    SetHardTimer("PocketDash",tick,delay);
}
static void manual_read(unsigned mask,unsigned tapo_mask,int eco) {
    if (!active || !network_started || connecting || one_shot) return;
    sync_quiet();
    if (!quiet) return;
    mask&=pd_enabled(&config.prefs);
    if (!shown.heater.connected) mask&=~PD_BIT(PD_HEATER);
    if (tapo_mask && device_ready) {
        tapo_snapshot(&devices);
        for (int i=0;i<TAP_COUNT;i++) {
            const TapoDevice *d=&devices.devices[i];
            if (!devices.signed_in || !d->probed || !*d->ip || tapo_requires_login(d->error))
                tapo_mask&=~(1u<<i);
        }
    } else tapo_mask=0;
    if (eco && eco_ready) { ef_snapshot(&stations); eco=stations.linked; }
    else eco=0;
    if (!mask && !tapo_mask && !eco) {
        Message(ICON_INFORMATION,"PocketDash","Немає доступних даних для оновлення.",2500); return;
    }
    if (!pd_network_once(1)) {
        Message(ICON_INFORMATION,"PocketDash","Зачекайте завершення попереднього запиту.",2500); return;
    }
    one_shot=ONCE_WIDGETS;
    if (tapo_mask) {
        one_shot=ONCE_TAPO;
        tapo_pause(0); tapo_wait=tapo_mask;
        for (int i=0;i<TAP_COUNT;i++) requests[i]=(TapoAction){TAP_READ,0,0};
    } else if (eco) {
        one_shot=ONCE_ECO;
        ef_pause(0); eco_action=(EfAction){.target=EF_READ}; eco_wait=1;
    }
    waiting=mask; refreshing=1;
    footer(); update(layout->footer);
    sync_batch(0);
    if (active) { ClearTimer(tick); tick(); }
}
static void refresh_alert(void) {
    if (pd_quiet_at(&config.prefs,wall_now())) { manual_read(PD_BIT(PD_ALERT),0,0); return; }
    if (!visible(PD_ALERT) || shown.alert_busy || !network_started) return;
    sync_batch(PD_CHECK_ALERT);
    if (active) { ClearTimer(tick); tick(); }
}
static char login_email[256],login_password[256];
static void clear_login(void) {
    pd_wipe(login_email,sizeof(login_email));
    pd_wipe(login_password,sizeof(login_password));
}
static void refresh_heater(void) {
    sync_batch(PD_CHECK_HEATER);
    if (active) { ClearTimer(tick); tick(); }
}
static void password_entered(char *input) {
    int ok=active && page==HEATER_DETAIL && input && *input && !quiet_notice() &&
           pd_heater_login(login_email,input);
    clear_login();
    if (ok) refresh_heater();
}
static void email_entered(char *input) {
    if (!active || page!=HEATER_DETAIL || !input || !*input || strlen(input)>=sizeof(login_email)) {
        clear_login();
        return;
    }
    if (input!=login_email) strcpy(login_email,input);
    OpenKeyboard("Пароль Ariston NET · зберегти для автовходу",login_password,sizeof(login_password)-1,
                 KBD_ENTEXT|KBD_PASSWORD,password_entered);
}
static int heater_tap(int x,int y) {
    if (!network_started || connecting) return 1;
    if (shown.heater.connected && contains(heater_button(0),x,y) && pd_quiet_at(&config.prefs,wall_now())) {
        manual_read(PD_BIT(PD_HEATER),0,0); return 1;
    }
    if (!(shown.heater.connected && contains(heater_button(2),x,y)) && quiet_notice()) return 1;
    if (confirming>=0) {
        int target=confirming;
        confirming=-1;
        if (contains(power_button(1),x,y) && connection_time()<confirm_until &&
            shown.heater.sample==command_sample && power_ready(&shown,pd_monotonic()) &&
            pd_heater_can_change(&shown.heater.reading,target)) {
            connecting_command=target;
            command_until=connection_time()+15;
            refresh_heater();
        } else {
            heater_detail(&shown,pd_monotonic()); update(detail_box());
        }
        return 1;
    }
    int action=-1;
    if (contains(power_button(0),x,y)) action=!shown.heater.reading.power;
    for (int i=PD_HEAT_ECO;i<=PD_HEAT_BOOST;i++)
        if (contains(mode_button(i),x,y)) action=i;
    if (action>=0 && shown.heater.connected) {
        if (power_ready(&shown,pd_monotonic()) && pd_heater_can_change(&shown.heater.reading,action)) {
            confirming=action;
            command_sample=shown.heater.sample;
            confirm_until=connection_time()+30;
            heater_detail(&shown,pd_monotonic()); update(detail_box());
            ClearTimer(tick); tick();
        }
        return 1;
    }
    if (shown.heater.connected && contains(heater_button(2),x,y)) {
        waiting&=~PD_BIT(PD_HEATER);
        if (!waiting) connect_until=0;
        pd_heater_logout();
        ClearTimer(tick); tick();
        return 1;
    }
    if (shown.heater.busy) return 1;
    if (contains(heater_button(1),x,y)) {
        if (heater_signin_button(&shown)) {
            clear_login();
            OpenKeyboard("Електронна пошта Ariston NET",login_email,sizeof(login_email)-1,
                         KBD_ENTEXT,email_entered);
        } else if (pd_heater_next()) refresh_heater();
        return 1;
    }
    if (shown.heater.connected && contains(heater_button(0),x,y)) {
        refresh_heater();
        return 1;
    }
    return 0;
}
static void refresh(void) {
    if (pd_quiet_at(&config.prefs,wall_now())) {
        if (page==ECOFLOW) manual_read(0,0,1);
        else if (page==DEVICES) manual_read(0,(1u<<TAP_COUNT)-1,0);
        else if (page==HEATER_DETAIL) manual_read(PD_BIT(PD_HEATER),0,0);
        else manual_read(PD_ALL,0,0);
        return;
    }
    if (page==ECOFLOW) { eco_read(); eco_paint(); return; }
    if (page==DEVICES) { check_devices(); return; }
    sync_batch(PD_REFRESH);
    if (!active) return;
    refreshing=waiting || pd_network_busy();
    footer(); update(layout->footer);
    ClearTimer(tick); tick();
}
static void set_layout(int orientation) {
    SetOrientation(orientation);
    layout = ScreenWidth() < ScreenHeight() ? &portrait : &landscape;
    scale_x = (double)ScreenWidth() / layout->width;
    scale_y = (double)ScreenHeight() / layout->height;
    reflow();
}

static void apply_options(Preferences next) {
    if (!pd_save_prefs(data_dir,&next)) {
        Message(ICON_ERROR,"PocketDash","Не вдалося зберегти налаштування.",3500);
        return;
    }
    int rotate=next.orientation!=config.prefs.orientation;
    int invert=next.night!=config.prefs.night;
    int badge_changed=next.quiet_end!=config.prefs.quiet_end || next.saver!=config.prefs.saver || ((next.enabled^config.prefs.enabled)&PD_BIT(PD_ALERT));
    if (config.prefs.light_auto && !next.light_auto) release_light();
    config.prefs=next;
    sync_light(wall_now());
    if (network_started) pd_network_configure(&next);
    waiting &= pd_enabled(&next);
    if (!waiting) connect_until=0;
    if (rotate) set_layout(next.orientation);
    else reflow();
    if (!page_visible(page)) page=HOME;
    list_offset=0;
    if (page==SETTINGS && !rotate && !invert) {
        settings(); update(detail_box());
        if (badge_changed) {
            State latest; ui_snapshot(&latest);
            draw_badge(&latest,pd_monotonic(),wall_now()); update(alert_badge());
            footer(); update(layout->footer);
        }
    } else redraw();
    ClearTimer(tick); tick();
}
static void rotate_screen(void) {
    Preferences next=config.prefs;
    next.orientation=rotation_ids[(rotation_index()+1)%4];
    apply_options(next);
}
static int bar_level(int x) {
    Box bar=light_bar();
    int offset=x-bar.x;
    if (offset<=0) return PD_LIGHT_MIN;
    if (offset>=bar.w-1) return PD_LIGHT_MAX;
    return PD_LIGHT_MIN+(offset*(PD_LIGHT_MAX-PD_LIGHT_MIN)+(bar.w-1)/2)/(bar.w-1);
}
/* Send each distinct level to the reader before any file or E Ink work.
   A drag saves just once on release. Changes while off only set the preset. */
static void change_brightness(int level,int commit) {
    if (level<PD_LIGHT_MIN || level>PD_LIGHT_MAX) return;
    int changed=level!=brightness();
    int on=read_light(NULL);
    if (changed && on && claim_light()) SetFrontlightState(level);
    update_light_toggle(on);
    preview_level=level;
    if (commit) {
        dragging_light=0;
        if (config.prefs.brightness!=level) {
            Preferences next=config.prefs;
            next.brightness=level;
            if (pd_save_prefs(data_dir,&next)) config.prefs=next;
            else {
                if (on && lamp.owned) SetFrontlightState(config.prefs.brightness);
                Message(ICON_ERROR,"PocketDash","Не вдалося зберегти яскравість.",2500);
                changed=1;
            }
        }
    }
    if (changed) { draw_brightness(); update(light_bar()); }
}
static int light_gesture(int type,int x,int y) {
    if (type==EVT_POINTERDOWN && contains(light_bar(),x,y)) {
        preview_level=config.prefs.brightness;
        dragging_light=1;
    }
    if (!dragging_light) return 0;
    if (type==EVT_POINTERCANCEL || type==EVT_KEYPRESS) {
        change_brightness(config.prefs.brightness,1);
        return type==EVT_POINTERCANCEL;
    }
    if (type!=EVT_POINTERDOWN && type!=EVT_POINTERMOVE &&
        type!=EVT_POINTERDRAG && type!=EVT_POINTERUP) return 0;
    change_brightness(bar_level(x),type==EVT_POINTERUP);
    return 1;
}
static int adjust_time(int t,int column) {
    int step=column%2?1:-1;
    int h=t/60,m=t%60;
    if (column<2) h=(h+24+step)%24;
    else m=(m+60+step*5)%60;
    return h*60+m;
}
static void quiet_tap(int x,int y) {
    if (contains(display_back(),x,y)) {
        display_options=0; settings(); update(detail_box()); return;
    }
    Preferences p=config.prefs;
    if (contains(screen_control(1,0),x,y)) {
        p.quiet_enabled=!p.quiet_enabled;
        apply_options(p); return;
    }
    for (int row=2;row<=3;row++) for (int j=0;j<4;j++) {
        if (!contains(screen_control(row,j),x,y)) continue;
        int *t=row==2?&p.quiet_start:&p.quiet_end;
        *t=adjust_time(*t,j);
        if (p.quiet_start==p.quiet_end) {
            Message(ICON_ERROR,"PocketDash","Виберіть різний час початку й завершення паузи.",2500);
            return;
        }
        apply_options(p); return;
    }
}
static void display_tap(int x,int y) {
    Preferences p=config.prefs;
    if (contains(display_back(),x,y)) {
        display_options=0; settings(); update(detail_box()); return;
    }
    Box label=screen_row(4);
    label.w=light_toggle().x-label.x-6;
    if (contains(label,x,y) && light_api()) {
        /* Read only on request. No logging or extra polling on battery. */
        char info[128];
        int enabled=GetFrontlightEnabled(), level=GetFrontlightState();
        snprintf(info,sizeof(info),"Enabled = %d\nState = %d\nPocketDash = %d%%",
                 enabled,level,p.brightness);
        Message(ICON_INFORMATION,"Підсвітка / InkView",info,8000);
        return;
    }
    if (!light_api() && (contains(light_toggle(),x,y) ||
        (!p.light_auto && contains(screen_control(1,0),x,y)))) {
        Message(ICON_ERROR,"PocketDash","Прошивка не підтримує керування підсвіткою.",2500);
        return;
    }
    if (contains(screen_control(0,0),x,y)) p.night=!p.night;
    else if (contains(screen_control(1,0),x,y)) {
        p.light_auto=!p.light_auto;
    } else if (contains(light_toggle(),x,y)) {
        int on=read_light(NULL);
        if (!claim_light()) return;
        switch_light(on ? 0 : p.brightness);
        update_light_toggle(lamp.on);
        return;
    } else if (contains(screen_control(4,0),x,y)) {
        change_brightness(p.brightness-1,1); return;
    } else if (contains(screen_control(4,1),x,y)) {
        change_brightness(p.brightness+1,1); return;
    } else if (contains(light_bar(),x,y)) {
        change_brightness(bar_level(x),1); return;
    } else {
        for (int row=2;row<=3;row++) for (int j=0;j<4;j++) {
            if (!contains(screen_control(row,j),x,y)) continue;
            int *t=row==2?&p.light_start:&p.light_end;
            *t=adjust_time(*t,j);
            if (p.light_start==p.light_end) {
                Message(ICON_ERROR,"PocketDash","Виберіть різний час увімкнення та вимкнення.",2500);
                return;
            }
            apply_options(p); return;
        }
        return;
    }
    apply_options(p);
}
static void change_option(int x,int y) {
    if (display_options==QUIET_OPTIONS) { quiet_tap(x,y); return; }
    if (display_options==LIGHT_OPTIONS) { display_tap(x,y); return; }
    int i;
    Preferences next=config.prefs;
    if (!display_options) {
        if (contains(reset_button(),x,y)) display_options=RESET_OPTIONS;
        for (i=0;i<6;i++) if (contains(menu_tile(i),x,y)) display_options=i+1;
        if (display_options==SOURCE_OPTIONS) {
            display_options=0; page=INFO; redraw(); return;
        }
        if (display_options) { settings(); update(detail_box()); }
        return;
    }
    if (contains(display_back(),x,y)) {
        display_options=0; settings(); update(detail_box()); return;
    }
    if (display_options==ROTATE_OPTIONS) {
        for (i=0;i<4;i++) if (contains(menu_tile(i),x,y) && rotation_index()!=i) {
            next.orientation=rotation_ids[i]; apply_options(next); return;
        }
        return;
    }
    if (display_options==SAVER_OPTIONS) {
        for (i=0;i<2;i++) if (contains(menu_tile(i),x,y) && next.saver!=i) {
            next.saver=i; apply_options(next); return;
        }
        return;
    }
    if (display_options==RESET_OPTIONS) {
        if (contains(menu_tile(3),x,y)) {
            display_options=0; apply_options(pd_defaults(config.weather_minutes));
        } else if (contains(menu_tile(2),x,y)) {
            display_options=0; settings(); update(detail_box());
        }
        return;
    }
    for (i=0;i<OPTION_ROWS;i++) {
        int id=option_ids[i];
        if (contains(option_box(i,0),x,y)) {
            next.enabled^=id==PD_NBU?PD_RATES_MASK:PD_BIT(id);
        } else if (contains(option_box(i,1),x,y)) {
            if (next.saver && (id==PD_WEATHER || id==PD_AIR)) return;
            switch (id) {
            case PD_WEATHER: next.weather_minutes=next.weather_minutes==60?120:60; break;
            case PD_AIR: next.air_minutes=next.air_minutes==60?120:60; break;
            case PD_NBU: next.manual_rates=!next.manual_rates; break;
            case PD_OUTAGES: next.outage_minutes=next.outage_minutes==60?15:next.outage_minutes*2; break;
            case PD_ALERT: return;
            case PD_HEATER:
                next.heater_minutes=next.heater_minutes==60 ? 10 : next.heater_minutes+10;
                break;
            }
        } else continue;
        apply_options(next);
        return;
    }
}
static int handler(int type,int a,int b) {
    if (type==EVT_INIT) {
        const int sizes[]={16,20,26,34,72,56,22};
        int i;
        SetPanelType(0); original_orientation=GetOrientation(); set_layout(config.prefs.orientation);
        for (i=0;i<7;i++) {
            fonts[i]=OpenFont(i>=2?"LiberationSans-Bold":"LiberationSans",sx(sizes[i]),1);
            if (!fonts[i]) fonts[i]=OpenFont("LiberationSans",sx(sizes[i]),1);
            if (!fonts[i]) { CloseApp(); return 1; }
        }
        sample_power();
        session_start=wall_now(); initial_battery=GetBatteryPower(); wifi_attempts=0;
        network_started=pd_network_start(&config,data_dir);
        device_ready=network_started && tapo_start(data_dir);
        eco_ready=network_started && ef_start(data_dir,config.ca_bundle);
        redraw();
        if (!network_started) Message(ICON_ERROR,"PocketDash","Не вдалося запустити мережеві модулі.",5000);
        tick();
    } else if (type==EVT_SHOW || type==EVT_FOREGROUND) {
        active=1; sample_power(); if (!one_shot) pd_network_pause(pd_quiet_at(&config.prefs,wall_now()),0); ClearTimer(tick); redraw(); tick();
    } else if (type==EVT_HIDE || type==EVT_BACKGROUND) {
        active=0; release_light(); drain.since=0; wifi_online=0; connect_until=0;
        cancel_heater_action(); set_detail_timer(0); devices_open(0); eco_visible(0);
        pd_network_pause(1,waiting); end_read(); waiting=0; refreshing=0; ClearTimer(tick);
    } else if (type==EVT_CONFIGCHANGED || type==EVT_PANEL_FRONT_LIGHT) {
        if (active && page==SETTINGS && display_options==LIGHT_OPTIONS) update_light_toggle(read_light(NULL));
    } else if (type==EVT_NET_CONNECTED || type==EVT_NET_DISCONNECTED) {
        wifi_online=0;
        if (active && type==EVT_NET_CONNECTED && !connecting) {
            ClearTimer(tick);
            SetHardTimer("PocketDash",tick,100);
        }
    } else if (active && page==SETTINGS && display_options==LIGHT_OPTIONS &&
               light_gesture(type,(int)(a/scale_x),(int)(b/scale_y))) {
        return 1;
    } else if (type==EVT_POINTERUP) {
        int x=(int)(a/scale_x), y=(int)(b/scale_y), i;
        if (page==HEATER_DETAIL && confirming>=0 && !contains(detail_box(),x,y)) {
            confirming=-1;
            heater_detail(&shown,pd_monotonic()); update(detail_box());
        }
        if (page==INFO && contains(source_back(),x,y)) {
            page=SETTINGS; display_options=0; redraw(); return 1;
        }
        for (i=0;i<6;i++) if (contains(footer_button(i),x,y)) {
            device_confirm=eco_confirm=-1;
            if (i==0) page=HOME;
            if (i==1) page=DEVICES;
            if (i==2) { rotate_screen(); return 1; }
            if (i==3) { refresh(); return 1; }
            if (i==4) { page=SETTINGS; display_options=0; }
            if (i==5) { CloseApp(); return 1; }
            list_offset=0; redraw(); return 1;
        }
        if ((page==HOME && visible(PD_OUTAGES)) || page==PLAN) {
            for (i=0;i<2;i++) if (contains(day_button(i),x,y)) {
                tomorrow=i; list_offset=0;
                outage_panel(&shown,pd_monotonic(),wall_now()); update(plan_box()); return 1;
            }
        }
        if (page==RATES && chart_tap(x,y)) return 1;
        if (contains(layout->header,x,y)) {
            if (!visible(PD_ALERT) || !contains(alert_badge(),x,y)) return 1;
            if (contains(alert_refresh(),x,y)) { refresh_alert(); return 1; }
            if (page==ALERT_DETAIL) return 1;
            page=ALERT_DETAIL;
        } else if (page==SETTINGS) {
            change_option(x,y); return 1;
        } else if (page==HOME) {
            if (contains(home.weather,x,y)) page=FORECAST;
            else if (contains(home.rates,x,y)) { page=RATES; chart_pick=-1; }
            else if (contains(home.air,x,y)) page=AIR_DETAIL;
            else if (contains(home.heater,x,y)) page=HEATER_DETAIL;
            else if (contains(home.outage,x,y)) { page=PLAN; list_offset=0; }
            else return 1;
        } else if (page==ECOFLOW) {
            eco_tap(x,y); return 1;
        } else if (page==DEVICES) {
            device_tap(x,y); return 1;
        } else if (page==HEATER_DETAIL && heater_tap(x,y)) {
            return 1;
        } else if (page==PLAN && y>=detail_box().y+detail_box().h-50) {
            list_offset+=(detail_box().h-300)/38;
        } else page=HOME;
        redraw();
    } else if (type==EVT_KEYPRESS) {
        if (page==HEATER_DETAIL && confirming>=0) {
            confirming=-1;
            heater_detail(&shown,pd_monotonic()); update(detail_box());
            if (a==IV_KEY_BACK) return 1;
        }
        if (a==IV_KEY_BACK && page==INFO) {
            page=SETTINGS; display_options=0; redraw(); return 1;
        }
        if (a==IV_KEY_BACK && page==SETTINGS && display_options) {
            display_options=0; settings(); update(detail_box()); return 1;
        }
        if (a==IV_KEY_BACK && page==ECOFLOW) {
            if (eco_confirm>=0) { eco_confirm=-1; eco_paint(); }
            else { page=DEVICES; redraw(); }
            return 1;
        }
        if (a==IV_KEY_BACK && page==DEVICES && device_confirm>=0) {
            device_confirm=-1; redraw(); return 1;
        }
        if (a==IV_KEY_BACK && page!=HOME) { page=device_parent?DEVICES:HOME; redraw(); return 1; }
        if (a==IV_KEY_BACK || a==IV_KEY_HOME) { CloseApp(); return 1; }
        if (a==IV_KEY_NEXT || a==IV_KEY_PREV || a==IV_KEY_RIGHT || a==IV_KEY_LEFT) {
            int delta=(a==IV_KEY_PREV || a==IV_KEY_LEFT)?PAGES-1:1;
            do { page=(page+delta)%PAGES; } while (page==INFO || !page_visible(page));
            if (page==SETTINGS) display_options=0;
            list_offset=0; redraw();
        }
        if (a==IV_KEY_MENU || a==IV_KEY_OK) refresh();
    } else if (type==EVT_EXIT) {
        int i; active=0; clear_login(); release_light(); ClearTimer(tick); end_read();
        eco_visible(0); if (eco_ready) ef_stop();
        devices_open(0); if (device_ready) tapo_stop();
        if (network_started) pd_network_stop();
        for (i=0;i<7;i++) if (fonts[i]) CloseFont(fonts[i]);
        SetOrientation(original_orientation);
    }
    return 1;
}
int main(int argc, char **argv) {
    char executable[PATH_MAX], path[768], *slash, *body; FILE *file; long size; (void)argc;
    pd_config_defaults(&config);
    if (!realpath(argv[0], executable) || !(slash = strrchr(executable, '/'))) return 1;
    *slash = 0;
    if (snprintf(data_dir, sizeof(data_dir), "%s/pocketdash", executable) >= (int)sizeof(data_dir)) return 1;
    mkdir(data_dir, 0755); snprintf(path, sizeof(path), "%s/config.json", data_dir);
    file = fopen(path, "rb");
    if (file) {
        if (fseek(file, 0, SEEK_END) || (size = ftell(file)) < 2 || size > 8192 || fseek(file, 0, SEEK_SET)) { fclose(file); return 1; }
        body = calloc((size_t)size + 1, 1); if (!body) { fclose(file); return 1; }
        if (fread(body, 1, (size_t)size, file) != (size_t)size || !pd_parse_config(body, &config)) { free(body); fclose(file); return 1; }
        free(body); fclose(file);
    }
#ifdef PD_SIMULATOR
    /* Test preferences live in their own directory, separate from the reader. */
    extern const char *pd_sim_prefs_dir(void);
    snprintf(data_dir,sizeof(data_dir),"%s",pd_sim_prefs_dir());
#endif
    pd_load_prefs(data_dir,&config.prefs);
    InkViewMain(handler); return 0;
}
