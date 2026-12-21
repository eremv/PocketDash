/* Secondary device view. No station timer is active on other pages. */
#include "ecoflow.h"
enum { RIVER_IN=EF_COUNT+1, RIVER_OUT };
static char river_mail[EF_LOGIN_SIZE],river_password[EF_LOGIN_SIZE];
static EfView stations;
static int eco_ready,eco_open,eco_wait,eco_confirm=-1,eco_eu=1;
static double eco_due,eco_until;
static EfAction eco_action;
static char eco_key[EF_KEY_SIZE],eco_secret[EF_KEY_SIZE];

static Box eco_top(int right) {
    Box b=detail_box();
    return (Box){right?b.x+b.w-170:b.x,b.y,170,56};
}
static Box eco_card(int i) {
    Box b=detail_box();
    b.y+=68; b.h-=68;
    if (layout==&portrait) {
        b.h=(b.h-12)/2; b.y+=i*(b.h+12);
    } else {
        b.w=(b.w-12)/2; b.x+=i*(b.w+12);
    }
    return b;
}
static Box eco_power(int i) {
    Box b=eco_card(i);
    return (Box){b.x+b.w-224,b.y+b.h-76,206,58};
}
static Box eco_yes(int i) {
    Box b=eco_card(i);
    return (Box){b.x+(b.w-250)/2,b.y+b.h/2-10,250,60};
}
static Box eco_login_button(void) {
    Box b=detail_box();
    return (Box){b.x+b.w/2-155,b.y+b.h/2+88,310,60};
}
static const char *eco_error(int e) {
    switch (e) {
    case EF_APP_AUTH:return "Потрібен новий вхід у RIVER";
    case EF_APP_REFUSED:return "Акаунт не надає доступу";
    case EF_APP_MISSING:return "Цю RIVER не знайдено в акаунті";
    case EF_APP_EMPTY:return "Акаунт не передав рівень заряду";
    case EF_APP_FAILED:return "Не вдалося отримати дані";
    case EF_WIFI:return "Немає Wi-Fi";
    case EF_CLOUD:return "Помилка запиту EcoFlow";
    case EF_DENIED:return "EcoFlow обмежив доступ";
    case EF_PARAMETER:return "Помилка параметрів запиту";
    case EF_AUTH:return "Перевірте ключі, регіон і час";
    case EF_MISSING:return "Станцію не знайдено";
    case EF_DUPLICATE:return "Кілька станцій цієї моделі";
    case EF_OFFLINE:return "Поза мережею";
    case EF_CHANGED:return "Стан змінився. Оновіть дані";
    case EF_UNCONFIRMED:return "Зміну не підтверджено";
    case EF_CRYPTO:return "Підпис недоступний";
    case EF_CLOCK:return "Перевірте час на книзі";
    default:return "Немає даних";
    }
}
static int eco_busy(void) { return eco_wait || stations.busy; }
static int river_offer(void) {
    const EfStation *s=&stations.station[EF_RIVER];
    return !stations.river_app && !stations.error && !eco_busy() &&
        ((s->code==1006 && s->error!=EF_UNCONFIRMED) || s->error>=EF_APP_AUTH);
}
static int eco_fresh(const EfStation *s) {
    double age=pd_monotonic()-s->checked;
    return !stations.error && !s->error && s->sample && age>=0 && age<EF_MAX_AGE &&
           wall_now()>=s->fetched && difftime(wall_now(),s->fetched)<EF_MAX_AGE;
}
static void eco_meter(Box b,int pct) {
    int w=b.w-10;
    rect(b.x,b.y,w,b.h);
    rect(b.x+1,b.y+1,w-2,b.h-2);
    fill(b.x+w,b.y+b.h/4,9,b.h/2,BLACK);
    if (pct>0) fill(b.x+5,b.y+5,(w-10)*pct/100,b.h-10,BLACK);
    for (int n=1;n<10;n++) {
        int x=b.x+5+(w-10)*n/10;
        fill(x-1,b.y+5,2,b.h-10,n*10<=pct?WHITE:BLACK);
    }
}
static void eco_station(int i) {
    Box b=eco_card(i),sw=eco_power(i);
    const EfStation *s=&stations.station[i];
    int x=b.x,y=b.y,w=b.w,tall=layout==&portrait;
    char label[128],at[32]="";
    panel(b,i?"RIVER 2 Max":"DELTA 3 Max");
    if (eco_confirm==i) {
        const char *ask=eco_action.enabled?"Увімкнути всі розетки AC?":"Вимкнути всі розетки AC?";
        Box yes=eco_yes(i);
        center((Box){x,y+52,w,yes.y-y-62},2,BLACK,ask);
        button(yes,eco_action.enabled?"Так, увімкнути":"Так, вимкнути",1);
        yes.y+=78; button(yes,"Скасувати",0);
        return;
    }
    int fresh=eco_fresh(s),error=stations.error?stations.error:s->error;
    int code=stations.error?stations.code:s->code;
    int app=i==EF_RIVER && stations.river_app;
    if (app && !(error && code)) {
        center((Box){x+137,y,w-282,29},0,WHITE,stations.river_saved?"Акаунт · перегляд":"Лише цей сеанс");
    } else if (error && code && !eco_busy()) {
        const char *step=stations.error?"Список":error==EF_UNCONFIRMED?"AC":error==EF_APP_AUTH?"Вхід":"Дані";
        snprintf(label,sizeof(label),"%s · %d",step,code);
        center((Box){x+137,y,w-282,29},0,WHITE,label);
    }
    if (s->sample) stamp(s->fetched,"%H:%M",at);
    snprintf(label,sizeof(label),"%s%s",fresh?"":s->sample?"Було  ":"",at);
    center((Box){x+w-149,y,146,29},0,WHITE,label);
    int offer=i==EF_RIVER && river_offer();
    if (offer || (!app && !stations.error && code==1006 && error && error!=EF_UNCONFIRMED && !eco_busy())) {
        /* Discovery succeeded, but there is no current battery or AC state. */
        int h=sw.y-y-43,top=y+29;
        center((Box){x+8,top,w-16,h/4},1,BLACK,error>=EF_APP_AUTH?"Вхід через акаунт EcoFlow":"Станцію знайдено в EcoFlow");
        line(x+42,top+h/4,x+w-42,top+h/4);
        center((Box){x+8,top+h/4,w-16,h/4},2,BLACK,
               error==EF_CLOUD?"Показники недоступні":eco_error(error));
        center((Box){x+8,top+h/2,w-16,h/6},1,BLACK,
               offer?"Доступний окремий вхід через акаунт.":error==EF_DENIED?
               "API не дозволяє читати дані станції.":"EcoFlow відхилив запит на дані.");
        center((Box){x+8,top+2*h/3,w-16,h/3},0,BLACK,
               offer?"Використайте дані входу із застосунку EcoFlow.":error==EF_DENIED?
               "Уточніть доступ до API у підтримки EcoFlow.":"Натисніть «Оновити», щоб перевірити ще раз.");
        line(x+18,sw.y-14,x+w-18,sw.y-14);
        center((Box){x+5,sw.y,sw.x-x-10,sw.h},1,BLACK,"Розетки AC   ·   —");
        if (offer && !quiet) button(sw,"Вхід RIVER",1);
        else center(sw,0,BLACK,offer?"Пауза":"Недоступно");
        return;
    }
    if (s->sample) snprintf(label,sizeof(label),"%d%%",s->percent);
    else strcpy(label,"—");
    int pct_h=tall?85:111,bar_y=y+42+pct_h;
    center((Box){x,y+36,w,pct_h},4,BLACK,label);
    eco_meter((Box){x+30,bar_y,w-60,tall?32:41},s->sample?s->percent:0);
    const char *state=s->flow==EF_CHARGE?"Заряджання":s->flow==EF_DISCHARGE?"Розряджання":
                      s->flow==EF_IDLE?"Очікування":"Стан невідомий";
    if (quiet && !fresh && !eco_busy() && !error) state="Оновіть вручну";
    else if (eco_busy()) state="Оновлення…";
    else if (error) state=eco_error(error);
    else if (!fresh) state="Оновіть стан";
    else if (app && s->flow==EF_UNKNOWN) state="Заряд за даними акаунта";
    snprintf(label,sizeof(label),"%s%s",fresh && !eco_busy() && s->estimated?"≈ ":"",state);
    int top=bar_y+(tall?35:48),bottom=sw.y-14,mid=bottom-(tall?60:94);
    center((Box){x+4,top,w-8,mid-top},fresh && !eco_busy()?2:6,BLACK,label);
    line(x+18,mid,x+w-18,mid);
    line(x+w/2,mid+9,x+w/2,bottom-9);
    for (int k=0;k<2;k++) {
        int left=x+k*w/2,n=k?s->output:s->input;
        center((Box){left,mid,w/2,tall?24:38},0,BLACK,k?"ВИХІД":"ВХІД");
        if (fresh && n>=0) snprintf(label,sizeof(label),"%d Вт",n);
        else strcpy(label,"—");
        center((Box){left,mid+(tall?22:35),w/2,bottom-mid-(tall?22:35)},tall?2:3,BLACK,label);
    }
    line(x+18,bottom,x+w-18,bottom);
    snprintf(label,sizeof(label),"Розетки AC   ·   %s",!fresh || s->ac<0?"—":s->ac?"Увімкнено":"Вимкнено");
    center((Box){x+5,sw.y,sw.x-x-10,sw.h},1,BLACK,label);
    if (app && !eco_busy()) button(sw,"Вийти з RIVER",0);
    else if (!quiet && fresh && s->controllable && !eco_busy()) button(sw,s->ac?"Вимкнути AC":"Увімкнути AC",1);
    else center(sw,0,BLACK,eco_busy()?"Зачекайте…":fresh?"Лише перегляд":"Недоступно");
}
static void eco_draw(void) {
    Box b=detail_box();
    fill(b.x,b.y,b.w,b.h,WHITE);
    button(eco_top(0),"‹  Пристрої",0);
    int linked=eco_ready && stations.linked;
    center((Box){b.x+175,b.y,b.w-350,linked?31:56},2,BLACK,"EcoFlow");
    if (linked) {
        char status[96];
        snprintf(status,sizeof(status),"%s  ·  %s",stations.eu?"ЄС":"Світ",
            stations.saved?"Ключі збережено":"Ключі лише на цей сеанс");
        center((Box){b.x+175,b.y+31,b.w-350,25},0,BLACK,status);
    }
    if (!eco_ready) { center(b,1,BLACK,"Модуль EcoFlow недоступний"); return; }
    if (!stations.linked) {
        button(eco_top(1),eco_eu?"Регіон  ·  ЄС":"Регіон  ·  Світ",0);
        int m=b.y+b.h/2;
        rect(b.x,b.y+68,b.w,b.h-68);
        center((Box){b.x,m-96,b.w,48},2,BLACK,"DELTA 3 Max   +   RIVER 2 Max");
        center((Box){b.x,m-34,b.w,34},1,BLACK,"Виберіть регіон і введіть ключі EcoFlow Developer.");
        center((Box){b.x,m+4,b.w,34},1,BLACK,"Станції з вашого облікового запису з’являться автоматично.");
        center((Box){b.x,m+43,b.w,30},0,BLACK,"Книга збереже ключі в зашифрованому вигляді.");
        button(eco_login_button(),"Підключити EcoFlow",1);
        return;
    }
    if (eco_confirm==RIVER_IN || eco_confirm==RIVER_OUT) {
        int enter=eco_confirm==RIVER_IN,m=b.y+b.h/2;
        button(eco_top(1),"Скасувати",0);
        rect(b.x,b.y+68,b.w,b.h-68);
        center((Box){b.x,m-94,b.w,48},2,BLACK,enter?"RIVER 2 Max · лише перегляд":"Вийти з акаунта RIVER?");
        center((Box){b.x,m-35,b.w,34},1,BLACK,enter?
            "Увійдіть з поштою та паролем застосунку EcoFlow.":
            "Книга видалить збережені дані входу для RIVER.");
        center((Box){b.x,m+4,b.w,34},1,BLACK,enter?
            "Книга зашифрує пошту й пароль для автоматичного входу.":
            "Ключі EcoFlow Developer і підключення DELTA залишаться.");
        center((Box){b.x,m+44,b.w,27},0,BLACK,enter?
            "Неофіційне підключення. Керування розетками RIVER недоступне.":
            "Після виходу RIVER знову використовуватиме ключі Developer.");
        button(eco_login_button(),enter?"Продовжити":"Так, вийти",1);
        return;
    }
    if (eco_confirm==EF_COUNT) {
        center((Box){b.x,b.y+b.h/2-30,b.w,58},2,BLACK,
               stations.river_app?"Видалити ключі EcoFlow і вхід RIVER?":"Видалити ключі EcoFlow з книги?");
        button(eco_login_button(),"Так, видалити",1);
        button(eco_top(1),"Скасувати",0);
        return;
    }
    button(eco_top(1),"Видалити ключі",0);
    eco_station(0); eco_station(1);
}
static void eco_paint(void) { eco_draw(); update(detail_box()); }
static void eco_wake(void) {
    ClearTimer(tick); SetHardTimer("PocketDash",tick,100);
}
static void eco_clear(void) {
    pd_wipe(eco_key,sizeof(eco_key)); pd_wipe(eco_secret,sizeof(eco_secret));
    pd_wipe(river_mail,sizeof(river_mail)); pd_wipe(river_password,sizeof(river_password));
}
static void eco_read(void) {
    eco_confirm=-1;
    if (eco_open && stations.linked && !eco_busy()) {
        eco_action=(EfAction){.target=EF_READ}; eco_wait=1;
        eco_due=connection_time()+EF_PERIOD;
        eco_wake();
    }
}
static void eco_visible(int open) {
    if (!eco_ready) return;
    if (open==eco_open) {
        if (!open && page==ECOFLOW) ef_snapshot(&stations);
        return;
    }
    eco_open=open; eco_confirm=-1; eco_wait=0;
    ef_pause(!open);
    ef_snapshot(&stations);
    if (open) eco_read();
    else {
        eco_clear();
        if (!waiting && !tapo_wait) connect_until=0;
    }
}
static void eco_send(void) {
    eco_wait=0;
    int sent=ef_dispatch(eco_action,wifi_online);
    if (!sent) {
        Message(ICON_ERROR,"EcoFlow","Запит скасовано. Оновіть стан.",2500);
    }
    ef_snapshot(&stations);
    if (!sent && eco_action.target>=0) stations.station[eco_action.target].error=EF_CHANGED;
    if (page==ECOFLOW && !stations.busy) eco_paint();
}
static int eco_delay(int delay) {
    if (!eco_open || !stations.linked) return delay;
    if (eco_busy()) { BanSleep(2); return delay<1000?delay:1000; }
    double when=eco_confirm>=0?eco_until:eco_due;
    double left=(when-connection_time())*1000;
    return left<delay?(left>0?(int)left:50):delay;
}
static void eco_tick(void) {
    EfView before=stations;
    ef_snapshot(&stations);
    double now=connection_time();
    int change=stations.revision!=before.revision;
    if (eco_confirm>=0 && (now>=eco_until || change ||
        (eco_confirm<EF_COUNT && !eco_fresh(&stations.station[eco_confirm])))) {
        eco_confirm=-1; change=1;
    }
    if (stations.linked && !eco_busy() && eco_confirm<0 && now>=eco_due) {
        eco_read(); change=1;
    }
    if (change) eco_paint();
}
static void eco_password(char *input) {
    int link=eco_open && input && *input && !quiet_notice();
    if (link && ef_login(eco_key,input,eco_eu)) {
        ef_snapshot(&stations);
        eco_read();
    } else if (link) Message(ICON_ERROR,"EcoFlow","Перевірте формат ключів.",3000);
    eco_clear();
    if (page==ECOFLOW) redraw();
}
static void eco_access(char *input) {
    if (!eco_open || !input || !*input || strlen(input)>=sizeof(eco_key)) { eco_clear(); return; }
    if (input!=eco_key) strcpy(eco_key,input);
    OpenKeyboard("EcoFlow  ·  Secret Key",eco_secret,sizeof(eco_secret)-1,KBD_ENTEXT|KBD_PASSWORD,eco_password);
}
static void river_pass_entered(char *input) {
    if (eco_open && page==ECOFLOW && input && *input && !quiet_notice() && !eco_busy()) {
        if (ef_river_login(river_mail,input)) {
            ef_snapshot(&stations); eco_read();
        } else Message(ICON_ERROR,"RIVER","Перевірте пошту й пароль.",3000);
    }
    eco_clear();
    if (page==ECOFLOW) eco_paint();
}
static void river_mail_entered(char *input) {
    if (!eco_open || page!=ECOFLOW || !input || !*input || strlen(input)>=sizeof(river_mail)) {
        eco_clear(); return;
    }
    if (input!=river_mail) strcpy(river_mail,input);
    OpenKeyboard("RIVER  ·  Пароль EcoFlow",river_password,sizeof(river_password)-1,
                 KBD_ENTEXT|KBD_PASSWORD,river_pass_entered);
}
static void eco_tap(int x,int y) {
    if (contains(eco_top(0),x,y)) { page=DEVICES; redraw(); return; }
    if (!eco_ready) return;
    if (eco_confirm==RIVER_IN || eco_confirm==RIVER_OUT) {
        int enter=eco_confirm==RIVER_IN;
        eco_confirm=-1;
        if (contains(eco_login_button(),x,y) && connection_time()<eco_until && !eco_busy()) {
            eco_clear();
            if (enter && eco_open && !quiet_notice() && river_offer()) {
                eco_paint();
                OpenKeyboard("RIVER  ·  Пошта EcoFlow",river_mail,sizeof(river_mail)-1,
                             KBD_ENTEXT,river_mail_entered);
                return;
            } else if (!enter) {
                ef_river_logout(); ef_snapshot(&stations); eco_read();
            }
        }
        eco_paint(); return;
    }
    if (eco_confirm==EF_COUNT) {
        if (contains(eco_login_button(),x,y) && connection_time()<eco_until) {
            eco_wait=0; ef_logout(); ef_snapshot(&stations); eco_clear();
        }
        eco_confirm=-1; eco_paint(); return;
    }
    if (eco_confirm>=0) {
        int i=eco_confirm;
        eco_confirm=-1;
        const EfStation *s=&stations.station[i];
        if (contains(eco_yes(i),x,y) && connection_time()<eco_until && eco_open &&
            eco_fresh(s) && s->sample==eco_action.sample && !eco_busy() && !quiet_notice()) {
            eco_action.deadline=pd_monotonic()+20;
            eco_wait=1; eco_wake();
        }
        eco_paint(); return;
    }
    if (contains(eco_top(1),x,y)) {
        if (!stations.linked) eco_eu=!eco_eu;
        else if (!eco_busy()) { eco_confirm=EF_COUNT; eco_until=connection_time()+30; eco_wake(); }
        eco_paint(); return;
    }
    if (contains(eco_power(EF_RIVER),x,y) && !eco_busy() &&
        (stations.river_app || (river_offer() && eco_open && !quiet))) {
        eco_confirm=stations.river_app?RIVER_OUT:RIVER_IN;
        eco_until=connection_time()+60; eco_paint(); return;
    }
    if (quiet_notice() || !eco_open || eco_busy()) return;
    if (!stations.linked && contains(eco_login_button(),x,y)) {
        eco_clear();
        OpenKeyboard("EcoFlow  ·  Access Key",eco_key,sizeof(eco_key)-1,KBD_ENTEXT|KBD_PASSWORD,eco_access);
        return;
    }
    for (int i=0;i<EF_COUNT;i++) if (contains(eco_power(i),x,y)) {
        const EfStation *s=&stations.station[i];
        if (s->controllable && eco_fresh(s)) {
            eco_action=(EfAction){i,!s->ac,s->sample,0};
            eco_confirm=i; eco_until=connection_time()+30; eco_wake();
            eco_station(i); update(eco_card(i));
        }
    }
}
