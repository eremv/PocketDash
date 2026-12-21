/* Runs the actual UI drawing functions against an SVG output backend, with simulated provider data. */
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "inkview.h"
#include "dashboard.h"
#include "tapo.h"
#include "ecoflow.h"
#include <assert.h>
#include <limits.h>

static char simulation_dir[]="build/preferences-XXXXXX";
static Preferences active_prefs;
const char *pd_sim_prefs_dir(void) {
    assert(mkdtemp(simulation_dir));
    const char *mode=getenv("PD_PREVIEW_MODE");
    if (mode && (!strcmp(mode,"saver-home") || !strcmp(mode,"saver-settings"))) {
        Preferences initial=pd_defaults(60);
        initial.saver=1;
        assert(pd_save_prefs(simulation_dir,&initial));
    }
    if (mode && (!strcmp(mode,"idle") || !strcmp(mode,"plan60"))) {
        Preferences idle=pd_defaults(60);
        idle.outage_minutes=60;
        assert(pd_save_prefs(simulation_dir,&idle));
    }
    if (mode && !strcmp(mode,"restore")) {
        Preferences initial=pd_defaults(60);
        initial.orientation=0;
        initial.enabled&=~(PD_RATES_MASK|PD_BIT(PD_AIR));
        initial.weather_minutes=120;
        assert(pd_save_prefs(simulation_dir,&initial));
    }
    return simulation_dir;
}
void pd_network_configure(const Preferences *p) { active_prefs=*p; }
static int connection=DISCONNECTED, busy, connections, batches;
static int defer_link, flags, offline_batches, pings;
static unsigned last_batch, missed;
static int next_ms, pointer_updates, clock_updates, badge_updates, seconds;
static int holds, held_until, longest_hold, held_seconds, header_refreshes;
static int network_delay=30000, battery=76, pause_notices, link_queries, paused;
static void (*timer_fn)(void);
static unsigned due;
static FILE *output;
static State state;
static const ifont *font;
static int text_color, frame, orientation;
/* Record the current detail panel's rendered text. This also works when only
   that panel is redrawn by the timer. */
static char detail_text[8192], badge_text[128], footer_text[256];
static int map_draws;
static int detail_paints,inverted_frames;
static char light_caption[48], schedule_caption[48];
static int has(const char *label) { return strstr(detail_text,label)!=NULL; }
static void xml(const char *s) {
    while (*s) { if (*s == '&') fputs("&amp;", output); else if (*s == '<') fputs("&lt;", output); else if (*s == '>') fputs("&gt;", output); else fputc(*s, output); s++; }
}
/* Simulate the pixels of the timeline and the E Ink area actually submitted.
   A full repaint at the same time must produce exactly the same image. */
enum { MARKER_HEIGHT=45 };
static unsigned char canvas[MARKER_HEIGHT][1024], screen[MARKER_HEIGHT][1024];
static int marker_top, full_updates, panel_updates, panel_draws, row_updates, messages;
static void timeline_fill(int x,int y,int w,int h,int color) {
    if (!marker_top || y+h<=marker_top || y>=marker_top+MARKER_HEIGHT) return;
    assert(x>=0 && x+w<=ScreenWidth());
    int end=y+h<marker_top+MARKER_HEIGHT?y+h:marker_top+MARKER_HEIGHT;
    for (int r=y<marker_top?marker_top:y;r<end;r++)
        memset(canvas[r-marker_top]+x,color==BLACK,(size_t)w);
}
static void submit_pixels(int x,int y,int w,int h) {
    if (!marker_top || y+h<=marker_top || y>=marker_top+MARKER_HEIGHT) return;
    assert(y<=marker_top && y+h>=marker_top+MARKER_HEIGHT);
    for (int r=0;r<MARKER_HEIGHT;r++) memcpy(screen[r]+x,canvas[r]+x,(size_t)w);
}
void FillArea(int x, int y, int w, int h, int c) {
    if (!x && !y && w==ScreenWidth() && h==ScreenHeight() && c==BLACK) inverted_frames++;
    if (marker_top && x==12 && y==marker_top-108 && w==ScreenWidth()-24 && c==(active_prefs.night?BLACK:WHITE)) panel_draws++;
    timeline_fill(x,y,w,h,c);
    if (x==12 && w==ScreenWidth()-24 && h>500 && c==(active_prefs.night?BLACK:WHITE)) {
        detail_text[0]=0; detail_paints++;
    }
    fprintf(output, "<rect x='%d' y='%d' width='%d' height='%d' fill='#%06x'/>\n", x,y,w,h,c); }
void DrawBitmap(int x,int y,const ibitmap *b) {
    assert(b->depth==8 && b->width==b->scanline && x>=0 && y>=0);
    assert(x+b->width<=ScreenWidth() && y+b->height<=ScreenHeight());
    map_draws++;
    /* The hardware bitmap is opaque, including its white pixels. */
    FillArea(x,y,b->width,b->height,WHITE);
    for (int j=0;j<b->height;j++) {
        const unsigned char *row=b->data+j*b->scanline;
        fprintf(output,"<path stroke='black' stroke-width='1' d='");
        for (int i=0;i<b->width;) {
            if (row[i]) { i++; continue; }
            int start=i++;
            while (i<b->width && !row[i]) i++;
            fprintf(output,"M%d %d.5h%d",x+start,y+j,i-start);
        }
        fputs("'/>\n",output);
    }
}
void DrawRect(int x, int y, int w, int h, int c) { fprintf(output, "<rect x='%d' y='%d' width='%d' height='%d' fill='none' stroke='#%06x'/>\n", x,y,w,h,c); }
void DrawLine(int x, int y, int a, int b, int c) {
    if (marker_top && y>=marker_top && y<marker_top+MARKER_HEIGHT && b>=marker_top && b<marker_top+MARKER_HEIGHT) {
        assert(a-x==y-b);
        for (int k=0;k<=a-x;k++) timeline_fill(x+k,y-k,1,1,c);
    }
    fprintf(output, "<path d='M%d %dL%d %d' stroke='#%06x'/>\n", x,y,a,b,c); }
void SetFont(const ifont *f, int c) { font = f; text_color = c; }
static int power_prompts;
char *DrawTextRect(int x, int y, int w, int h, const char *s, int flags) {
    const char *line_start = s, *end; int row = 0;
    if (!strcmp(s,"Скасувати")) power_prompts++;
    /* Track the last caption in each button, including partial repaints. */
    if (x==199 && w==111 && h==62)
        snprintf(light_caption,sizeof(light_caption),"%s",s);
    if (w==224 && h==62 && y==(ScreenWidth()==1024?245:333))
        snprintf(schedule_caption,sizeof(schedule_caption),"%s",s);
    if (y>ScreenHeight()-40 && strstr(s,"АКБ")) snprintf(footer_text,sizeof(footer_text),"%s",s);
    if (y<115 && x>ScreenWidth()/2 && (strstr(s,"ТРИВОГА") || strstr(s,"Застаріло") || strstr(s,"Немає даних")))
        snprintf(badge_text,sizeof(badge_text),"%s",s);
    if (y>=115 && y<ScreenHeight()-85) {
        size_t len=strlen(detail_text);
        snprintf(detail_text+len,sizeof(detail_text)-len,"%s\n",s);
    }
    fprintf(output, "<clipPath id='c%d'><rect x='%d' y='%d' width='%d' height='%d'/></clipPath>\n", frame, x,y,w,h);
    do {
        end = strchr(line_start, '\n');
        fprintf(output, "<text clip-path='url(#c%d)' x='%d' y='%d' text-anchor='%s' font-family='Arial,sans-serif' font-size='%d' font-weight='%s' fill='#%06x'>", frame, x + ((flags & ALIGN_CENTER) ? w/2 : 0),
                y + ((flags & VALIGN_MIDDLE) ? (h-font->size)/2 : 0) + (int)(font->size*0.90) + row*(font->size+3),
                flags & ALIGN_CENTER ? "middle" : "start", font->size,strstr(font->name,"Bold")?"bold":"normal",text_color);
        if (end) { char *part = calloc((size_t)(end-line_start)+1,1); assert(part); memcpy(part,line_start,(size_t)(end-line_start)); xml(part); free(part); } else xml(line_start);
        fputs("</text>\n",output); row++; line_start = end ? end+1 : NULL;
    } while (line_start);
    frame++; return NULL;
}
void PartialUpdate(int x,int y,int w,int h) {
    assert(x>=0 && y>=0 && x+w<=ScreenWidth() && y+h<=ScreenHeight());
    if (h==MARKER_HEIGHT && w>=19 && w<=38) {
        if (marker_top) assert(y==marker_top && w<=20);
        pointer_updates++;
    }
    if (marker_top) {
        if (y==marker_top-108 && w==ScreenWidth()-24) panel_updates++;
        if (y==marker_top-65 && h==36) messages++;
        if (h==37 && w==ScreenWidth()-56) row_updates++;
        submit_pixels(x,y,w,h);
    }
    if (y==12 && h==98) header_refreshes++;
    if (y==13 && h==96 && w==243) clock_updates++;
    if (y==18 && h==86 && w==380) badge_updates++;
}
void FullUpdate(void) { full_updates++; submit_pixels(0,0,ScreenWidth(),ScreenHeight()); }
void ClearScreen(void) {
    int w = ScreenWidth(), h = ScreenHeight();
    detail_text[0]=0;
    rewind(output); assert(ftruncate(fileno(output), 0) == 0); frame = 0;
    fprintf(output, "<svg xmlns='http://www.w3.org/2000/svg' width='%d' height='%d' viewBox='0 0 %d %d'>\n", w, h + 44, w, h + 44);
    FillArea(0, 0, w, h, WHITE);
}
void SetPanelType(int n) { (void)n; }
int GetOrientation(void) { return orientation; }
void SetOrientation(int n) { orientation = n; }
int ScreenWidth(void) { return (orientation==1 || orientation==2) ? 1024 : 758; }
int ScreenHeight(void) { return (orientation==1 || orientation==2) ? 758 : 1024; }
ifont *OpenFont(const char *name, int size, int aa) { ifont *f=calloc(1,sizeof(*f)); (void)aa; assert(f); f->size=size; snprintf(f->name,sizeof(f->name),"%s",name); return f; }
void CloseFont(ifont *f) { free(f); }
static char light_info[128];
void Message(int i,const char *t,const char *s,int n) {
    (void)n;
    if (i==ICON_INFORMATION && strstr(s,"Пауза до")) pause_notices++;
    if (i==ICON_INFORMATION && !strcmp(t,"Підсвітка / InkView"))
        snprintf(light_info,sizeof(light_info),"%s",s);
}
void CloseApp(void) {}
void SetHardTimer(const char *n,void (*fn)(void),int ms) { (void)n;timer_fn=fn;next_ms=ms; }
void ClearTimer(void (*fn)(void)) { if (fn==timer_fn) timer_fn=NULL; }
int GetBatteryPower(void) { return battery; }
static int charging, light_on, light_level=41, light_changes;
int IsCharging(void) { return charging; }
/* The effective LED level and the SDK readback are deliberately separate. */
static int light_mode, switch_writes;
int GetFrontlightEnabled(void) {
    if (!light_on) return 0;
    switch (light_mode) {
    case 1: return 128;
    case 3: case 5: return -1;
    case 4: return 0;
    default: return 1;
    }
}
int GetFrontlightState(void) {
    if (light_on && (light_mode==2 || light_mode==3)) return INT_MIN;
    if (light_on && light_mode==4) return 255;
    return light_level;
}
void SetFrontlightEnabled(int on) { light_on=on; light_changes++; switch_writes++; }
void SetFrontlightState(int v) { assert(v>=3 && v<=100); light_level=v; light_changes++; }
int QueryNetwork(void) { return flags; }
int NetConnectSilent(const char *n) {
    assert(!n); connections++;
    if (!defer_link) connection=CONNECTED;
    return 0;
}
int GetNetState(void) { link_queries++; return connection; }
int NetMgrPing(void) { pings++; return 0; }
time_t pd_sim_time(void) { return pd_iso_time("2026-12-12T10:00:00+02:00")+seconds; }
int PostponeTimedPoweroff(void) { return 0; }
void BanSleep(int sec) {
    if (sec>longest_hold) longest_hold=sec;
    if (seconds+sec>held_until) held_seconds+=seconds+sec-(held_until>seconds?held_until:seconds);
    held_until=seconds+sec;
    holds++;
}
static char *read_fixture(const char *path) {
    FILE *f=fopen(path,"rb"); long size; char *data; assert(f); fseek(f,0,SEEK_END);size=ftell(f);rewind(f);data=calloc((size_t)size+1,1);assert(data);assert(fread(data,1,(size_t)size,f)==(size_t)size);fclose(f);return data;
}
int pd_network_map(unsigned id,unsigned char *pixels,int w,int h,int night) {
    assert(id==1);
    FILE *fp=fopen("tests/fixtures/rednight.png","rb"); assert(fp);
    assert(!fseek(fp,0,SEEK_END)); long n=ftell(fp); rewind(fp);
    unsigned char *data=calloc(1,n); assert(data && fread(data,1,n,fp)==(size_t)n); fclose(fp);
    AlertMap *map=pd_decode_map(data,n); free(data); assert(map);
    int ok=pd_render_map(map,pixels,w,h,night); free(map);
    return ok;
}
static int cancel_password,login_attempts;
void OpenKeyboard(const char *title,char *buffer,int maxlen,int flags,void (*done)(char *)) {
    if (strstr(title,"RIVER")) {
        int pass=strstr(title,"Пароль")!=NULL;
        assert(maxlen>=64 && !!(flags&KBD_PASSWORD)==pass);
        strcpy(buffer,pass?"sim-pass":"sim@example.invalid");
        done(pass && cancel_password?NULL:buffer);
        assert(!buffer[0]); return;
    }
    if (strstr(title,"EcoFlow")) {
        assert(flags&KBD_PASSWORD);
        strcpy(buffer,strstr(title,"Access")?"testAccess":"testSecret");
        done(buffer); assert(!*buffer); return;
    }
    if (strstr(title,"L530") || strstr(title,"P115")) {
        assert(maxlen>=12 && !(flags&KBD_PASSWORD));
        strcpy(buffer,strstr(title,"L530")?"192.168.1.41":"192.168.1.42");
        done(buffer); return;
    }
    assert((strstr(title,"Ariston NET") || strstr(title,"Tapo")) && maxlen>=64);
    int password=strstr(title,"Пароль")!=NULL;
    assert(!!(flags&KBD_PASSWORD)==password);
    strcpy(buffer,password?"sim-pass":"sim@example.invalid");
    done(password && cancel_password ? NULL : buffer);
    assert(!buffer[0]);
}
int pd_heater_login(const char *email,const char *password) {
    assert(!strcmp(email,"sim@example.invalid") && !strcmp(password,"sim-pass"));
    login_attempts++;
    return 1;
}
void pd_heater_logout(void) {
    state.heater=(Heater){0};
    state.sources[PD_HEATER]=(Freshness){0};
    state.revision++;
}
int pd_heater_next(void) {
    if (state.heater.devices<2) return 0;
    state.heater.index=(state.heater.index+1)%state.heater.devices;
    state.sources[PD_HEATER]=(Freshness){0};
    state.revision++;
    return 1;
}
static int switch_count,switch_target,detail_open;
void pd_network_heater_detail(int opened) { detail_open=opened; }
int pd_heater_command(int target,unsigned sample) {
    assert(!busy && state.heater.sample==sample && pd_heater_can_change(&state.heater.reading,target));
    assert(detail_open && !state.sources[PD_HEATER].failed);
    switch_count++; switch_target=target; state.heater.switching=1;
    busy=1; last_batch=PD_BIT(PD_HEATER);
    return 1;
}
static void heater_sample(void) {
    state.heater=(Heater){.connected=1,.devices=1,.sample=1,.name="Velis Pro Dry WiFi 80",
        .reading={.temperature=52.5,.target=60,.has_target=1,.power=1,.heating=1,.showers=2,.mode=1,.eco=0,.can_boost=1}};
    state.sources[PD_HEATER]=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    state.revision++;
}
int pd_network_start(const Config *c,const char *dir) {
    active_prefs=c->prefs;
    char *data; int i; (void)dir; memset(&state,0,sizeof(state));
    data=read_fixture("tests/fixtures/weather.json");assert(pd_parse_weather(data,&state.weather));free(data);
    data=read_fixture("tests/fixtures/air.json");assert(pd_parse_air(data,&state.air));free(data);
    data=read_fixture("tests/fixtures/ubilling.json");assert(pd_parse_alert(data,c->alert_region,&state.alert,&state.alert_cached_at,&state.alert_changed));free(data);
    data=read_fixture("tests/fixtures/nbu.json");assert(pd_parse_nbu(data,&state.rates));free(data);
    data=read_fixture("tests/fixtures/bank.json");assert(pd_parse_bank(data,&state.rates));free(data);
    data=read_fixture("tests/fixtures/dtek-day.json");assert(pd_parse_dtek(data,"47.1",pd_sim_time(),1,&state.outages));free(data);
    /* The full-day marker simulation represents a continuously refreshed direct plan. */
    state.outages.mirror=0; state.outages.copy_at=0;
    snprintf(state.outage_group,sizeof(state.outage_group),"%s","47.1");state.address_verified=1;state.alert='A';state.revision=1;
    for(i=0;i<PD_PROVIDERS;i++)state.sources[i]=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    if(getenv("PD_PREVIEW_MODE") && !strcmp(getenv("PD_PREVIEW_MODE"),"offline"))for(i=0;i<PD_PROVIDERS;i++)state.sources[i].failed=1;
    state.map_id=1;
    const char *mode=getenv("PD_PREVIEW_MODE");
    state.sources[PD_HEATER]=(Freshness){0};
    if (mode && (!strncmp(mode,"devices",7) || !strcmp(mode,"quiet-test") || !strcmp(mode,"heater") || !strcmp(mode,"heater-home") || !strncmp(mode,"power-",6) || !strncmp(mode,"modes-",6))) {
        heater_sample();
        if (!strcmp(mode,"modes-eco")) state.heater.reading.eco=1;
        if (!strcmp(mode,"modes-boost")) {
            state.heater.reading.mode=9; state.heater.reading.target=80;
        }
        if (!strcmp(mode,"power-renew")) {
            state.errors[PD_HEATER]=-405;
            state.sources[PD_HEATER].failed=1;
            state.heater.failed_step=PD_AR_READING;
        }
        if (!strcmp(mode,"power-off")) {
            state.heater.reading.power=0; state.heater.reading.heating=0;
        } else if (!strcmp(mode,"power-offline")) {
            state.sources[PD_HEATER].failed=1; state.errors[PD_HEATER]=PD_ERR_HEATER_OFFLINE;
        }
    }
    if (mode && (!strcmp(mode,"empty") || !strcmp(mode,"manual-check") || !strcmp(mode,"idle"))) {
        state.map_id=0; state.alert='?'; state.alert_changed=state.alert_cached_at=0;
        state.sources[PD_ALERT]=(Freshness){0};
    }
    pd_history_align(&state.history,pd_sim_time());
    const double wave[]={0.0,0.04,0.09,-0.03,-0.05,0.02,0.06,-0.01,0.1,-0.04,0.08,0.06};
    for (int j=0;j<PD_DAYS;j++) {
        state.history.value[0][j]=39.94+0.007*j+wave[j%12];
        state.history.value[1][j]=43.81-0.009*j+wave[(j+4)%12]*1.6;
    }
    pd_history_current(&state.history,&state.rates);
    state.prior_at=pd_sim_time()-86400;
    state.prior[0]=state.history.value[0][28]; state.prior[1]=state.history.value[1][28];
    // Anchor the schedule fixture to the simulated display date on every run.
    for (i = 0; i < 2; i++) {
        struct tm day; time_t today=pd_sim_time(); localtime_r(&today, &day);
        day.tm_mday += i; day.tm_hour = 12; day.tm_isdst = -1; mktime(&day);
        strftime(state.outages.days[i].date, sizeof(state.outages.days[i].date), "%Y-%m-%d", &day);
    }
    return 1;
}
void pd_network_snapshot(State *s) {
    *s=state; s->alert_busy=busy && !!(last_batch&PD_BIT(PD_ALERT));
    s->heater.busy=busy && !!(last_batch&PD_BIT(PD_HEATER));
}
int pd_network_delay_ms(void) { return network_delay; }
unsigned pd_network_due(int manual) {
    if (manual==PD_CHECK_HEATER) return busy ? 0 : active_prefs.enabled&PD_BIT(PD_HEATER);
    if (manual==PD_CHECK_ALERT) return busy ? 0 : active_prefs.enabled&PD_BIT(PD_ALERT);
    unsigned mask=due; due=0; return manual ? PD_RATES_MASK : mask;
}
void pd_network_recovered(void) { due|=missed; missed=0; }
void pd_network_dispatch(unsigned mask,int connected) {
    assert(mask);
    if (!connected) { offline_batches++; missed|=mask; return; }
    last_batch=mask; batches++; busy=1;
}
int pd_network_busy(void) { return busy; }
static int manual_once;
int pd_network_once(int enable) {
    manual_once=enable && paused && !busy;
    return manual_once;
}
void pd_network_pause(int n,unsigned waiting) {
    manual_once=0;
    paused=n;
    if (n) due|=waiting & ~PD_BIT(PD_ALERT);
}
void pd_network_stop(void) {}
static void tile(int (*handler)(int,int,int),int i) {
    int p=ScreenWidth()<ScreenHeight();
    handler(EVT_POINTERUP,(i%2?3:1)*ScreenWidth()/4,(p?282:224)+(i/2)*(p?225:141));
}
static void options_section(int (*handler)(int,int,int),int i) {
    int p=ScreenWidth()<ScreenHeight();
    handler(EVT_POINTERUP,p?558:760,p?965:704);
    assert(has("НАЛАШТУВАННЯ") && has("Орієнтація") && has("Джерела"));
    tile(handler,i);
}
static void check_taps(int (*handler)(int,int,int),int vertical) {
    int left=vertical?436:626, mid=vertical?430:420;
    int foot=vertical?966:704;
    int count=batches;
    handler(EVT_POINTERUP,70,52);
    handler(EVT_POINTERUP,left-1,60);
    assert(has("ГРАФІК ВІДКЛЮЧЕНЬ") && !has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,38,mid);
    assert(has("ЯКІСТЬ ПОВІТРЯ") && has("EU AQI") && has("PM2.5") && has("PM10") && !has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,vertical?316:427,foot);
    assert(has("EU AQI") && !has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,vertical?427:316,vertical?704:966);
    assert(ScreenWidth()==(vertical?758:1024));
    int paints=detail_paints;
    state.revision++; timer_fn();
    assert(detail_paints==paints);
    state.sources[PD_AIR].failed=1; timer_fn();
    assert(has("ЗАСТАРІЛІ ДАНІ"));
    state.sources[PD_AIR].valid=0; timer_fn();
    assert(has("Немає даних про якість повітря"));
    state.sources[PD_AIR].valid=1; state.sources[PD_AIR].failed=0; timer_fn();
    assert(has("11.2") && has("23.4"));
    handler(EVT_KEYPRESS,IV_KEY_BACK,0); assert(has("ГРАФІК ВІДКЛЮЧЕНЬ"));
    handler(EVT_POINTERUP,ScreenWidth()-18,60);
    assert(has("ГРАФІК ВІДКЛЮЧЕНЬ"));
    handler(EVT_POINTERUP,left,18);
    assert(has("ПОВІТРЯНА ТРИВОГА") && has("08:30") && has("1 год 30 хв") && !has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,300,50);
    assert(has("ПОВІТРЯНА ТРИВОГА"));
    seconds=76; timer_fn();
    assert(has("СТАТУС НЕВІДОМИЙ") && !has("08:30"));
    state.alert_cached_at=pd_sim_time(); state.alert='N'; timer_fn();
    assert(has("Тривогу не зафіксовано"));
    state.sources[PD_ALERT].failed=1; timer_fn();
    assert(has("СТАТУС НЕВІДОМИЙ") && !has("Тривогу не зафіксовано"));
    handler(EVT_POINTERUP,65,foot); assert(has("ГРАФІК ВІДКЛЮЧЕНЬ"));
    options_section(handler,5); assert(has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,ScreenWidth()-180,60); assert(has("СТАТУС НЕВІДОМИЙ") && !has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,300,400);
    assert(has("ГРАФІК ВІДКЛЮЧЕНЬ") && count==batches);
    printf("PASS: clock, air, alert, Sources, rotation, expiry and back (%s)\n",vertical?"portrait":"landscape");
}
static void check_heater(int (*handler)(int,int,int),int vertical) {
    int y=vertical?880:620, mid=ScreenWidth()/2, x=ScreenWidth()-90;
    assert(!connections && !batches && has("Увійдіть до Ariston NET"));
    int full=full_updates;
    cancel_password=1;
    handler(EVT_POINTERUP,mid,y);
    assert(!batches && !login_attempts);
    cancel_password=0;
    handler(EVT_POINTERUP,mid,y);
    assert(login_attempts==1 && batches==1 && last_batch==PD_BIT(PD_HEATER));
    handler(EVT_POINTERUP,mid,y);
    assert(login_attempts==1 && batches==1);
    busy=0; heater_sample(); timer_fn();
    assert(has("52.5°C") && has("60°C") && has("Нагрів"));
    handler(EVT_POINTERUP,100,y);
    handler(EVT_POINTERUP,100,y);
    assert(batches==2 && last_batch==PD_BIT(PD_HEATER));
    busy=0; state.sources[PD_HEATER].failed=1; state.errors[PD_HEATER]=PD_ERR_HEATER_OFFLINE;
    state.revision++; timer_fn();
    assert(has("Дані застаріли") && full_updates==full);
    state.errors[PD_HEATER]=-401; state.revision++; timer_fn();
    assert(has("HTTP 401") && has("для перевірки входу") && !has("Вимкнути бойлер"));
    assert(!has("Увійдіть (401)") && batches==2);
    state.errors[PD_HEATER]=-405; state.heater.failed_step=PD_AR_LIST;
    state.revision++; timer_fn();
    assert(has("HTTP 405 · список бойлерів") && has("Увійти знову") && !has("Вимкнути бойлер"));
    cancel_password=1; handler(EVT_POINTERUP,mid,y);
    assert(login_attempts==1 && batches==2 && state.heater.connected);
    cancel_password=0;
    state.heater.failed_step=PD_AR_READING; state.revision++; timer_fn();
    assert(has("HTTP 405 · показники"));
    handler(EVT_POINTERUP,mid,y);
    assert(login_attempts==2 && batches==3 && !switch_count);
    busy=0; state.errors[PD_HEATER]=0; heater_sample(); state.heater.renewable=1; timer_fn();
    assert(has("Автовхід") && !has("Увійти знову") && !has("HTTP 405"));
    handler(EVT_POINTERUP,x,y);
    assert(!state.heater.connected && batches==3 && full_updates==full);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    assert(has("Увійти") && !has("52.5°C"));
    puts("PASS: heater masked login, cancel, refresh, duplicate taps, partial updates, stale data and logout");
}
static void check_modes(int (*handler)(int,int,int),int vertical) {
    int eco=vertical?238:370, manual=vertical?440:626, boost=vertical?640:883;
    int y=vertical?505:445, yes=vertical?435:640, cy=vertical?435:375;
    int full=full_updates;
    assert(has("ECO") && has("Ручний") && has("BOOST") && has("10 хв"));
    handler(EVT_POINTERUP,manual,y);
    assert(!has("Підтвердити") && !switch_count);
    handler(EVT_POINTERUP,eco,y);
    assert(has("Увімкнути ECO?") && has("Підтвердити"));
    handler(EVT_POINTERUP,eco,y); /* Same-position double tap cancels */
    assert(!switch_count && !has("Підтвердити"));
    handler(EVT_POINTERUP,boost,y);
    assert(has("BOOST до 80°C?"));
    handler(EVT_POINTERUP,boost,cy);
    assert(!has("Підтвердити") && !switch_count);
    handler(EVT_POINTERUP,eco,y); handler(EVT_POINTERUP,yes,cy);
    assert(switch_count==1 && busy && switch_target==PD_HEAT_ECO);
    handler(EVT_POINTERUP,yes,cy);
    assert(switch_count==1 && !has("Підтвердити"));
    busy=0; state.heater.switching=0; state.heater.reading.eco=1;
    state.heater.sample++; timer_fn();
    handler(EVT_POINTERUP,boost,y); handler(EVT_POINTERUP,yes,cy);
    assert(switch_count==2 && switch_target==PD_HEAT_BOOST);
    busy=0; state.heater.switching=0; state.heater.reading.mode=9; state.heater.reading.target=80;
    state.heater.sample++; timer_fn();
    assert(has("80°C") && has("66% від цілі"));
    handler(EVT_POINTERUP,manual,y);
    assert(has("Ручний режим?"));
    state.heater.sample++; timer_fn();
    assert(!has("Підтвердити"));
    handler(EVT_POINTERUP,manual,y); handler(EVT_POINTERUP,yes,cy);
    assert(switch_count==3 && switch_target==PD_HEAT_MANUAL);
    busy=0; state.heater.switching=0; state.heater.reading.mode=1; state.heater.reading.eco=0;
    state.heater.reading.can_boost=0; state.heater.sample++; timer_fn();
    assert(has("BOOST недоступний"));
    handler(EVT_POINTERUP,boost,y); assert(!has("Підтвердити"));
    handler(EVT_POINTERUP,eco,y); seconds+=31; timer_fn();
    assert(!has("Підтвердити"));
    handler(EVT_POINTERUP,eco,y); handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    assert(!has("Підтвердити") && detail_open);
    state.heater.reading.power=0; timer_fn();
    assert(!has("Ручний") && has("Увімкнути бойлер"));
    handler(EVT_POINTERUP,eco,y); assert(!has("Підтвердити"));
    state.heater.reading.power=1; state.sources[PD_HEATER].failed=1;
    state.errors[PD_HEATER]=PD_ERR_HEATER_OFFLINE; timer_fn();
    assert(has("Бойлер офлайн") && !has("ECO") && !has("Ручний"));
    handler(EVT_POINTERUP,eco,y);
    assert(!has("Підтвердити") && switch_count==3 && full_updates==full && !batches);
    puts("PASS: mode buttons, confirmation, cancellation, no duplicate input, offline, unsupported and partial updates");
}
static void check_power(int (*handler)(int,int,int),int vertical) {
    int x=ScreenWidth()-105, y=vertical?435:375, yes=vertical?435:640;
    int full=full_updates;
    assert(detail_open && active_prefs.heater_minutes==60);
    assert(has("10 хв") && has("88% від цілі") && has("До цілі  7.5°C") && has("Вимкнути бойлер"));
    handler(EVT_POINTERUP,x,y);
    assert(has("Скасувати") && has("Так, вимкнути") && !switch_count);
    handler(EVT_POINTERUP,x,y);
    assert(!has("Скасувати") && !switch_count);
    handler(EVT_POINTERUP,x,y);
    seconds=31; timer_fn();
    assert(!has("Скасувати") && !switch_count);
    handler(EVT_POINTERUP,x,y); handler(EVT_POINTERUP,yes,y);
    assert(switch_count==1 && !switch_target && busy && has("Перевірка стану"));
    handler(EVT_POINTERUP,yes,y);
    assert(switch_count==1);
    busy=0; state.heater.switching=0; state.heater.reading.power=0;
    state.heater.sample++; timer_fn();
    assert(has("Увімкнути бойлер") && has("Бойлер вимкнено"));
    handler(EVT_POINTERUP,x,y); handler(EVT_POINTERUP,yes,y);
    assert(switch_count==2 && switch_target);
    busy=0; state.heater.switching=0;
    state.sources[PD_HEATER].failed=1; state.errors[PD_HEATER]=PD_ERR_HEATER_OFFLINE;
    timer_fn();
    assert(has("Дані застаріли") && has("Бойлер офлайн") && !has("Увімкнути бойлер"));
    handler(EVT_POINTERUP,x,y); assert(!has("Скасувати") && switch_count==2);
    state.errors[PD_HEATER]=0; heater_sample(); state.heater.reading.power=-1;
    timer_fn();
    assert(has("Стан живлення невідомий") && !has("Вимкнути бойлер"));
    state.heater.reading.power=1; state.heater.reading.temperature=66; timer_fn();
    assert(has("100% від цілі") && has("Цілі досягнуто"));
    state.heater.reading.has_target=0; timer_fn();
    assert(has("Ціль не задано") && !has("100% від цілі"));
    handler(EVT_POINTERUP,x,y);
    assert(full==full_updates);
    handler(EVT_HIDE,0,0); assert(!detail_open);
    handler(EVT_FOREGROUND,0,0);
    assert(detail_open && !has("Скасувати") && switch_count==2);
    full=full_updates;
    connection=DISCONNECTED; defer_link=1; flags=0;
    handler(EVT_POINTERUP,x,y); handler(EVT_POINTERUP,yes,y);
    assert(!busy && switch_count==2 && full==full_updates);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    assert(!detail_open && active_prefs.heater_minutes==60);
    connection=CONNECTED; seconds+=3; timer_fn();
    assert(switch_count==2);
    puts("PASS: heater confirmation, power state, guard, progress, offline, resume and temporary detail interval");
}
static void check_combinations(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704, x=vertical?395:550;
    int y=vertical?265:230, step=vertical?99:57;
    unsigned previous=0;
    /* A Gray code changes exactly one widget per iteration. */
    for (unsigned n=0;n<64;n++) {
        unsigned hidden=n^(n>>1), change=previous^hidden;
        if (change) {
            int row=0;
            while ((1U<<row)!=change) row++;
            options_section(handler,0);
            handler(EVT_POINTERUP,x,y+row*step);
            handler(EVT_POINTERUP,65,foot);
        }
        assert(!!has("ПОГОДА")==!(hidden&1));
        assert(!!has("PM10")==!(hidden&2));
        assert(!!has("КУРС ВАЛЮТ")==!(hidden&4));
        assert(!!has("ГРАФІК ВІДКЛЮЧЕНЬ")==!(hidden&8));
        assert(!!(active_prefs.enabled & PD_BIT(PD_ALERT))==!(hidden&16));
        assert(!!has("БОЙЛЕР")==!(hidden&32));
        previous=hidden;
    }
    printf("PASS: all 64 widget combinations (%s)\n",vertical?"portrait":"landscape");
}
static void check_settings(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704;
    int x=vertical?395:550, interval=vertical?615:845;
    int y=vertical?265:230, step=vertical?99:57;
    Preferences restored=pd_defaults(60);
    options_section(handler,0);
    assert(has("НАЛАШТУВАННЯ") && has("Віджет"));
    assert(active_prefs.heater_minutes==60);
    for (int m=10;m<=60;m+=10) {
        handler(EVT_POINTERUP,interval,y+5*step);
        assert(active_prefs.heater_minutes==m);
        assert(pd_load_prefs(simulation_dir,&restored) && restored.heater_minutes==m);
    }
    handler(EVT_POINTERUP,x,y);
    handler(EVT_POINTERUP,x,y+2*step);
    assert(!(active_prefs.enabled & (PD_BIT(PD_WEATHER)|PD_RATES_MASK)));
    handler(EVT_POINTERUP,interval,y);
    handler(EVT_POINTERUP,interval,y+step);
    handler(EVT_POINTERUP,interval,y+2*step);
    handler(EVT_POINTERUP,interval,y+3*step);
    handler(EVT_POINTERUP,interval,y+4*step);
    assert(active_prefs.weather_minutes==120 && active_prefs.air_minutes==120);
    assert(active_prefs.outage_minutes==60 && active_prefs.alert_seconds==60 && active_prefs.manual_rates && has("Вручну"));
    handler(EVT_POINTERUP,60,foot);
    assert(!has("ПОГОДА") && !has("КУРС ВАЛЮТ") && has("PM10"));
    handler(EVT_KEYPRESS,IV_KEY_NEXT,0); assert(has("ГРАФІК ВІДКЛЮЧЕНЬ") && has("ДТЕК"));
    handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    options_section(handler,0);
    handler(EVT_POINTERUP,x,y+4*step);
    handler(EVT_POINTERUP,ScreenWidth()-70,50);
    assert(has("НАЛАШТУВАННЯ") && !(active_prefs.enabled & PD_BIT(PD_ALERT)));
    handler(EVT_POINTERUP,vertical?316:427,foot);
    assert(has("НАЛАШТУВАННЯ"));
    assert(pd_load_prefs(simulation_dir,&restored) && restored.orientation==(vertical?2:0));
    assert(restored.enabled==active_prefs.enabled && restored.manual_rates && restored.weather_minutes==120);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    tile(handler,4);
    const int native[]={0,2,3,1};
    for (int i=0;i<4;i++) {
        tile(handler,i);
        assert(orientation==native[i] && ScreenWidth()==(i%2?1024:758));
        assert(pd_load_prefs(simulation_dir,&restored) && restored.orientation==native[i]);
    }
    for (int i=0;i<4;i++) {
        int p=ScreenWidth()==758;
        handler(EVT_POINTERUP,p?316:427,p?965:704);
        assert(orientation==native[i] && has("ОРІЄНТАЦІЯ"));
    }
    handler(EVT_POINTERUP,106,612);
    tile(handler,5);
    assert(has("ДЖЕРЕЛА"));
    handler(EVT_POINTERUP,920,620);
    assert(has("Орієнтація"));
    handler(EVT_POINTERUP,860,630);
    assert(has("Відновити типові") && active_prefs.manual_rates);
    tile(handler,2);
    assert(has("Орієнтація") && active_prefs.manual_rates);
    handler(EVT_POINTERUP,860,630);
    tile(handler,3);
    assert(ScreenWidth()==1024 && active_prefs.enabled==PD_ALL && !active_prefs.manual_rates);
    assert(active_prefs.alert_seconds==60 && active_prefs.outage_minutes==30);
    assert(pd_load_prefs(simulation_dir,&restored) && restored.orientation==1 && restored.enabled==PD_ALL);
    handler(EVT_POINTERUP,60,704);
    assert(has("ПОГОДА") && has("КУРС ВАЛЮТ") && has("PM10"));
    assert(!batches);
    puts("PASS: widget controls, hidden pages, all intervals, orientation, persistence and reset");
}
static void saver_test(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704;
    Preferences loaded;
    options_section(handler,2);
    tile(handler,1);
    options_section(handler,0);
    assert(active_prefs.saver && has("Вручну") && has("120 хв"));
    assert(pd_load_prefs(simulation_dir,&loaded) && loaded.saver);
    assert(strstr(badge_text,"ТРИВОГА"));
    handler(EVT_POINTERUP,65,foot);
    handler(EVT_POINTERUP,ScreenWidth()-180,60);
    assert(has("МАПА ТРИВОГ") && map_draws);
    options_section(handler,2);
    tile(handler,0);
    options_section(handler,0);
    assert(!active_prefs.saver && has("60 хв") && has("Вручну"));
    assert(pd_load_prefs(simulation_dir,&loaded) && !loaded.saver);
    assert(!holds && !batches);
    puts("PASS: saver keeps manual alert check available, settings restored");
}
static void at_minute(int minute) {
    seconds=(minute-600)*60;
    state.sources[PD_OUTAGES]=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
}
static void check_kyiv(int (*handler)(int,int,int),int portrait,int backup) {
    char *board=read_fixture("tests/fixtures/dtek-dec16.json");
    seconds=(int)difftime(pd_iso_time("2026-12-16T11:56:00+02:00"),pd_sim_time());
    state.sources[PD_OUTAGES]=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    assert(pd_parse_dtek(board,"47.1",pd_sim_time(),1,&state.outages));
    free(board);
    strcpy(state.outage_group,"47.1");
    state.revision++; handler(EVT_SHOW,0,0);
    assert(has("КОПІЯ 11:51") && has("Увімкнення о 14:00"));
    handler(EVT_POINTERUP,300,portrait?820:590);
    assert(has("08:00 – 14:00") && has("17:30 – 23:00") && has("ДТЕК · копія") && !has("10:00 – 15:30"));
    if (!backup) {
        char *reply=read_fixture("tests/fixtures/dtek-house.json");
        assert(!pd_dtek_address("",reply,"20",pd_sim_time(),state.outage_group,&state.outages));
        free(reply);
        state.revision++; handler(EVT_SHOW,0,0);
        assert(has("Початок 08:15") && has("Прогноз до 14:00") && !has("копія") && !has("КОПІЯ"));
    }
    puts("PASS: Kyiv GPV47.1 on dashboard and detail page, source time and plan vs reported start");
}
/* 11:51 copy, 11:56 arrival. The old view went blank at 12:22. */
static void check_plan_idle(int (*handler)(int,int,int),int portrait) {
    char *data=read_fixture("tests/fixtures/dtek-dec16.json");
    seconds=(int)difftime(pd_iso_time("2026-12-16T11:56:00+02:00"),pd_sim_time());
    int start=seconds, interval=active_prefs.outage_minutes*60;
    Freshness *f=&state.sources[PD_OUTAGES];
    *f=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    assert(pd_parse_dtek(data,"47.1",pd_sim_time(),1,&state.outages));
    free(data);
    state.revision++; handler(EVT_SHOW,0,0);
    assert(has("КОПІЯ 11:51") && has("Увімкнення о 14:00"));
    seconds=start+26*60; timer_fn(); handler(EVT_SHOW,0,0);
    assert(has("Увімкнення о 14:00") && !has("Немає підтверджених"));
    seconds=start+interval-1; timer_fn();
    handler(EVT_POINTERUP,300,portrait?820:590);
    assert(has("08:00 – 14:00") && has("Увімкнення о 14:00"));
    seconds=start+interval+301; timer_fn();
    assert(has("08:00 – 14:00") && has("План застарів") && !has("Увімкнення о"));
    assert(!has("Немає підтверджених") && has("КОПІЯ 11:51"));
    int pointers=pointer_updates, full=full_updates;
    seconds+=300; timer_fn();
    assert(pointer_updates>pointers && full==full_updates && !has("Увімкнення о"));
    assert(!connections && !batches);
    f->failed=1; state.errors[PD_OUTAGES]=PD_ERR_WIFI; state.revision++; timer_fn();
    assert(has("План застарів") && has("17:30 – 23:00"));
    *f=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    state.outages.copy_at=f->fetched-120;
    state.errors[PD_OUTAGES]=0; state.revision++; timer_fn();
    assert(has("Увімкнення о 14:00") && !has("План застарів"));
    f->failed=1; state.errors[PD_OUTAGES]=PD_ERR_WIFI; state.revision++; timer_fn();
    assert(has("План застарів") && !has("Увімкнення о"));
    handler(EVT_POINTERUP,portrait?680:950,portrait?190:180);
    assert(!has("08:00 – 14:00"));
    handler(EVT_POINTERUP,portrait?560:840,portrait?190:180);
    assert(has("08:00 – 14:00") && !has("Увімкнення о"));
    state.address_verified=0; state.revision++; timer_fn();
    assert(!has("08:00 – 14:00") && !has("План застарів"));
    state.address_verified=1; state.revision++; handler(EVT_SHOW,0,0);
    assert(!connections && !batches);
    /* Quiet hours can span midnight. Never carry the wrong day's slots
       forward, but allow an already published next-day row with a warning. */
    int saved=seconds;
    seconds+=(int)difftime(pd_iso_time("2026-12-17T00:01:00+02:00"),pd_sim_time());
    timer_fn();
    assert(has("2026-12-17") && !has("08:00 – 14:00") && !has("Увімкнення о"));
    OutageDay *next=&state.outages.days[1];
    next->slots[0]=(Slot){0,450,SLOT_OFF};
    next->slots[1]=(Slot){450,1440,SLOT_ON_PLAN};
    next->count=2; strcpy(next->status,"ScheduleApplies");
    state.revision++; timer_fn();
    assert(has("00:00 – 07:30") && has("План застарів") && !has("08:00 – 14:00"));
    assert(!connections && !batches);
    seconds=saved; timer_fn(); handler(EVT_SHOW,0,0);
    assert(has("08:00 – 14:00") && !has("00:00 – 07:30"));
    printf("PASS: %d minute outage interval, warning, pointer, recovery, group and midnight\n",interval/60);
}
static void check_dtek(int (*handler)(int,int,int),int portrait) {
    char *board=read_fixture("tests/fixtures/dtek.json");
    seconds=(int)difftime(pd_iso_time("2026-12-15T19:55:00+02:00"),pd_sim_time());
    state.sources[PD_OUTAGES]=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    assert(pd_parse_dtek(board,"47.1",pd_sim_time(),1,&state.outages));
    strcpy(state.outage_group,"47.1");
    handler(EVT_SHOW,0,0);
    assert(has("Відключення о 21:00"));
    assert(pd_parse_dtek(board,"1.1",pd_sim_time(),1,&state.outages)); free(board);
    strcpy(state.outage_group,"1.1");
    state.revision++;
    detail_text[0]=0;
    timer_fn();
    assert(has("Відключення о 23:00") && !has("Відключення о 21:00"));
    handler(EVT_POINTERUP,300,portrait?820:590);
    assert(has("18:30 – 23:00") && has("23:00 – 24:00") && has("Відключення о 23:00"));
    state.address_verified=0; handler(EVT_SHOW,0,0);
    assert(!has("Відключення о") && !has("23:00 – 24:00"));
    state.address_verified=1; handler(EVT_SHOW,0,0);
    puts("PASS: DTEK 21:00 to 23:00 change on home screen and detail page, stale times hidden");
}
static void compare_timeline(int (*handler)(int,int,int)) {
    unsigned char before[sizeof(screen)];
    memcpy(before,screen,sizeof(screen));
    handler(EVT_SHOW,0,0);
    assert(!memcmp(before,screen,sizeof(screen)));
}
static void check_pointer(int (*handler)(int,int,int),int vertical) {
    int width=ScreenWidth()-56;
    state.outages.published=pd_sim_time()-600*60;
    state.outages.days[0].slots[3].kind=SLOT_POSSIBLE;
    /* Both pages, all three fills, hour lines, endpoints and a backward jump. */
    for (int detail=0;detail<2;detail++) {
        at_minute(0);
        if (detail) handler(EVT_POINTERUP,300,vertical?820:590);
        marker_top=(detail?(vertical?133:120):(vertical?703:464))+108;
        handler(EVT_SHOW,0,0);
        assert(has("ГРАФІК ВІДКЛЮЧЕНЬ"));
        assert(!!has("ДТЕК")==detail);
        for (int m=1;m<=1439;m++) {
            int moved=m*width/1440!=(m-1)*width/1440;
            int boundary=m==210 || m==570 || m==930 || m==1200;
            int old_full=full_updates, old_panels=panel_updates, old_draws=panel_draws;
            int old_pointer=pointer_updates, old_rows=row_updates, old_msgs=messages;
            at_minute(m);
            timer_fn();
            assert(full_updates==old_full && panel_updates==old_panels && panel_draws==old_draws);
            assert(pointer_updates==old_pointer+moved);
            assert(row_updates==old_rows+2*detail*boundary);
            assert(messages==old_msgs+(m<=1200));
            if (boundary || m==1439 || m%121==0) compare_timeline(handler);
        }
        int old_pointer=pointer_updates, old_panels=panel_updates, old_full=full_updates;
        at_minute(0); timer_fn();
        assert(pointer_updates==old_pointer+2 && panel_updates==old_panels && full_updates==old_full);
        compare_timeline(handler);
    }
    int old_pointer=pointer_updates, old_msgs=messages;
    handler(EVT_POINTERUP,vertical?680:950,vertical?190:180);
    at_minute(5); timer_fn();
    assert(pointer_updates==old_pointer && messages==old_msgs);
    handler(EVT_POINTERUP,vertical?560:840,vertical?190:180);
    int old_panels=panel_updates;
    state.sources[PD_OUTAGES].failed=1; timer_fn();
    assert(panel_updates==old_panels+1);
    for (int i=0;i<5;i++) { seconds+=60; timer_fn(); }
    assert(pointer_updates>old_pointer && messages==old_msgs && has("План застарів"));
    compare_timeline(handler);
    at_minute(1439); timer_fn();
    int old_full=full_updates;
    at_minute(1440); timer_fn();
    assert(full_updates==old_full+1 && !holds && !connections && !batches);
    printf("PASS: full day of local pointer updates on home and details (%s), pixel restoration, jumps, tomorrow, stale plan and midnight\n",
           vertical?"portrait":"landscape");
}
static void wifi_case(int (*handler)(int,int,int)) {
    /* The silent connector returns while the OS still reports disconnected.
       Keep one pending batch through CONNECTING and a system settings visit. */
    defer_link=1; flags=NET_WIFI;
    due=PD_ALL & ~PD_BIT(PD_ALERT) & ~PD_BIT(PD_HEATER); timer_fn();
    assert(!batches && !offline_batches && connections==1 && next_ms==1000);
    seconds=2; timer_fn();
    assert(!batches && !offline_batches && connections==1);
    connection=CONNECTING; seconds=5; timer_fn();
    assert(!batches && !offline_batches && connections==1);
    handler(EVT_HIDE,0,0); assert(!timer_fn);
    connection=DISCONNECTED; flags=NET_WIFI|NET_WIFIREADY;
    handler(EVT_NET_CONNECTED,0,0); assert(!timer_fn);
    handler(EVT_FOREGROUND,0,0);
    assert(last_batch==(PD_ALL & ~PD_BIT(PD_ALERT) & ~PD_BIT(PD_HEATER)) && batches==1 && connections==1 && pings==1);
    busy=0; timer_fn();
    handler(EVT_POINTERUP,595,704);
    assert(last_batch==PD_RATES_MASK && batches==2 && connections==1);
    busy=0; timer_fn();

    /* A failed join expires once. An eventual link event replays the
       missed requests immediately without another prompt. */
    flags=-1; handler(EVT_NET_DISCONNECTED,0,0);
    seconds=20; due=PD_BIT(PD_WEATHER)|PD_BIT(PD_OUTAGES); timer_fn();
    assert(connections==2 && batches==2 && !offline_batches);
    seconds=36; timer_fn();
    assert(offline_batches==1 && missed && next_ms>1000);
    connection=CONNECTED; handler(EVT_NET_CONNECTED,0,0);
    assert(next_ms==100);
    timer_fn();
    assert(last_batch==(PD_BIT(PD_WEATHER)|PD_BIT(PD_OUTAGES)));
    assert(batches==3 && connections==2 && !missed);
    busy=0; timer_fn();
    int errors[]={6,7,28,35,60,-503,PD_ERR_LOGIN};
    for (int i=0;i<PD_PROVIDERS;i++) {
        state.sources[i].failed=1;
        state.errors[i]=errors[i];
    }
    options_section(handler,5);
    assert(has("Є зв’язок") && has("DNS (6)") && has("З’єднання (7)") && has("Тайм-аут (28)"));
    assert(has("TLS (35)") && has("Сертифікат (60)") && has("HTTP 503"));
    state.errors[PD_WEATHER]=PD_ERR_CA;
    state.errors[PD_AIR]=PD_ERR_DATA;
    state.errors[PD_OUTAGES]=PD_ERR_WIFI;
    state.revision++; timer_fn();
    assert(has("Немає CA-файлу") && has("Формат даних") && has("Немає Wi-Fi"));
    puts("PASS: delayed Wi-Fi, saved profile, timeout, foreground and network event recovery, source errors");
}
static void test_light(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704, toggle=vertical?620:860;
    int night=vertical?238:195, automatic=vertical?363:270;
    int slider=vertical?746:1012;
    Preferences saved;
    assert(!light_changes && !light_on && !active_prefs.light_auto);
    handler(EVT_POINTERUP,vertical?558:760,foot);
    tile(handler,1);
    assert(has("ЕКРАН ТА ПІДСВІТКА") && has("3%"));
    handler(EVT_POINTERUP,toggle,night);
    assert(active_prefs.night && inverted_frames && !light_changes);
    /* A missing brightness sample does not disable the schedule. */
    light_level=INT_MIN;
    handler(EVT_POINTERUP,toggle,automatic);
    assert(active_prefs.light_auto && !light_changes);
    handler(EVT_POINTERUP,toggle,automatic);
    assert(!active_prefs.light_auto && !light_changes);
    light_level=41;
    handler(EVT_POINTERUP,toggle,automatic);
    assert(active_prefs.light_auto && !light_on && !light_changes);
    assert(pd_load_prefs(simulation_dir,&saved) && saved.night && saved.light_auto);
    seconds=8*3600-60; timer_fn(); assert(!light_on);
    seconds+=60; timer_fn(); assert(light_on && light_level==3);
    int writes=light_changes;
    seconds+=60; timer_fn(); assert(light_changes==writes);
    handler(EVT_POINTERUP,slider-42,vertical?753:510);
    assert(light_level==4 && pd_load_prefs(simulation_dir,&saved) && saved.brightness==4);
    handler(EVT_POINTERUP,slider-110,vertical?753:510);
    assert(light_level>50 && pd_load_prefs(simulation_dir,&saved) && light_level==saved.brightness);
    handler(EVT_POINTERUP,slider-20-5*(vertical?62:72)+10,vertical?753:510);
    assert(pd_load_prefs(simulation_dir,&saved) && light_level==saved.brightness);
    handler(EVT_HIDE,0,0); assert(!light_on && light_level==41);
    handler(EVT_FOREGROUND,0,0); assert(light_on && light_level==saved.brightness);
    handler(EVT_POINTERUP,toggle,automatic);
    assert(!active_prefs.light_auto && !light_on && light_level==41);
    light_on=1; light_level=37;
    handler(EVT_POINTERUP,toggle,automatic);
    assert(light_on && light_level==saved.brightness);
    seconds=14*3600-60; timer_fn(); assert(light_on);
    seconds+=60; timer_fn(); assert(!light_on);
    handler(EVT_BACKGROUND,0,0); assert(light_on && light_level==37);
    handler(EVT_FOREGROUND,0,0); assert(!light_on);
    handler(EVT_POINTERUP,vertical?695:961,vertical?622:430);
    assert(active_prefs.light_end==5 && light_on);
    seconds+=5*60; timer_fn(); assert(!light_on);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0); assert(has("НАЛАШТУВАННЯ"));
    handler(EVT_POINTERUP,64,foot);
    assert(!batches && !holds && !connections);
    puts("PASS: night mode, 18:00 start, midnight off, schedule editing, foreground restoration");
}
static void test_manual_light(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704, y=vertical?753:510, toggle=250;
    int x=vertical?620:860, schedule=vertical?363:270;
    int minus=vertical?385:596, plus=vertical?696:956;
    int left=vertical?426:642, right=vertical?653:909;
    Preferences saved;
    handler(EVT_POINTERUP,vertical?558:760,foot);
    tile(handler,1);
    assert(has("Яскравість") && has("Вкл") && has("3%") && !light_on);
    int full=full_updates, panels=detail_paints;
    handler(EVT_POINTERUP,minus,y);
    assert(!light_changes);
    handler(EVT_POINTERUP,toggle,y);
    assert(light_on && light_level==3 && has("Викл"));
    handler(EVT_POINTERUP,plus,y);
    assert(light_on && light_level==4 && !active_prefs.light_auto);
    handler(EVT_POINTERUP,minus,y); assert(light_level==3);
    handler(EVT_POINTERUP,left,y); assert(light_level==3);
    handler(EVT_POINTERUP,right,y); assert(light_level==100);
    int writes=light_changes;
    handler(EVT_POINTERUP,plus,y); assert(light_changes==writes);
    assert(pd_load_prefs(simulation_dir,&saved) && saved.brightness==100);

    /* Dragging previews brightness on every distinct touch move. */
    handler(EVT_POINTERDOWN,left,y); assert(light_on && light_level==3);
    handler(EVT_POINTERMOVE,(left+right)/2,y);
    assert(light_level==51 || light_level==52);
    assert(pd_load_prefs(simulation_dir,&saved) && saved.brightness==100);
    handler(EVT_POINTERDRAG,left-35,y); assert(light_level==3);
    handler(EVT_POINTERCANCEL,0,0); assert(light_level==100);
    handler(EVT_POINTERDOWN,right,y);
    handler(EVT_POINTERMOVE,left+30,y); assert(light_level>3 && light_level<100);
    handler(EVT_POINTERUP,left-30,y); assert(light_level==3);
    assert(pd_load_prefs(simulation_dir,&saved) && saved.brightness==3);
    handler(EVT_POINTERUP,toggle,y); assert(!light_on);
    handler(EVT_POINTERUP,plus,y);
    assert(!light_on && pd_load_prefs(simulation_dir,&saved) && saved.brightness==4);
    handler(EVT_POINTERUP,toggle,y); assert(light_on && light_level==4);
    assert(full_updates==full && detail_paints==panels);
    handler(EVT_POINTERUP,64,foot); assert(light_on && light_level==4);
    seconds=60; timer_fn(); assert(light_on && light_level==4);
    handler(EVT_HIDE,0,0); assert(!light_on && light_level==41);
    handler(EVT_FOREGROUND,0,0);
    /* Old brightness settings can be enabled but physically dark. */
    light_on=1; light_level=2;
    handler(EVT_POINTERUP,vertical?558:760,foot);
    tile(handler,1);
    assert(has("Вкл"));
    writes=light_changes;
    handler(EVT_POINTERUP,minus,y); handler(EVT_POINTERUP,plus,y);
    assert(writes==light_changes && light_level==2);
    handler(EVT_POINTERUP,toggle,y); assert(light_on && light_level==4);
    handler(EVT_HIDE,0,0); assert(!light_on);
    handler(EVT_FOREGROUND,0,0);
    /* A light switched on from the device itself is adjustable too. */
    light_on=1; light_level=34;
    handler(EVT_POINTERUP,vertical?558:760,foot);
    tile(handler,1);
    handler(EVT_POINTERUP,plus,y); assert(light_on && light_level==5);
    handler(EVT_POINTERUP,x,schedule); assert(!light_on && active_prefs.light_auto);
    handler(EVT_POINTERUP,toggle,y); assert(light_on && light_level==5);
    handler(EVT_POINTERUP,plus,y); assert(light_on && light_level==6);
    seconds+=60; timer_fn(); assert(light_on);
    handler(EVT_POINTERUP,toggle,y); assert(!light_on);
    seconds=8*3600; timer_fn(); assert(light_on && light_level==6);
    handler(EVT_POINTERUP,toggle,y); assert(!light_on);
    handler(EVT_POINTERUP,plus,y); assert(!light_on);
    seconds+=60; timer_fn(); assert(!light_on);
    handler(EVT_POINTERUP,toggle,y); assert(light_on && light_level==7);
    seconds=14*3600; timer_fn(); assert(!light_on);
    assert(!batches && !holds && !connections);
    puts("PASS: manual frontlight, immediate steps and drag, 3-100%, schedule overrides, no full refresh");
}
static void test_light_readback(int (*handler)(int,int,int),int vertical) {
    int y=vertical?753:510, plus=vertical?696:956, minus=vertical?385:596;
    int sx=vertical?620:860, sy=vertical?363:270, x=250;
    handler(EVT_POINTERUP,vertical?558:760,vertical?965:704);
    tile(handler,1);
    seconds=8*3600; timer_fn();
    assert(!strcmp(schedule_caption,"Вимкнено") && !strcmp(light_caption,"Вкл"));
    for (light_mode=1;light_mode<=5;light_mode++) {
        /* Enabling during the active window is the reported failure path. */
        handler(EVT_POINTERUP,sx,sy);
        assert(light_on && active_prefs.light_auto);
        assert(!strcmp(schedule_caption,"Увімкнено"));
        assert(!strcmp(light_caption,"Викл"));
        int initial=light_level, switches=switch_writes;
        int before=light_changes;
        handler(EVT_POINTERUP,90,y);
        char expected[128];
        snprintf(expected,sizeof(expected),"Enabled = %d\nState = %d\nPocketDash = %d%%",
                 GetFrontlightEnabled(),GetFrontlightState(),initial);
        assert(!strcmp(light_info,expected) && before==light_changes);
        handler(EVT_POINTERUP,plus,y);
        assert(light_on && light_level==initial+1);
        handler(EVT_POINTERUP,minus,y);
        assert(light_on && light_level==initial && switches==switch_writes);
        int left=vertical?426:642, right=vertical?653:909;
        handler(EVT_POINTERDOWN,right,y); assert(light_on && light_level==100);
        handler(EVT_POINTERMOVE,left,y); assert(light_on && light_level==3);
        handler(EVT_POINTERUP,left,y);
        seconds+=60; timer_fn();
        assert(!strcmp(light_caption,"Викл") && !strcmp(schedule_caption,"Увімкнено"));
        handler(EVT_POINTERUP,x,y); assert(!light_on && !strcmp(light_caption,"Вкл"));
        int writes=light_changes;
        handler(EVT_POINTERUP,plus,y); assert(!light_on && writes==light_changes);
        handler(EVT_POINTERUP,x,y); assert(light_on && light_level==4 && !strcmp(light_caption,"Викл"));
        handler(EVT_POINTERUP,plus,y); assert(light_on && light_level==5);
        /* Long Home switches the lamp off independently of PocketDash. */
        light_on=0; writes=light_changes;
        if (light_mode%2) {
            handler(EVT_CONFIGCHANGED,0,0);
            assert(!strcmp(light_caption,"Вкл"));
        }
        handler(EVT_POINTERUP,minus,y);
        assert(!light_on && light_changes==writes && !strcmp(light_caption,"Вкл"));
        handler(EVT_POINTERUP,x,y); assert(light_on && light_level==4);
        handler(EVT_POINTERUP,sx,sy);
        assert(!active_prefs.light_auto && !light_on && light_level==41);
        assert(!strcmp(schedule_caption,"Вимкнено") && !strcmp(light_caption,"Вкл"));
        /* Same behavior with the scheduler disabled. */
        handler(EVT_POINTERUP,x,y); assert(light_on && light_level==4);
        handler(EVT_POINTERUP,plus,y); assert(light_on && light_level==5);
        handler(EVT_POINTERUP,minus,y); assert(light_on && light_level==4);
        handler(EVT_POINTERUP,x,y); assert(!light_on && !strcmp(light_caption,"Вкл"));
        handler(EVT_HIDE,0,0); handler(EVT_FOREGROUND,0,0);
        assert(!light_on && light_level==41);
    }
    light_mode=0;
    assert(!connections && !holds && !batches);
    puts("PASS: frontlight readback errors, live +/- and slider, schedule captions, Home and release");
}
static void test_charts(int (*handler)(int,int,int),int vertical) {
    handler(EVT_POINTERUP,vertical?300:800,vertical?560:200);
    assert(has("Історія НБУ") && has("06.12 – 12.12"));
    int full=full_updates;
    handler(EVT_POINTERUP,vertical?683:935,vertical?422:372);
    assert(has("13.11 – 12.12"));
    handler(EVT_POINTERUP,112,vertical?560:550);
    assert(has("39.9400") && has("43.7300"));
    handler(EVT_POINTERUP,vertical?550:810,vertical?422:372);
    assert(has("06.12 – 12.12") && full==full_updates);
    state.history.value[0][26]=0; state.revision++; timer_fn();
    assert(has("Дані 6/7") && full==full_updates);
    assert(!batches && !connections);
    puts("PASS: rate chart 7/30 switching, shared selection, visible gaps, no network or full update");
}
static void test_drain(int (*handler)(int,int,int)) {
    charging=1; seconds=600; timer_fn();
    options_section(handler,5); assert(has("Заряджання"));
    charging=0; seconds=720; battery=56; timer_fn();
    assert(has("вимірювання 0 з 30"));
    seconds+=29*60; battery=55; timer_fn(); assert(has("29 з 30"));
    seconds=720+6*3600+1800; battery=35; timer_fn();
    assert(has("3.23 в.п./год") && strstr(footer_text,"~11 год"));
    seconds+=60; battery=36; timer_fn();
    assert(has("вимірювання 0 з 30") && !has("3.23 в.п./год") && !strstr(footer_text,"~"));
    assert(!batches && !connections && !holds);
    puts("PASS: charging, unplug, 30-minute warmup, 56 to 35 in 6.5h, gauge recovery");
}
static void manual_check(int (*handler)(int,int,int),int vertical) {
    int x=ScreenWidth()-70;
    assert(!batches && !connections && has("ГРАФІК ВІДКЛЮЧЕНЬ"));
    handler(EVT_POINTERUP,x,55);
    assert(last_batch==PD_BIT(PD_ALERT) && batches==1 && busy && holds && has("ГРАФІК ВІДКЛЮЧЕНЬ"));
    handler(EVT_POINTERUP,x,55); assert(batches==1);
    handler(EVT_POINTERUP,x-120,55);
    assert(has("МАПА ТРИВОГ") && !map_draws && batches==1);
    state.alert='A'; state.alert_cached_at=pd_sim_time(); state.alert_changed=pd_sim_time()-5400;
    state.sources[PD_ALERT]=(Freshness){pd_sim_time(),pd_monotonic(),0,1};
    state.map_id=1; busy=0; seconds=1; timer_fn();
    assert(map_draws && has("ПОВІТРЯНА ТРИВОГА") && has("1 год 30 хв"));
    seconds=76; timer_fn();
    assert(has("ЗАСТАРІЛИЙ ЗНІМОК") && !has("1 год 30 хв") && has("СТАТУС НЕВІДОМИЙ"));
    handler(EVT_POINTERUP,x,55); assert(batches==2 && has("МАПА ТРИВОГ"));
    busy=0; state.map_id=0; state.map_error=PD_ERR_DATA;
    state.alert_cached_at=pd_sim_time(); state.alert='N'; timer_fn();
    assert(has("Мапа недоступна") && has("Тривогу не зафіксовано"));
    handler(EVT_POINTERUP,vertical?440:595,vertical?970:704);
    assert(batches==3 && !(last_batch&PD_BIT(PD_ALERT)));
    busy=0; handler(EVT_HIDE,0,0); handler(EVT_FOREGROUND,0,0); assert(batches==3);
    puts("PASS: widget refresh only, no auto requests, duplicate taps, map, expiry, partial failure, resume");
}
static TapoState sample;
static int device_paused,tapo_calls[5];
int tapo_start(const char *dir) {
    (void)dir;
    const char *mode=getenv("PD_PREVIEW_MODE");
    device_paused=1;
    if (mode && (!strncmp(mode,"devices",7) || !strcmp(mode,"quiet-test"))) {
        int denied=!strcmp(mode,"devices-denied");
        sample.signed_in=!denied && strcmp(mode,"devices-setup")!=0;
        for (int i=0;i<2;i++) {
            TapoDevice *d=&sample.devices[i];
            strcpy(d->ip,i?"192.168.1.42":"192.168.1.41");
            d->protocol=i?TAP_AES:TAP_TPAP;
            d->probed=1; d->sample=1; d->valid=sample.signed_in;
            if (denied) {
                d->probed=0; d->error=TAP_DENIED;
                d->tpap_http=d->klap_http=403; d->aes_http=200;
            }
            d->on=1; d->brightness=65; d->milliwatts=183400;
            d->today_wh=1260; d->month_wh=16450;
            d->fetched=pd_sim_time(); d->checked=pd_monotonic();
        }
    }
    return 1;
}
void tapo_stop(void) {}
void tapo_pause(int value) { device_paused=value; }
void tapo_logout(void) { memset(&sample,0,sizeof(sample)); }
int tapo_address(int i,const char *ip) {
    assert(!sample.signed_in && !device_paused && i>=0 && i<2);
    strcpy(sample.devices[i].ip,ip); sample.revision++; return 1;
}
int tapo_login(const char *mail,const char *password) {
    assert(!strcmp(mail,"sim@example.invalid") && !strcmp(password,"sim-pass"));
    sample.signed_in=1; return 1;
}
void tapo_snapshot(TapoState *out) { *out=sample; }
int tapo_dispatch(int i,TapoAction a,int online) {
    assert(online && !device_paused && a.kind>=0 && a.kind<=TAP_LEVEL);
    tapo_calls[a.kind]++;
    TapoDevice *d=&sample.devices[i];
    if (a.kind==TAP_PROBE) {
        assert(!sample.signed_in && *d->ip);
        d->probed=1; d->protocol=i?TAP_AES:TAP_KLAP;
    } else {
        assert(sample.signed_in);
        d->valid=1;
    }
    if (a.kind==TAP_POWER) d->on=a.value;
    if (a.kind==TAP_LEVEL) d->brightness=a.value;
    d->checked=pd_monotonic(); d->error=0;
    d->sample++; d->fetched=pd_sim_time(); sample.revision++;
    return 1;
}
/* A refresh must keep its meaning when stale data becomes fresh between
   two taps, including a fast response under an E Ink redraw. */
static void check_device_refresh(int (*handler)(int,int,int),int vertical) {
    const int left[]={vertical?108:138,vertical?480:644};
    const int right[]={vertical?276:376,vertical?648:882};
    const int row=vertical?752:543,foot=vertical?966:704;
    const int both=vertical?480:601;
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_READ]==2);
    int initial=power_prompts;
    for (int i=0;i<TAP_COUNT;i++) {
        sample.devices[i].checked=pd_monotonic()-150;
        sample.revision++; timer_fn();
        assert(has("Оновити стан"));
        int reads=tapo_calls[TAP_READ];
        unsigned other=sample.devices[1-i].sample;
        for (int k=0;k<2;k++) {
            handler(EVT_POINTERDOWN,left[i],row);
            handler(EVT_POINTERUP,left[i],row);
            timer_fn(); timer_fn();
            assert(power_prompts==initial);
            assert(tapo_calls[TAP_READ]==reads+k+1);
            assert(sample.devices[1-i].sample==other);
        }
        /* Expired readings may only be refreshed, never switched. */
        sample.devices[i].checked=pd_monotonic()-150;
        sample.revision++; timer_fn();
        handler(EVT_POINTERUP,right[i],row);
        timer_fn(); timer_fn();
        assert(tapo_calls[TAP_READ]==reads+2 && power_prompts==initial);
        sample.devices[i].error=TAP_OFFLINE;
        sample.revision++; timer_fn();
        handler(EVT_POINTERUP,left[i],row);
        timer_fn(); timer_fn();
        assert(tapo_calls[TAP_READ]==reads+3 && !sample.devices[i].error);
        assert(power_prompts==initial && !tapo_calls[TAP_POWER] && !tapo_calls[TAP_LEVEL]);
    }
    int reads=tapo_calls[TAP_READ];
    handler(EVT_POINTERUP,both,foot); handler(EVT_POINTERUP,both,foot);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_READ]==reads+2 && power_prompts==initial);
    handler(EVT_POINTERUP,right[0],row);
    assert(power_prompts>initial);
    handler(EVT_POINTERUP,left[1],row);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_READ]==reads+3);
    handler(EVT_POINTERUP,right[1],row);
    handler(EVT_POINTERUP,both,foot);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_READ]==reads+5);
    handler(EVT_POINTERUP,right[1],row);
    handler(EVT_POINTERUP,right[1],row);
    timer_fn(); timer_fn();
    assert(!tapo_calls[TAP_POWER] && !tapo_calls[TAP_LEVEL]);
    assert(sample.devices[0].on && sample.devices[1].on);
    for (int i=0;i<TAP_COUNT;i++) {
        const int yes_x=i?(vertical?565:764):(vertical?193:259);
        const int yes_y=vertical?511:372;
        sample.devices[i].on=0; sample.revision++; timer_fn();
        int before=tapo_calls[TAP_READ];
        handler(EVT_POINTERUP,right[i],row);
        handler(EVT_POINTERUP,left[i],row);
        timer_fn(); timer_fn();
        assert(tapo_calls[TAP_READ]==before+1 && !sample.devices[i].on);
        handler(EVT_POINTERUP,yes_x,yes_y);
        timer_fn(); timer_fn();
        assert(!tapo_calls[TAP_POWER] && !tapo_calls[TAP_LEVEL]);
        handler(EVT_POINTERUP,right[i],row);
        seconds+=31;
        handler(EVT_POINTERUP,yes_x,yes_y);
        timer_fn(); timer_fn();
        assert(!tapo_calls[TAP_POWER] && !sample.devices[i].on);
    }
    puts("PASS: Tapo card and footer refresh, stale and offline recovery, repeat taps and cancellation");
}
static void check_devices_page(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704,power=vertical?757:538;
    assert(has("ЛАМПА") && has("РОЗЕТКА") && has("БОЙЛЕР"));
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_READ]==2 && !device_paused);
    handler(EVT_POINTERUP,vertical?283:397,vertical?660:471);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_LEVEL]==1 && sample.devices[0].brightness==70);
    handler(EVT_POINTERUP,vertical?648:882,power);
    assert(has("Скасувати") && !tapo_calls[TAP_POWER]);
    handler(EVT_POINTERUP,vertical?648:882,power);
    assert(!tapo_calls[TAP_POWER]);
    handler(EVT_POINTERUP,vertical?648:882,power);
    handler(EVT_POINTERUP,vertical?565:764,vertical?511:372);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_POWER]==1 && !sample.devices[1].on);
    seconds+=15; timer_fn(); timer_fn(); assert(tapo_calls[TAP_LIVE]==1);
    handler(EVT_POINTERUP,vertical?428:752,vertical?872:631);
    seconds+=30; timer_fn(); assert(tapo_calls[TAP_LIVE]==1);
    handler(EVT_POINTERUP,vertical?428:752,vertical?872:631);
    timer_fn(); timer_fn();
    seconds+=300; timer_fn(); timer_fn();
    assert(tapo_calls[TAP_LIVE]==1 && has("Відновити"));
    handler(EVT_POINTERUP,260,187); assert(detail_open && device_paused);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0); assert(!detail_open && !device_paused && has("ЛАМПА"));
    handler(EVT_POINTERUP,60,foot); assert(device_paused && has("БОЙЛЕР"));
    seconds+=120; timer_fn(); assert(tapo_calls[TAP_LIVE]==1);
    handler(EVT_POINTERUP,vertical?153:205,foot);
    int tools=vertical?872:631,login=vertical?628:916;
    handler(EVT_POINTERUP,login,tools);
    assert(!sample.signed_in && has("Ввести IP") && has("Увійти"));
    handler(EVT_POINTERUP,180,power);
    handler(EVT_POINTERUP,vertical?545:750,power);
    handler(EVT_POINTERUP,vertical?428:752,tools);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_PROBE]==2 && has("Увійти"));
    cancel_password=1; handler(EVT_POINTERUP,login,tools);
    assert(!sample.signed_in);
    cancel_password=0; handler(EVT_POINTERUP,login,tools);
    assert(sample.signed_in);
    timer_fn(); timer_fn();
    assert(tapo_calls[TAP_READ]>=4 && tapo_calls[TAP_POWER]==1);
    handler(EVT_POINTERUP,login,tools);
    handler(EVT_POINTERUP,180,power);
    handler(EVT_POINTERUP,login,tools);
    assert(!sample.signed_in);
    timer_fn(); timer_fn(); timer_fn(); timer_fn();
    assert(sample.signed_in && tapo_calls[TAP_PROBE]==3 && tapo_calls[TAP_POWER]==1);
    puts("PASS: sign-in visible on initial setup and auto-check before keyboard");
    handler(EVT_HIDE,0,0); assert(device_paused && !timer_fn);
    handler(EVT_FOREGROUND,0,0); assert(!device_paused && timer_fn);
    puts("PASS: Tapo IP entry, password masking, cancellation, sign-in and pause");
    puts("PASS: devices navigation, brightness, power confirmation, foreground metering, boiler and home");
}

static void quiet_pending(int (*handler)(int,int,int)) {
    /* A silent join that is still waiting for DHCP when midnight arrives. */
    seconds=14*3600-2;
    defer_link=1;
    due=PD_BIT(PD_AIR);
    timer_fn();
    assert(!batches && connections==1 && next_ms==1000);
    handler(EVT_POINTERUP,ScreenWidth()-70,60);
    int attempts=connections, keep_awake=holds;
    seconds+=2;
    timer_fn();
    assert(paused && next_ms==60000);
    connection=CONNECTED;
    handler(EVT_NET_CONNECTED,0,0);
    timer_fn();
    assert(!pings && !batches && connections==attempts && holds==keep_awake && next_ms==60000);
    seconds+=7*3600;
    timer_fn();
    assert(!paused && pings==1 && batches==1 && last_batch==PD_BIT(PD_AIR));
    puts("PASS: midnight cancels a pending join and manual alert, morning resumes only the due read");
}
static void quiet_test(int (*handler)(int,int,int),int vertical) {
    int foot=vertical?965:704, refresh=vertical?480:601;
    int toggle=vertical?620:860, auto_y=vertical?363:270;
    handler(EVT_POINTERUP,vertical?558:760,foot);
    tile(handler,3);
    assert(has("ПАУЗА ОНОВЛЕНЬ") && has("07:00") && has("Увімкнено"));
    handler(EVT_POINTERUP,toggle,auto_y);
    assert(!active_prefs.quiet_enabled);
    handler(EVT_POINTERUP,toggle,auto_y);
    int w=vertical?62:72, right=ScreenWidth()-32;
    int y=vertical?495:356;
    handler(EVT_POINTERUP,right-6*w-w/2,y);
    handler(EVT_POINTERUP,right-w/2,y);
    Preferences saved;
    assert(pd_load_prefs(simulation_dir,&saved) && saved.quiet_enabled && saved.quiet_start==1385);
    handler(EVT_POINTERUP,right-4*w-w/2,y);
    handler(EVT_POINTERUP,right-2*w-w/2,y);
    assert(active_prefs.quiet_start==0 && active_prefs.quiet_end==420);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    assert(has("НАЛАШТУВАННЯ"));
    handler(EVT_POINTERUP,60,foot);
    seconds=14*3600-60; timer_fn();
    assert(!paused);
    int queries=link_queries, before=holds;
    due=PD_BIT(PD_WEATHER)|PD_BIT(PD_OUTAGES);
    seconds+=60; timer_fn();
    assert(paused && strstr(footer_text,"Пауза до 07:00"));

    handler(EVT_POINTERUP,vertical?153:205,foot);
    assert(device_paused);
    handler(EVT_HIDE,0,0); handler(EVT_FOREGROUND,0,0);
    assert(paused && device_paused);
    for (int i=1;i<420;i++) {
        seconds+=60; timer_fn();
        assert(next_ms==60000 && !connections && !pings && !batches && !holds);
    }
    assert(!tapo_calls[TAP_READ] && link_queries==queries && holds==before);
    seconds+=60; timer_fn();
    assert(!paused && !device_paused && !strstr(footer_text,"Пауза до"));
    assert(connections==1 && batches==1 && last_batch==(PD_BIT(PD_WEATHER)|PD_BIT(PD_OUTAGES)));
    assert(tapo_calls[TAP_READ]==2 && !tapo_calls[TAP_POWER] && !tapo_calls[TAP_LEVEL]);
    busy=0; seconds+=17*3600; timer_fn();
    assert(paused && device_paused && !manual_once);
    handler(EVT_POINTERUP,refresh,foot);
    assert(tapo_calls[TAP_READ]==4 && !tapo_calls[TAP_POWER] && !tapo_calls[TAP_LEVEL]);
    assert(paused && device_paused && !manual_once);
    handler(EVT_POINTERUP,vertical?108:138,vertical?752:543);
    assert(tapo_calls[TAP_READ]==5 && !tapo_calls[TAP_POWER] && !tapo_calls[TAP_LEVEL]);
    handler(EVT_POINTERUP,60,foot);
    handler(EVT_POINTERUP,refresh,foot);
    assert(manual_once && paused && batches==2 && last_batch==PD_ALL && next_ms==1000);
    handler(EVT_KEYPRESS,IV_KEY_OK,0); assert(batches==2);
    busy=0; timer_fn();
    assert(!manual_once && paused && next_ms==60000);
    int silent=pings;
    seconds+=3600; timer_fn();
    assert(pings==silent && batches==2 && next_ms==60000 && tapo_calls[TAP_READ]==5);
    handler(EVT_POINTERUP,ScreenWidth()-70,60);
    assert(manual_once && batches==3 && last_batch==PD_BIT(PD_ALERT));
    busy=0; timer_fn(); assert(!manual_once && paused);
    options_section(handler,0);
    handler(EVT_POINTERUP,vertical?395:550,vertical?265:230);
    handler(EVT_KEYPRESS,IV_KEY_OK,0);
    assert(manual_once && batches==4 && last_batch==(PD_ALL&~PD_BIT(PD_WEATHER)));
    handler(EVT_HIDE,0,0); assert(paused && !manual_once && !timer_fn);
    puts("PASS: 420 silent minutes, morning resume, manual widget/alert/Tapo reads, no repeat, no commands");
}
static EfView mock_ef;
static int ef_reads,ef_writes,ef_paused;
int ef_start(const char *dir,const char *ca) {
    (void)dir; (void)ca;
    const char *mode=getenv("PD_PREVIEW_MODE");
    ef_paused=1;
    mock_ef.linked=mode && !strncmp(mode,"ecoflow",7) && strcmp(mode,"ecoflow-setup") && strcmp(mode,"ecoflow-test");
    mock_ef.eu=1; mock_ef.saved=mock_ef.linked;
    return 1;
}
void ef_pause(int pause) { ef_paused=pause; }
void ef_stop(void) { assert(ef_paused); }
void ef_snapshot(EfView *s) { *s=mock_ef; }
int ef_login(const char *a,const char *s,int eu) {
    assert(!strcmp(a,"testAccess") && !strcmp(s,"testSecret") && !ef_paused);
    mock_ef.linked=mock_ef.saved=1; mock_ef.eu=eu;
    return 1;
}
int ef_river_login(const char *m,const char *p) {
    assert(!strcmp(m,"sim@example.invalid") && !strcmp(p,"sim-pass") && !ef_paused);
    mock_ef.river_app=mock_ef.river_saved=1;
    mock_ef.revision++;
    return 1;
}
void ef_river_logout(void) {
    assert(mock_ef.river_app && !ef_writes);
    mock_ef.river_app=mock_ef.river_saved=0;
    mock_ef.station[1]=(EfStation){0}; mock_ef.revision++;
}
void ef_logout(void) { memset(&mock_ef,0,sizeof(mock_ef)); }
int ef_dispatch(EfAction a,int online) {
    assert(mock_ef.linked && !ef_paused && (!paused || (manual_once && a.target==EF_READ)) && online);
    if (a.target<0) ef_reads++;
    else {
        EfStation *s=&mock_ef.station[a.target];
        assert(s->sample==a.sample && s->ac!=a.enabled && !s->error);
        s->ac=a.enabled; ef_writes++;
    }
    for (int i=0;i<2;i++) {
        EfStation *s=&mock_ef.station[i];
        const char *mode=getenv("PD_PREVIEW_MODE");
        if (i==EF_RIVER && mock_ef.river_app) {
            *s=(EfStation){.percent=68,.input=-1,.output=-1,.ac=-1,.flow=EF_UNKNOWN,
                           .fetched=pd_sim_time(),.checked=pd_monotonic(),.sample=1};
            continue;
        }
        if (i==EF_RIVER && mode && (!strcmp(mode,"ecoflow-error") || !strncmp(mode,"ecoflow-river",13))) {
            s->error=EF_DENIED; s->code=1006;
            continue;
        }
        if (!s->sample) s->ac=!i;
        s->sample++; s->checked=pd_monotonic(); s->fetched=pd_sim_time();
        s->percent=i?64:86; s->flow=i?EF_DISCHARGE:EF_CHARGE;
        s->input=i?0:956; s->output=i?38:218;
        s->controllable=1;
    }
    mock_ef.revision++;
    return 1;
}
static void eco_preview(int (*handler)(int,int,int),int p,const char *mode) {
    int foot=p?965:704,rx=p?475:600;
    connection=CONNECTED;
    handler(EVT_POINTERUP,p?153:205,foot);
    assert(has("EcoFlow") && has("Ariston Velis"));
    handler(EVT_POINTERUP,ScreenWidth()-60,167);
    assert(!ef_paused && device_paused);
    if (!strcmp(mode,"ecoflow-setup")) { assert(has("Підключити EcoFlow")); return; }
    int test=!strcmp(mode,"ecoflow-test");
    if (test) {
        timer_fn(); assert(!ef_reads && has("Підключити EcoFlow"));
        handler(EVT_POINTERUP,ScreenWidth()-86,155);
        handler(EVT_POINTERUP,ScreenWidth()/2,p?642:505);
        assert(mock_ef.linked && !mock_ef.eu);
    }
    timer_fn(); timer_fn();
    assert(has("Ключі збережено") && has("Видалити ключі"));
    assert(ef_reads==1 && has("DELTA 3 Max") && has("RIVER 2 Max") && has("86%"));
    if (!strcmp(mode,"ecoflow-error") || !strncmp(mode,"ecoflow-river",13)) {
        assert(has("Дані · 1006") && has("EcoFlow обмежив доступ") && has("Вимкнути AC"));
        assert(!has("Увімкнути AC") && !has("64%") && !has("Перевірте ключі"));
        assert(has("Вхід RIVER") && !ef_writes);
        if (!strcmp(mode,"ecoflow-error")) return;
        int xx=p?604:892, yy=p?889:626;
        handler(EVT_POINTERUP,xx,yy);
        assert(has("Продовжити") && has("лише перегляд") && !ef_writes);
        if (!strcmp(mode,"ecoflow-river-login")) return;
        cancel_password=1;
        handler(EVT_POINTERUP,ScreenWidth()/2,p?642:505);
        assert(!mock_ef.river_app && ef_reads==1 && !ef_writes);
        cancel_password=0;
        handler(EVT_POINTERUP,xx,yy);
        handler(EVT_POINTERUP,ScreenWidth()/2,p?642:505);
        timer_fn(); timer_fn();
        assert(mock_ef.river_app && ef_reads==2 && has("68%") && has("Вийти з RIVER") &&
               has("Вимкнути AC") && !has("Увімкнути AC") && !ef_writes);
        if (!strcmp(mode,"ecoflow-river")) return;
        handler(EVT_POINTERUP,xx,yy);
        assert(has("Так, вийти") && !has("Так, увімкнути"));
        handler(EVT_KEYPRESS,IV_KEY_BACK,0);
        assert(mock_ef.river_app && !ef_writes);
        handler(EVT_POINTERUP,xx,yy);
        handler(EVT_POINTERUP,ScreenWidth()/2,p?642:505);
        timer_fn(); timer_fn();
        assert(!mock_ef.river_app && mock_ef.linked && has("Вхід RIVER") && ef_reads==3 && !ef_writes);
        puts("PASS: RIVER consent, canceled password, read-only account, separate logout and DELTA preserved");
        return;
    }
    assert(has("64%"));
    if (test) {
        handler(EVT_POINTERUP,ScreenWidth()-86,155);
        assert(has("Так, видалити") && mock_ef.saved);
        handler(EVT_POINTERUP,ScreenWidth()-86,155);
        assert(has("Видалити ключі") && mock_ef.saved && !ef_writes);
    }
    int x=p?604:394,y=p?516:626,yesx=p?385:252,yesy=p?397:441;
    if (!strcmp(mode,"ecoflow-confirm")) handler(EVT_POINTERUP,x,y);
    if (!test) return;
    handler(EVT_POINTERUP,x,y); assert(has("Так, вимкнути"));
    handler(EVT_POINTERUP,rx,foot); timer_fn();
    assert(!ef_writes && ef_reads==2 && !has("Так, вимкнути"));
    handler(EVT_POINTERUP,yesx,yesy); timer_fn(); assert(!ef_writes);
    handler(EVT_POINTERUP,x,y); handler(EVT_KEYPRESS,IV_KEY_BACK,0);
    assert(!ef_writes && !has("Так, вимкнути") && !ef_paused);
    handler(EVT_POINTERUP,x,y); seconds+=31; timer_fn(); handler(EVT_POINTERUP,yesx,yesy);
    assert(!ef_writes && !has("Так, вимкнути"));
    handler(EVT_POINTERUP,x,y); handler(EVT_POINTERUP,yesx,yesy); timer_fn();
    assert(ef_writes==1 && !mock_ef.station[0].ac && !mock_ef.station[1].ac);
    handler(EVT_POINTERUP,p?604:895,p?883:626);
    assert(has("Так, увімкнути"));
    handler(EVT_POINTERUP,p?385:750,p?779:441); timer_fn();
    assert(ef_writes==2 && mock_ef.station[1].ac && !mock_ef.station[0].ac);
    seconds=599; timer_fn(); assert(ef_reads==2);
    seconds++; timer_fn(); assert(ef_reads==3);
    handler(EVT_HIDE,0,0); assert(ef_paused);
    handler(EVT_FOREGROUND,0,0); assert(!ef_paused && ef_reads==4);
    handler(EVT_POINTERUP,x,y); handler(EVT_POINTERUP,yesx,yesy);
    seconds=14*3600; timer_fn(); assert(paused && ef_paused && ef_writes==2);
    handler(EVT_POINTERUP,rx,foot); timer_fn(); assert(ef_reads==5 && paused && ef_paused && !manual_once);
    seconds+=600; timer_fn(); assert(ef_reads==5 && ef_writes==2);
    seconds+=7*3600-600; timer_fn(); assert(!ef_paused && ef_reads==6 && ef_writes==2);
    handler(EVT_KEYPRESS,IV_KEY_BACK,0); assert(ef_paused && has("ЛАМПА"));
    handler(EVT_POINTERUP,65,foot); seconds+=1200; timer_fn(); assert(ef_reads==6);
    puts("PASS: EcoFlow masked setup, per-station confirmation, manual refresh, 10-minute polling, Back, quiet hours and no background work");
}
void InkViewMain(int (*handler)(int,int,int)) {
    const char *path=getenv("PD_PREVIEW_PATH"); const char *mode=getenv("PD_PREVIEW_MODE");
    setenv("TZ","Europe/Kyiv",1);tzset();
    output=fopen(path?path:"build/pocketdash-preview.svg","wb");assert(output);
    if (mode && !strcmp(mode,"idle")) network_delay=60000;
    handler(EVT_INIT, 0, 0);
    if (mode && !strcmp(mode,"idle")) {
        assert(next_ms==60000 && !holds);
        for (int m=1;m<=15;m++) { seconds=m*60; timer_fn(); assert(next_ms==60000); }
        assert(clock_updates==15 && pointer_updates==10 && !badge_updates);
        assert(!holds && !connections && !batches && !header_refreshes);
        puts("PASS: 15 minutes without alerts, one minute timer, no idle sleep holds");
    }
    if (mode && !strcmp(mode,"meter")) {
        seconds=60*60+60*8; battery=73;
        state.requests=12; state.alert_checks=1; state.transfer_seconds=8.7;
        options_section(handler,5);
        assert(has("За 1 год 08 хв") && has("АКБ 76% → 73%") && has("Спроб Wi-Fi 0"));
        assert(!batches && !holds);
        puts("PASS: session battery reading without extra network calls or wake requests");
    }
    if (mode && !strcmp(mode,"wifi")) wifi_case(handler);
    if (mode && !strcmp(mode,"test")) {
        assert(timer_fn && next_ms==30000 && !holds);
        due=PD_BIT(PD_AIR); seconds=30; timer_fn();
        assert(connections==1 && connection==CONNECTED && batches==1 && next_ms==1000);
        assert(!clock_updates && !pointer_updates && !badge_updates && holds==1 && longest_hold==2);
        busy=0; seconds=31; timer_fn();
        assert(connection==CONNECTED && next_ms==29000 && holds==1);
        seconds=60; connection=CONNECTED; due=PD_BIT(PD_AIR); timer_fn();
        assert(pointer_updates==1 && clock_updates==1 && batches==2 && connections==1);
        busy=0; seconds=61; timer_fn();
        assert(connection==CONNECTED && connections==1);
        seconds=76; timer_fn();
        assert(clock_updates==1 && badge_updates==1 && pointer_updates==1 && !header_refreshes);
        handler(EVT_POINTERUP,595,704); assert(batches==3);
        busy=0; timer_fn();
        handler(EVT_HIDE,0,0); assert(!timer_fn);
        handler(EVT_FOREGROUND,0,0); assert(timer_fn && connection==CONNECTED && connections==1);
        puts("PASS: Wi-Fi reuse, manual tap, idle timers, partial pointer and alert expiry");
    }
    int portrait = getenv("PD_PREVIEW_PORTRAIT") != NULL;
    if (portrait) handler(EVT_POINTERUP, 427, 704);
    if (mode && !strcmp(mode,"restore")) {
        portrait=1;
        assert(ScreenWidth()==758 && active_prefs.weather_minutes==120);
        assert(has("ПОГОДА") && has("ГРАФІК ВІДКЛЮЧЕНЬ"));
        assert(!has("PM10") && !has("КУРС ВАЛЮТ"));
        puts("PASS: startup restores portrait, hidden widgets and refresh period");
    }
    assert(ScreenWidth() == (portrait ? 758 : 1024));
    if (mode && (!strcmp(mode,"kyiv") || !strcmp(mode,"kyiv-copy")))
        check_kyiv(handler,portrait,!strcmp(mode,"kyiv-copy"));
    if (mode && !strcmp(mode,"dtek")) check_dtek(handler,portrait);
    if (mode && (!strcmp(mode,"plan30") || !strcmp(mode,"plan60"))) check_plan_idle(handler,portrait);
    if (mode && !strncmp(mode,"ecoflow",7)) eco_preview(handler,portrait,mode);
    if (mode && !strncmp(mode,"devices",7)) {
        connection=CONNECTED;
        handler(EVT_POINTERUP,portrait?153:205,portrait?965:704);
        if (!strcmp(mode,"devices-test")) check_devices_page(handler,portrait);
        else if (!strcmp(mode,"devices-refresh-test")) check_device_refresh(handler,portrait);
        else {
            timer_fn(); timer_fn();
            if (!strcmp(mode,"devices-confirm"))
                handler(EVT_POINTERUP,portrait?648:882,portrait?752:543);
        }
    }
    if (mode && (!strcmp(mode,"heater") || !strcmp(mode,"heater-login") || !strcmp(mode,"heater-test") || !strncmp(mode,"power-",6) || !strncmp(mode,"modes-",6))) {
        handler(EVT_POINTERUP,ScreenWidth()-70,portrait?437:425);
        assert(has("ARISTON NET"));
        if (!strcmp(mode,"heater-test")) check_heater(handler,portrait);
        if (!strcmp(mode,"modes-test")) check_modes(handler,portrait);
        if (!strcmp(mode,"power-test")) check_power(handler,portrait);
        if (!strcmp(mode,"modes-confirm")) handler(EVT_POINTERUP,ScreenWidth()-105,portrait?505:445);
        if (!strcmp(mode,"power-confirm")) handler(EVT_POINTERUP,ScreenWidth()-105,portrait?435:375);
    }
    else if (mode && !strcmp(mode,"quiet-pending")) quiet_pending(handler);
    else if (mode && !strcmp(mode,"quiet-test")) quiet_test(handler,portrait);
    else if (mode && !strcmp(mode,"quiet")) {
        handler(EVT_POINTERUP,portrait?558:760,portrait?965:704);
        tile(handler,3);
    }
    else if (mode && !strcmp(mode,"manual-check")) manual_check(handler,portrait);
    else if (mode && !strcmp(mode,"test-display")) test_light(handler,portrait);
    else if (mode && !strcmp(mode,"manual-light")) test_manual_light(handler,portrait);
    else if (mode && !strcmp(mode,"light-readback")) test_light_readback(handler,portrait);
    else if (mode && !strcmp(mode,"test-charts")) test_charts(handler,portrait);
    else if (mode && !strcmp(mode,"test-drain")) test_drain(handler);
    else if (mode && !strcmp(mode,"pointer-night")) {
        handler(EVT_POINTERUP,portrait?558:760,portrait?965:704);
        tile(handler,1);
        handler(EVT_POINTERUP,portrait?620:860,portrait?238:195);
        handler(EVT_POINTERUP,64,portrait?965:704);
        assert(active_prefs.night && !light_changes);
        check_pointer(handler,portrait);
    }
    else if (mode && !strcmp(mode,"pointer")) check_pointer(handler,portrait);
    else if (mode && !strcmp(mode,"saver-test")) saver_test(handler,portrait);
    else if (mode && !strcmp(mode,"combinations")) check_combinations(handler,portrait);
    else if (mode && !strcmp(mode,"options-test")) check_settings(handler,portrait);
    else if (mode && !strcmp(mode,"rotation")) options_section(handler,4);
    else if (mode && !strcmp(mode,"widgets")) options_section(handler,0);
    else if (mode && !strcmp(mode,"saver")) options_section(handler,2);
    else if (mode && (!strcmp(mode,"settings") || !strcmp(mode,"saver-settings"))) handler(EVT_POINTERUP,portrait?558:760,portrait?965:704);
    else if (mode && !strcmp(mode,"light-on")) {
        handler(EVT_POINTERUP,portrait?558:760,portrait?965:704);
        tile(handler,1);
        handler(EVT_POINTERUP,250,portrait?753:510);
        assert(light_on && !active_prefs.light_auto);
    }
    else if (mode && !strcmp(mode,"taps")) check_taps(handler,portrait);
    else if (mode && !strcmp(mode,"air")) handler(EVT_POINTERUP,300,420);
    else if (mode && (!strcmp(mode,"alert") || !strcmp(mode,"stale") || !strcmp(mode,"alert-night"))) {
        if (!strcmp(mode,"alert-night")) {
            handler(EVT_POINTERUP,portrait?558:760,portrait?965:704);
            tile(handler,1);
            handler(EVT_POINTERUP,portrait?620:860,portrait?238:195);
        }
        if (!strcmp(mode,"stale")) seconds=1200;
        handler(EVT_POINTERUP,ScreenWidth()-190,60);
    }
    else if (mode && (!strcmp(mode,"display") || !strcmp(mode,"night") || !strcmp(mode,"charts"))) {
        int foot=portrait?965:704;
        handler(EVT_POINTERUP,portrait?558:760,foot);
        tile(handler,1);
        handler(EVT_POINTERUP,portrait?620:860,portrait?363:270);
        if (strcmp(mode,"display")) handler(EVT_POINTERUP,portrait?620:860,portrait?238:195);
        if (!strcmp(mode,"charts")) {
            handler(EVT_POINTERUP,64,foot);
            handler(EVT_POINTERUP,portrait?300:800,portrait?560:200);
            handler(EVT_POINTERUP,portrait?683:935,portrait?422:372);
        } else if (!strcmp(mode,"night")) handler(EVT_POINTERUP,64,foot);
    }
    else if (mode && !strcmp(mode, "weather")) handler(EVT_POINTERUP, 250, 200);
    else if (mode && !strcmp(mode, "rates")) handler(EVT_POINTERUP, portrait ? 300 : 800, portrait ? 560 : 200);
    else if (mode && !strcmp(mode, "tomorrow")) handler(EVT_POINTERUP, portrait ? 680 : 950, portrait ? 760 : 520);
    else if (mode && !strcmp(mode,"outage")) handler(EVT_POINTERUP,300,portrait?820:590);
    else if (mode && !strcmp(mode,"info")) options_section(handler,5);
    handler(EVT_SHOW, 0, 0);
    int w = ScreenWidth(), h = ScreenHeight();
    FillArea(0, h, w, 44, BLACK); text_color = WHITE;
    { ifont f = {18, "Arial"}; font = &f; DrawTextRect(16, h + 8, w - 32, 30, "ДЕМО    /    Усі показники та статус тривоги умовні", 0); }
    handler(EVT_EXIT, 0, 0); assert(GetOrientation() == 0);
    if (mode && !strcmp(mode,"test-display")) assert(light_on && light_level==37);
    if (mode && !strcmp(mode,"manual-light")) assert(light_on && light_level==34);
    char path_prefs[128];
    snprintf(path_prefs,sizeof(path_prefs),"%s/preferences.json",simulation_dir);
    unlink(path_prefs); assert(!rmdir(simulation_dir));
    fputs("</svg>\n", output); fclose(output);
}
