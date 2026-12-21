/* Included by ui.c so the dashboard and the device page share one InkView
   timer, keyboard and Wi-Fi connection lifecycle. */
#include "tapo.h"
static void tick(void);
static void redraw(void);
static void sync_batch(int manual);
static double connection_time(void);
static TapoState devices;
static int device_open,device_ready,device_parent,device_live=1,device_confirm=-1;
static unsigned tapo_wait;
static TapoAction requests[TAP_COUNT],confirmed;
static double action_deadline[TAP_COUNT],confirm_deadline,next_watts,idle_limit;
static char account[256],secret[256],address[16];
static int editing,login_after_check;
static void tapo_email(char *input);
enum { METER_PERIOD=15, STATUS_AGE=120, LIVE_WINDOW=300 };

static Box boiler_row(void) {
    Box b=detail_box();
    b.h=layout==&portrait?142:102;
    return b;
}
static Box eco_link(void) {
    Box b=boiler_row();
    return (Box){b.x+b.w-148,b.y,148,b.h};
}
static Box tapo_bar(void) {
    Box b=detail_box();
    int h=layout==&portrait?124:76;
    return (Box){b.x,b.y+b.h-h,b.w,h};
}
static Box tapo_card(int i) {
    Box b=boiler_row();
    b.y+=b.h+10; b.h=tapo_bar().y-b.y-10;
    b.w=(b.w-10)/2; b.x+=i*(b.w+10);
    return b;
}
static Box tapo_actions(int i) {
    Box b=tapo_card(i);
    int h=layout==&portrait?68:50;
    return (Box){b.x+16,b.y+b.h-h-15,b.w-32,h};
}
static Box split_box(Box b,int right) {
    b.w=(b.w-10)/2; b.x+=right*(b.w+10);
    return b;
}
/* Keep reads, power requests and confirmations in disjoint touch areas.
   Their positions must not change when a new reading arrives. */
static Box tapo_refresh(int i) { return split_box(tapo_actions(i),0); }
static Box tapo_switch(int i) { return split_box(tapo_actions(i),1); }
static Box tapo_yes(int i) {
    Box b=tapo_card(i);
    return (Box){b.x+(b.w-232)/2,b.y+(layout==&portrait?198:116),232,layout==&portrait?58:48};
}
static Box level_box(void) {
    Box b=tapo_actions(0);
    b.y-=b.h+(layout==&portrait?26:12);
    return b;
}
static Box level_track(void) {
    Box b=level_box();
    b.y-=layout==&portrait?78:52;
    b.h=layout==&portrait?72:49;
    return b;
}
static Box tapo_button(int right) {
    Box b=tapo_bar();
    int w=layout==&portrait?204:172;
    return (Box){b.x+b.w-2*(w+12)+right*(w+12),b.y+(b.h-50)/2,w,50};
}
static int device_fresh(const TapoDevice *d) {
    double age=pd_monotonic()-d->checked;
    return d->valid && !d->error && age>=0 && age<STATUS_AGE;
}
static int working(int i) {
    return devices.devices[i].busy || (tapo_wait & (1u<<i));
}
static const char *problem(int err) {
    switch (err) {
    case TAP_WIFI:return "Немає Wi-Fi";
    case TAP_OFFLINE:return "Поза мережею";
    case TAP_PROTOCOL:return "Невідома відповідь";
    case TAP_DENIED:return "Доступ заборонено";
    case TAP_UNSUPPORTED:return "Інший режим TPAP";
    case TAP_CRYPTO:return "TPAP недоступний";
    case TAP_LOCKED:return "Вхід заблоковано";
    case TAP_AUTH:return "Перевірте вхід у Tapo";
    case TAP_SESSION:return "Сеанс завершено";
    case TAP_DATA:return "Помилка даних";
    case TAP_MODEL:return "Інша модель за цією IP";
    case TAP_CHANGED:return "Пристрій змінився";
    case TAP_UNCONFIRMED:return "Зміну не підтверджено";
    case TAP_EXPIRED:return "Перевірте стан";
    default:return "Помилка Tapo";
    }
}
static void boiler_summary(const State *s,double now) {
    Box b=boiler_row();
    button(eco_link(),"EcoFlow  ›",0);
    b.w-=158;
    panel(b,"БОЙЛЕР    /    Ariston Velis");
    Box row={b.x+12,b.y+30,b.w-24,b.h-31};
    const Freshness *f=&s->sources[PD_HEATER];
    const HeaterReading *r=&s->heater.reading;
    if (!visible(PD_HEATER) || !f->valid) {
        center(row,1,BLACK,!visible(PD_HEATER)?"Увімкніть бойлер у меню «Опції»":
            s->heater.busy?"Оновлення…":f->failed?"Немає даних  ·  Деталі  ›":"Увійти в Ariston NET  ›");
        return;
    }
    char temp[32]="—",target[32]="—",at[32],label[96];
    if (!r->no_temperature) format_temp(temp,sizeof(temp),r->temperature);
    if (r->has_target) format_temp(target,sizeof(target),r->target);
    stamp(f->fetched,"%H:%M",at);
    int col=row.w/4,mode=pd_heater_current_mode(r);
    center((Box){row.x,row.y,col,row.h},3,BLACK,temp);
    snprintf(label,sizeof(label),"Ціль  %s",target);
    center((Box){row.x+col,row.y,col,row.h},6,BLACK,label);
    center((Box){row.x+2*col,row.y+row.h/2-26,col,30},1,BLACK,
           fresh(s,PD_HEATER,now)?heat_label(r):"Застаріло");
    center((Box){row.x+2*col,row.y+row.h/2+4,col,25},0,BLACK,mode<0?"Розклад":mode_name(mode));
    snprintf(label,sizeof(label),layout==&portrait?"%s  ›":"%s    Деталі  ›",at);
    center((Box){row.x+3*col,row.y,col,row.h},1,BLACK,label);
}
static void metric_line(Box b,const char *name,int wh) {
    char value[64]="—";
    if (wh>=0) snprintf(value,sizeof(value),"%.3f кВт·год",wh/1000.);
    line(b.x,b.y,b.x+b.w,b.y);
    center((Box){b.x,b.y,b.w/3,b.h},1,BLACK,name);
    center((Box){b.x+b.w/3,b.y,b.w*2/3,b.h},6,BLACK,value);
}
static void draw_device(int i) {
    Box b=tapo_card(i),actions=tapo_actions(i),track=level_track(),level=level_box();
    const TapoDevice *d=&devices.devices[i];
    int tall=layout==&portrait,ok=device_fresh(d),busy=working(i);
    char value[96]="—",at[32]="",label[136];
    panel(b,i?"РОЗЕТКА    /    Tapo P115":"ЛАМПА    /    Tapo L530");
    const char *protocol=d->protocol==TAP_KLAP?"KLAP":d->protocol==TAP_AES?"AES":d->protocol==TAP_TPAP?"TPAP":"";
    const char *ip=*d->ip?d->ip:"IP не вказано";
    if (!devices.signed_in) {
        center((Box){b.x,b.y+47,b.w,50},2,BLACK,ip);
        const char *info=busy?"Перевірка…":d->error?problem(d->error):
                         d->probed?"З’єднання є":*d->ip?"Перевірте з’єднання":"Введіть місцеву IP-адресу";
        center((Box){b.x,b.y+b.h/2-29,b.w,40},6,BLACK,info);
        const char *hint=d->error==TAP_DENIED?"Tapo  ·  Сторонні сервіси":
            d->error==TAP_UNSUPPORTED?"TPAP  ·  Перевірте сумісність":
            d->error==TAP_CRYPTO?"Бракує функцій OpenSSL":
            d->error==TAP_LOCKED?"Зачекайте перед новим входом":
            d->error?"Перевірте Wi-Fi та адресу":d->probed?protocol:
            i?"Потужність та енергія":"Живлення та яскравість";
        center((Box){b.x,b.y+b.h/2+11,b.w,30},0,BLACK,busy?"Без пароля":hint);
        if (!busy && d->error && d->error!=TAP_WIFI && (d->klap_http || d->tpap_http || d->aes_http)) {
            snprintf(label,sizeof(label),"HTTP   KLAP %d   TPAP %d   AES %d",d->klap_http,d->tpap_http,d->aes_http);
            center((Box){b.x,b.y+b.h/2+42,b.w,26},0,BLACK,label);
        }
        button(actions,*d->ip?"Змінити IP":"Ввести IP",0);
        return;
    }
    if (d->valid) stamp(d->fetched,"%H:%M:%S",at);
    const char *status=!*d->ip?"IP не вказано":d->error?problem(d->error):!d->probed?"IP не перевірено":
        !d->valid?"Немає даних":!ok?"Застаріло":d->on?"Увімкнено":"Вимкнено";
    if (busy && requests[i].kind!=TAP_LIVE) status="Оновлення…";
    snprintf(label,sizeof(label),"%s%s%s",status,*at?"   ·   ":"",at);
    center((Box){b.x,b.y+(tall?52:36),b.w,32},1,BLACK,label);
    if (device_confirm==i) {
        Box yes=tapo_yes(i);
        snprintf(label,sizeof(label),"%s %s?",confirmed.value?"Увімкнути":"Вимкнути",i?"розетку":"лампу");
        center((Box){b.x,yes.y-(tall?72:46),b.w,40},2,BLACK,label);
        button(yes,confirmed.value?"Так, увімкнути":"Так, вимкнути",1);
        center((Box){b.x,yes.y+yes.h+(tall?42:26),b.w,30},0,BLACK,"Підтвердження діє 30 с");
        button(tapo_refresh(i),"Оновити стан",0);
        button(tapo_switch(i),"Скасувати",0);
        return;
    }
    if (d->valid) {
        if (!i) snprintf(value,sizeof(value),"%d%%",d->brightness);
        else if (d->milliwatts>=0) snprintf(value,sizeof(value),"%.1f Вт",d->milliwatts/1000.);
    }
    int top=b.y+(tall?100:69);
    center((Box){b.x,top,b.w,track.y-top-23},5,BLACK,value);
    center((Box){b.x,track.y-26,b.w,25},0,BLACK,!ok?"Останній показник":
           i?(d->milliwatts<0?"Немає показника Вт":device_live && !quiet?"Кожні 15 с  ·  пауза після 5 хв":"Потужність  ·  пауза"):"Яскравість");
    if (!i) {
        int mid=track.y+track.h/2;
        rect(track.x,mid-10,track.w,20);
        if (d->valid) fill(track.x+3,mid-7,(track.w-6)*d->brightness/100,14,BLACK);
        if (quiet) center(level,0,BLACK,"Лише перегляд");
        else if (ok && d->on) {
            button(split_box(level,0),"− 5%",0);
            button(split_box(level,1),"+ 5%",0);
        } else center(level,0,BLACK,ok?"Увімкніть лампу для зміни":"Перевірте стан лампи");
    } else {
        metric_line((Box){actions.x,track.y,actions.w,level.y-track.y},"Сьогодні",d->today_wh);
        metric_line((Box){actions.x,level.y,actions.w,level.h},"Місяць",d->month_wh);
    }
    if (!*d->ip) center(actions,0,BLACK,"Вийдіть із Tapo для зміни IP");
    else if (tapo_requires_login(d->error)) center(actions,0,BLACK,"Вийдіть із Tapo");
    else {
        button(tapo_refresh(i),d->probed?"Оновити стан":"Перевірити IP",0);
        if (!quiet && ok && d->probed) button(tapo_switch(i),d->on?"Вимкнути":"Увімкнути",!d->on);
        else center(tapo_switch(i),0,BLACK,"Недоступно");
    }
}
static void draw_tapo_bar(void) {
    Box b=tapo_bar(),first=tapo_button(0);
    int ready=devices.devices[0].probed || devices.devices[1].probed;
    int signed_in=devices.signed_in;
    fill(b.x,b.y,b.w,b.h,WHITE); rect(b.x,b.y,b.w,b.h);
    int half=b.y+b.h/2;
    text(b.x+14,half-27,first.x-b.x-20,30,6,BLACK,"%s",signed_in?"Tapo  ·  Локальна мережа":"Підключення Tapo");
    int login_error=signed_in && (tapo_requires_login(devices.devices[0].error) || tapo_requires_login(devices.devices[1].error));
    int checking=working(0) || working(1);
    const char *hint=quiet?"Лише ручне оновлення":login_error?"Вийдіть і повторіть вхід":!device_ready?"Модуль недоступний":signed_in?"«Оновити» перевіряє Tapo":
        checking?(login_after_check?"Вхід після перевірки":"Перевірка без пароля"):
        ready?"Автовхід на цій книзі":
        *devices.devices[0].ip || *devices.devices[1].ip?"Вхід після перевірки IP":"Спочатку введіть IP";
    text(b.x+14,half+5,first.x-b.x-20,26,0,BLACK,"%s",hint);
    button(first,signed_in?(device_live?"Пауза вимірів":"Відновити"):"Перевірити",0);
    button(tapo_button(1),signed_in?"Вийти з Tapo":"Увійти",!signed_in && ready && !checking);
}
static void devices_draw(const State *s,double now) {
    Box b=detail_box();
    fill(b.x,b.y,b.w,b.h,WHITE);
    tapo_snapshot(&devices);
    boiler_summary(s,now); draw_device(0); draw_device(1); draw_tapo_bar();
}

static void forget_entry(void) {
    pd_wipe(account,sizeof(account)); pd_wipe(secret,sizeof(secret));
}
static void wake_devices(void) {
    if (active && page==DEVICES) {
        ClearTimer(tick); SetHardTimer("PocketDash",tick,80);
    }
}
static void queue_device(int i,TapoAction a) {
    if (!device_ready || !device_open || working(i) || pd_quiet_at(&config.prefs,wall_now())) return;
    requests[i]=a;
    action_deadline[i]=connection_time()+12;
    tapo_wait|=1u<<i;
    if (a.kind!=TAP_LIVE) wake_devices();
}
/* Per-card and footer refresh share this read-only path. */
static void queue_status(int i) {
    const TapoDevice *d=&devices.devices[i];
    if (!*d->ip || (devices.signed_in && (tapo_requires_login(d->error)))) return;
    int kind=devices.signed_in && d->probed ? TAP_READ : TAP_PROBE;
    queue_device(i,(TapoAction){kind,0,0});
}
static void check_devices(void) {
    device_confirm=-1; idle_limit=connection_time()+LIVE_WINDOW;
    tapo_snapshot(&devices);
    for (int i=0;i<TAP_COUNT;i++) queue_status(i);
    devices_draw(&shown,pd_monotonic()); update(detail_box());
}
static void devices_open(int opened) {
    if (opened==device_open) return;
    device_open=opened; login_after_check=0;
    device_confirm=-1; tapo_wait=0; next_watts=0;
    tapo_pause(!opened);
    if (!opened) {
        forget_entry();
        if (!waiting) connect_until=0;
        return;
    }
    idle_limit=connection_time()+LIVE_WINDOW;
    if (config.prefs.saver) device_live=0;
    tapo_snapshot(&devices);
    if (devices.signed_in) for (int i=0;i<TAP_COUNT;i++) {
        if (devices.devices[i].probed && !tapo_requires_login(devices.devices[i].error))
            queue_device(i,(TapoAction){TAP_READ,0,0});
    }
}
static void devices_send(void) {
    for (int i=0;i<TAP_COUNT;i++) if (tapo_wait&(1u<<i)) {
        TapoAction a=requests[i];
        tapo_wait&=~(1u<<i);
        int expired=a.kind>=TAP_POWER && connection_time()>action_deadline[i];
        if (!expired && tapo_dispatch(i,a,wifi_online)) continue;
        if (page==DEVICES) { draw_device(i); update(tapo_card(i)); }
        if (a.kind>=TAP_POWER) Message(ICON_ERROR,"Tapo","Команду скасовано. Оновіть стан.",2500);
    }
}
static int live_enabled(void) {
    TapoDevice *d=&devices.devices[TAP_PLUG];
    return device_open && device_live && devices.signed_in && device_confirm!=TAP_PLUG &&
           d->valid && !d->error && d->milliwatts>=0;
}
static int device_delay(int delay) {
    if (!device_open) return delay;
    TapoState latest;
    tapo_snapshot(&latest);
    if (devices.revision!=latest.revision) return 100;
    if (working(0) || working(1)) { BanSleep(2); return 1000; }
    double now=connection_time();
    if (live_enabled() && idle_limit-now<delay/1000.) delay=(int)((idle_limit-now)*1000);
    if (live_enabled() && next_watts-now<delay/1000.) delay=(int)((next_watts-now)*1000);
    if (device_confirm>=0 && confirm_deadline-now<delay/1000.) delay=(int)((confirm_deadline-now)*1000);
    for (int i=0;i<TAP_COUNT;i++) if (device_fresh(&devices.devices[i])) {
        double left=STATUS_AGE-(pd_monotonic()-devices.devices[i].checked);
        if (left<delay/1000.) delay=(int)(left*1000);
    }
    return delay;
}
static void start_tapo_login(void) {
    login_after_check=0; forget_entry();
    OpenKeyboard("Tapo  ·  Email",account,sizeof(account)-1,KBD_ENTEXT,tapo_email);
}
static int was_fresh[TAP_COUNT];
static void device_tick(const State *s,double now,int changed) {
    TapoState prev=devices;
    tapo_snapshot(&devices);
    double clock=connection_time();
    int idle=device_live && devices.signed_in && clock>=idle_limit;
    if (idle) {
        device_live=0;
        if (requests[1].kind==TAP_LIVE) tapo_wait&=~(1u<<1);
    }
    if (changed || memcmp(&s->heater,&shown.heater,sizeof(Heater)) ||
        s->sources[PD_HEATER].fetched!=shown.sources[PD_HEATER].fetched) {
        boiler_summary(s,now); update(boiler_row());
    }
    for (int i=0;i<TAP_COUNT;i++) {
        TapoDevice *d=&devices.devices[i];
        int expired=device_confirm==i && (clock>=confirm_deadline || !device_fresh(d) ||
                                          confirmed.sample!=d->sample || confirmed.value==d->on);
        if (expired) device_confirm=-1;
        int fresh_now=device_fresh(d);
        if (i==TAP_PLUG && (d->sample!=prev.devices[i].sample || !next_watts))
            next_watts=clock+METER_PERIOD;
        if ((idle && i==TAP_PLUG) || expired || fresh_now!=was_fresh[i] || memcmp(d,&prev.devices[i],sizeof(*d))) {
            was_fresh[i]=fresh_now;
            if (!(d->busy && requests[i].kind==TAP_LIVE)) {
                draw_device(i); update(tapo_card(i));
            }
        }
    }
    if (idle || (!devices.signed_in && devices.revision!=prev.revision) ||
        (tapo_requires_login(devices.devices[0].error))!=(tapo_requires_login(prev.devices[0].error)) ||
        (tapo_requires_login(devices.devices[1].error))!=(tapo_requires_login(prev.devices[1].error))) {
        draw_tapo_bar(); update(tapo_bar());
    }
    if (login_after_check && !working(0) && !working(1)) {
        login_after_check=0;
        if (!devices.signed_in && (devices.devices[0].probed || devices.devices[1].probed)) {
            start_tapo_login();
            return;
        }
    }
    if (live_enabled() && !working(1) && clock>=next_watts) {
        next_watts=clock+METER_PERIOD;
        queue_device(1,(TapoAction){TAP_LIVE,0,devices.devices[1].sample});
    }
}
static void ip_done(char *input) {
    if (device_open && input && *input) {
        if (!tapo_address(editing,input))
            Message(ICON_ERROR,"Tapo","Введіть окрему приватну IPv4-адресу або 0 для очищення.",3500);
        redraw();
    }
}
static void tapo_password(char *input) {
    int ok=device_open && input && *input && !quiet_notice() && tapo_login(account,input);
    forget_entry();
    if (ok) check_devices();
    else if (device_open) redraw();
}
static void tapo_email(char *input) {
    if (!device_open || !input || !*input || strlen(input)>=sizeof(account)) { forget_entry(); return; }
    if (input!=account) strcpy(account,input);
    OpenKeyboard("Пароль Tapo",secret,sizeof(secret)-1,KBD_ENTEXT|KBD_PASSWORD,tapo_password);
}
static void device_tap(int x,int y) {
    idle_limit=connection_time()+LIVE_WINDOW;
    if (contains(eco_link(),x,y)) { page=ECOFLOW; redraw(); return; }
    if (contains(boiler_row(),x,y) && visible(PD_HEATER)) {
        device_parent=1; page=HEATER_DETAIL; redraw(); return;
    }
    if (!device_ready) return;
    if (devices.signed_in && pd_quiet_at(&config.prefs,wall_now())) {
        for (int i=0;i<TAP_COUNT;i++) if (contains(tapo_refresh(i),x,y)) {
            manual_read(0,1u<<i,0); return;
        }
    }
    if (!(devices.signed_in && contains(tapo_button(1),x,y)) && quiet_notice()) return;
    if (devices.signed_in) {
        for (int i=0;i<TAP_COUNT;i++) if (contains(tapo_refresh(i),x,y)) {
            int pending=device_confirm;
            device_confirm=-1;
            if (pending>=0 && pending!=i) { draw_device(pending); update(tapo_card(pending)); }
            queue_status(i);
            draw_device(i); update(tapo_card(i));
            return;
        }
    }
    if (device_confirm>=0) {
        int i=device_confirm;
        const TapoDevice *d=&devices.devices[i];
        device_confirm=-1;
        if (contains(tapo_yes(i),x,y) && connection_time()<confirm_deadline &&
            device_fresh(d) && d->sample==confirmed.sample && d->on!=confirmed.value)
            queue_device(i,confirmed);
        draw_device(i); update(tapo_card(i)); wake_devices(); return;
    }
    if (contains(tapo_button(1),x,y)) {
        if (devices.signed_in) {
            tapo_wait=0; tapo_logout(); forget_entry(); redraw();
        } else if (!*devices.devices[0].ip && !*devices.devices[1].ip) {
            Message(ICON_ERROR,"Tapo","Введіть IP лампи або розетки.",2500);
        } else if (working(0) || working(1)) {
            login_after_check=1; draw_tapo_bar(); update(tapo_bar());
        } else if (devices.devices[0].probed || devices.devices[1].probed) {
            start_tapo_login();
        } else {
            login_after_check=1; check_devices();
        }
        return;
    }
    if (contains(tapo_button(0),x,y)) {
        if (!devices.signed_in) { login_after_check=0; check_devices(); return; }
        device_live=!device_live;
        if (device_live && devices.devices[1].probed) queue_device(1,(TapoAction){TAP_READ,0,0});
        if (!device_live && requests[1].kind==TAP_LIVE) tapo_wait&=~(1u<<1);
        draw_device(1); update(tapo_card(1)); draw_tapo_bar(); update(tapo_bar()); wake_devices();
        return;
    }
    for (int i=0;i<TAP_COUNT;i++) {
        if (!contains(tapo_card(i),x,y) || working(i)) continue;
        TapoDevice *d=&devices.devices[i];
        if (!devices.signed_in) {
            login_after_check=0; editing=i; strcpy(address,d->ip);
            OpenKeyboard(i?"P115  ·  IP  (0 — очистити)":"L530  ·  IP  (0 — очистити)",
                         address,sizeof(address)-1,KBD_ENTEXT,ip_done);
            return;
        }
        if (!*d->ip || tapo_requires_login(d->error)) return;
        if (contains(tapo_switch(i),x,y)) {
            if (!d->probed || !device_fresh(d)) return;
            confirmed=(TapoAction){TAP_POWER,!d->on,d->sample};
            device_confirm=i; confirm_deadline=connection_time()+30;
        } else if (i==TAP_BULB && device_fresh(d) && d->on) {
            int value=d->brightness;
            Box bar=level_track();
            if (contains(bar,x,y)) value=1+99*(x-bar.x)/(bar.w-1);
            if (contains(split_box(level_box(),0),x,y)) value-=5;
            if (contains(split_box(level_box(),1),x,y)) value+=5;
            value=value<1?1:value>100?100:value;
            if (value!=d->brightness) queue_device(i,(TapoAction){TAP_LEVEL,value,d->sample});
        }
        draw_device(i); update(tapo_card(i)); wake_devices(); return;
    }
}
