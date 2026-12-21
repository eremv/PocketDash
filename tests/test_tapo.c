#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "tapo.h"
#include "accounts.h"
#include <assert.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static TapoState view;
static int quiet;
int pd_network_blocked(void) { return quiet; }
static void settle(void) {
    double until=pd_monotonic()+12;
    struct timespec delay={0,10000000};
    do {
        assert(pd_monotonic()<until);
        nanosleep(&delay,NULL);
        tapo_snapshot(&view);
    } while (view.devices[0].busy || view.devices[1].busy);
}
static int send_action(int i,int kind,int value) {
    return tapo_dispatch(i,(TapoAction){kind,value,view.devices[i].sample},1);
}
static void pair(const char *lamp,const char *plug,const char *password) {
    tapo_logout();
    assert(tapo_address(0,lamp) && tapo_address(1,plug));
    assert(!tapo_login("device@example.invalid",password));
    assert(send_action(0,TAP_PROBE,0) && send_action(1,TAP_PROBE,0));
    settle();
    assert(view.devices[1].probed && view.devices[1].protocol==TAP_AES);
    assert(tapo_login("device@example.invalid",password));
    assert(!tapo_address(0,"10.1.1.2"));
    if (view.devices[0].probed) assert(send_action(0,TAP_READ,0));
    assert(send_action(1,TAP_READ,0));
    settle();
}
static void reopen(const char *dir,int signed_in) {
    const unsigned char seed[32]={1,2,3};
    tapo_stop(); pd_accounts_close();
    assert(pd_accounts_open(dir,seed,"reader","profile"));
    assert(tapo_start(dir));
    tapo_snapshot(&view);
    assert(view.signed_in==signed_in);
    assert(!view.devices[0].valid && !view.devices[1].valid);
    assert(!send_action(0,TAP_READ,0));
    tapo_pause(0);
    assert(!send_action(0,TAP_POWER,1) && !send_action(1,TAP_POWER,1));
}
static void test_saved_tapo(const char *dir) {
    reopen(dir,0);
    pair("192.168.1.41","192.168.1.42","demo-only");
    assert(view.devices[0].valid && view.devices[1].valid);
    reopen(dir,1);
    quiet=1;
    assert(send_action(0,TAP_READ,0)); settle();
    assert(!view.devices[0].valid && view.devices[0].error==TAP_EXPIRED);
    quiet=0;
    assert(tapo_dispatch(0,(TapoAction){TAP_READ,0,0},0));
    assert(send_action(1,TAP_READ,0)); settle();
    assert(view.devices[0].error==TAP_WIFI && view.devices[1].valid);
    reopen(dir,1);
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_READ,0)); settle();
    assert(view.devices[0].valid && view.devices[1].valid);
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_LIVE,0)); settle();
    assert(!view.devices[0].error && !view.devices[1].error);
    tapo_logout(); reopen(dir,0);
    assert(tapo_address(0,"192.168.1.51") && tapo_address(1,"192.168.1.52"));
    assert(send_action(0,TAP_PROBE,0) && send_action(1,TAP_PROBE,0)); settle();
    assert(tapo_login("device@example.invalid","demo-only"));
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_READ,0)); settle();
    assert(view.devices[0].valid && view.devices[1].valid);
    reopen(dir,1);
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_READ,0)); settle();
    assert(view.devices[0].valid && view.devices[1].valid && view.devices[1].milliwatts==8962);
    pair("192.168.1.49","192.168.1.42","demo-only");
    assert(view.devices[0].valid && view.devices[1].valid);
    reopen(dir,1);
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_READ,0)); settle();
    assert(!view.devices[0].valid && view.devices[0].error==TAP_CHANGED && view.devices[1].valid);
    assert(!send_action(0,TAP_READ,0) && !send_action(0,TAP_POWER,1));
    reopen(dir,1);
    assert(!view.devices[0].probed && view.devices[1].probed);
    tapo_logout(); reopen(dir,0);
    pair("192.168.1.41","192.168.1.42","wrong");
    reopen(dir,0);
    puts("PASS: Tapo restart, KLAP, AES, both TPAP profiles, Wi-Fi, identity change, rejected login and logout");
}
int main(void) {
    char dir[]="/tmp/pdtest-XXXXXX",path[128];
    assert(getenv("PD_MOCK_PORT") && mkdtemp(dir));
    assert(!curl_global_init(CURL_GLOBAL_DEFAULT));
    assert(tapo_valid_address("10.0.0.1") && tapo_valid_address("172.31.255.254"));
    const char *bad[]={"127.0.0.1","172.32.0.2","192.168.3.0","1.1.1.1","10.0.0.01",
        "10.0.0.3:80","http://10.0.0.2","10.0.0.1\n","::1","192.168.4.1/x","10.0.0.256","10.0.1",NULL};
    for (int i=0;bad[i];i++) assert(!tapo_valid_address(bad[i]));
    assert(tapo_start(dir)); tapo_pause(0);
    assert(tapo_address(0,"192.168.1.41"));
    assert(!tapo_address(1,"192.168.1.41"));
    TapoDevice *lamp=&view.devices[0],*plug=&view.devices[1];
    pair("192.168.1.41","192.168.1.42","demo-only");
    assert(lamp->valid && lamp->protocol==TAP_KLAP && lamp->brightness==65);
    assert(plug->valid && plug->milliwatts==8962 && plug->today_wh==1250 && plug->month_wh==9800);
    assert(!send_action(1,TAP_LEVEL,30) && !send_action(0,TAP_LEVEL,0) && !send_action(0,TAP_LEVEL,101));
    assert(!tapo_dispatch(0,(TapoAction){TAP_POWER,0,lamp->sample-1},1));
    assert(send_action(0,TAP_LEVEL,94) && send_action(1,TAP_POWER,0));
    settle(); assert(lamp->brightness==94 && !plug->on && plug->milliwatts==0);
    assert(send_action(0,TAP_POWER,0)); settle();
    assert(!lamp->on && !send_action(0,TAP_LEVEL,20));
    assert(tapo_dispatch(1,(TapoAction){TAP_READ,0,0},0)); settle();
    assert(plug->error==TAP_WIFI && !send_action(1,TAP_LIVE,0) && !send_action(1,TAP_POWER,1));
    tapo_pause(1); assert(!send_action(0,TAP_READ,0)); tapo_pause(0);
    tapo_stop();
    snprintf(path,sizeof(path),"%s/tapo.json",dir);
    FILE *f=fopen(path,"rb"); assert(f);
    char data[512]={0}; assert(fread(data,1,sizeof(data)-1,f)>0); fclose(f);
    assert(!strcmp(data,"{\"bulb\":{\"ip\":\"192.168.1.41\",\"protocol\":1},\"plug\":{\"ip\":\"192.168.1.42\",\"protocol\":2}}\n"));
    assert(tapo_start(dir)); tapo_pause(0); settle();
    assert(!view.signed_in && !lamp->probed && !strcmp(plug->ip,"192.168.1.42"));
    pair("192.168.1.41","192.168.1.42","wrong");
    assert(lamp->error==TAP_AUTH && plug->error==TAP_AUTH && !send_action(1,TAP_LIVE,0));
    pair("192.168.1.43","192.168.1.46","demo-only");
    assert(lamp->error==TAP_OFFLINE && !lamp->probed && plug->milliwatts==9000 && plug->today_wh==-1);
    pair("192.168.1.45","192.168.1.44","demo-only");
    assert(lamp->error==TAP_DATA && plug->error==TAP_MODEL && !send_action(1,TAP_POWER,0));
    pair("192.168.1.47","192.168.1.48","demo-only");
    assert(send_action(0,TAP_POWER,0) && send_action(1,TAP_POWER,0)); settle();
    assert(lamp->error==TAP_CHANGED && plug->error==TAP_UNCONFIRMED && plug->on);
    assert(!send_action(0,TAP_POWER,0) && !send_action(1,TAP_LIVE,0));
    tapo_logout();
    assert(tapo_address(0,"192.168.1.51") && tapo_address(1,"192.168.1.52"));
    assert(send_action(0,TAP_PROBE,0) && send_action(1,TAP_PROBE,0)); settle();
    assert(lamp->probed && lamp->protocol==TAP_TPAP && lamp->klap_http==403 && lamp->tpap_http==200);
    assert(plug->probed && plug->protocol==TAP_TPAP && !view.signed_in);
    assert(tapo_login("device@example.invalid","demo-only"));
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_READ,0)); settle();
    assert(lamp->valid && lamp->brightness==35 && plug->valid && plug->milliwatts==8962);
    assert(send_action(0,TAP_LEVEL,80) && send_action(1,TAP_POWER,0)); settle();
    assert(lamp->brightness==80 && !plug->on && plug->milliwatts==0);
    tapo_logout();
    assert(tapo_address(0,"192.168.1.53") && tapo_address(1,"192.168.1.54"));
    assert(send_action(0,TAP_PROBE,0) && send_action(1,TAP_PROBE,0)); settle();
    assert(lamp->error==TAP_DENIED && lamp->klap_http==403 && lamp->tpap_http==403 && lamp->aes_http==200);
    assert(plug->error==TAP_UNSUPPORTED && !plug->aes_http);
    assert(!tapo_login("device@example.invalid","demo-only"));
    assert(tapo_address(0,"192.168.1.55") && tapo_address(1,"192.168.1.56"));
    assert(send_action(0,TAP_PROBE,0) && send_action(1,TAP_PROBE,0)); settle();
    assert(tapo_login("device@example.invalid","demo-only"));
    assert(send_action(0,TAP_READ,0) && send_action(1,TAP_READ,0)); settle();
    assert(lamp->error==TAP_AUTH && !send_action(0,TAP_READ,0));
    assert(plug->error==TAP_DATA && !plug->valid);
    tapo_logout();
    assert(tapo_address(0,"192.168.1.57") && send_action(0,TAP_PROBE,0)); settle();
    assert(tapo_login("device@example.invalid","demo-only") && send_action(0,TAP_READ,0)); settle();
    assert(lamp->error==TAP_DATA && !lamp->valid && !send_action(0,TAP_POWER,0));
    puts("PASS: TPAP discovery, SPAKE2+ proof, CCM, refused access, unsafe settings, tampering and power readback");
    tapo_logout(); assert(!send_action(0,TAP_READ,0));
    test_saved_tapo(dir);
    tapo_stop(); pd_accounts_close(); curl_global_cleanup(); unlink(path); assert(!rmdir(dir));
    puts("PASS: Tapo independence, model mismatch, failed credentials, offline, meter fallback, identity and readback");
    return 0;
}
