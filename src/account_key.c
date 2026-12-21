/* Only called on InkView's main thread, before starting any workers. */
#include <inkview.h>
#include "accounts.h"
#include "dashboard.h"
#include <openssl/rand.h>
#include <stdio.h>
#include <string.h>

#if defined(__linux__)
#pragma weak GetDeviceKey
#pragma weak GetSerialNumber
#pragma weak GetCurrentProfile
#pragma weak ReadSecret
#pragma weak WriteSecret
#pragma weak OpenConfig
#pragma weak SaveConfig
#pragma weak CloseConfig
#define AVAILABLE(symbol) ((symbol)!=NULL)
#else
#define AVAILABLE(symbol) 1
#endif

#define SECRET_FILE CONFIGPATH "/pocketdash-accounts.cfg"
#define SECRET_NAME "pd_account_key_v1"

static int read_seed(iconfig *config,unsigned char out[32]) {
    const char *text=ReadSecret(config,SECRET_NAME,"");
    const char *digits="0123456789abcdef";
    if (!text || !*text) return 0;
    if (strlen(text)!=64) return -1;
    for (int i=0;i<32;i++) {
        const char *hi=strchr(digits,text[2*i]),*lo=strchr(digits,text[2*i+1]);
        if (!hi || !lo) return -1;
        out[i]=(unsigned char)(16*(hi-digits)+(lo-digits));
    }
    return 1;
}

void pd_reader_accounts(const char *dir) {
    pd_accounts_close();
    if (!AVAILABLE(ReadSecret) || !AVAILABLE(WriteSecret) || !AVAILABLE(OpenConfig) || !AVAILABLE(SaveConfig) || !AVAILABLE(CloseConfig)) return;
    const char *id=AVAILABLE(GetDeviceKey)?GetDeviceKey():NULL;
    if ((!id || !*id) && AVAILABLE(GetSerialNumber)) id=GetSerialNumber();
    if (!id || !*id || strlen(id)>=256) return;
    char device[256],hex[65]={0};
    strcpy(device,id);
    unsigned char seed[32]={0},copy[32]={0};
    iconfig *cfg=OpenConfig(SECRET_FILE,NULL);
    if (!cfg) goto done;
    int status=read_seed(cfg,seed);
    if (status==0 && RAND_bytes(seed,32)==1) {
        for (int i=0;i<32;i++) snprintf(hex+i*2,3,"%02x",seed[i]);
        WriteSecret(cfg,SECRET_NAME,hex);
        SaveConfig(cfg);
        CloseConfig(cfg);
        cfg=OpenConfig(SECRET_FILE,NULL);
        if (cfg && read_seed(cfg,copy)==1 && !memcmp(seed,copy,sizeof(seed))) status=1;
    }
    if (cfg) CloseConfig(cfg);
    if (status==1) {
        const char *profile=AVAILABLE(GetCurrentProfile)?GetCurrentProfile():NULL;
        pd_accounts_open(dir,seed,device,profile?profile:"");
    }
done:
    pd_wipe(device,sizeof(device)); pd_wipe(hex,sizeof(hex));
    pd_wipe(seed,sizeof(seed)); pd_wipe(copy,sizeof(copy));
}
