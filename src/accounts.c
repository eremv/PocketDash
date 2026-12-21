/* Local, authenticated session records. Encrypt then MAC, using distinct
   keys derived for the current reader and profile. Never store app state
   snapshots, requests, or the keys themselves in the dashboard directory. */
#define _POSIX_C_SOURCE 200809L
#include "accounts.h"
#include "dashboard.h"
#include <errno.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__) && defined(PD_LEGACY_OPENSSL)
#pragma weak HMAC
#pragma weak EVP_sha256
#endif

enum { LIMIT=4800, HEADER=5, IV=16, TAG=32, PREFIX=HEADER+IV };
typedef unsigned char Octet;
static struct {
    Octet enc[32],mac[32];
    char paths[PD_ACCOUNT_COUNT][640];
    int ready;
} store;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int warning;

static void warn(int code) {
    pthread_mutex_lock(&lock);
    if (code>warning) warning=code;
    pthread_mutex_unlock(&lock);
}
int pd_account_notice(void) {
    pthread_mutex_lock(&lock);
    int code=warning;
    warning=0;
    pthread_mutex_unlock(&lock);
    return code;
}
void pd_accounts_close(void) {
    pd_wipe(&store,sizeof(store));
    (void)pd_account_notice();
}
static int mac(const Octet *key,const void *data,size_t size,Octet *out) {
    unsigned len=0;
    return HMAC(EVP_sha256(),key,32,data,size,out,&len)!=NULL && len==32;
}
int pd_accounts_open(const char *dir,const Octet seed[32],const char *device,const char *profile) {
    pd_accounts_close();
    if (!dir || !*dir || !device || !*device || !seed || !profile) return 0;
#if defined(__linux__) && defined(PD_LEGACY_OPENSSL)
    if (!HMAC || !EVP_sha256) return 0;
#endif
    Octet first[32],master[32],id[32];
    int ok=mac(seed,device,strlen(device),first) && mac(first,profile,strlen(profile),master) &&
           mac(master,"PD1:encrypt",11,store.enc) && mac(master,"PD1:sign",8,store.mac) &&
           mac(master,"PD1:profile",11,id);
    if (ok) {
        const char *names[]={"ariston","lamp","plug","ecoflow","river"};
        for (int i=0;i<PD_ACCOUNT_COUNT;i++) {
            int n=snprintf(store.paths[i],sizeof(store.paths[i]),
                           "%s/pd-auth-%02x%02x%02x%02x%02x%02x%02x%02x-%s.bin",dir,
                           id[0],id[1],id[2],id[3],id[4],id[5],id[6],id[7],names[i]);
            if (n<=0 || n>=(int)sizeof(store.paths[i])) ok=0;
        }
    }
    pd_wipe(first,sizeof(first)); pd_wipe(master,sizeof(master)); pd_wipe(id,sizeof(id));
    if (!ok) { pd_accounts_close(); return 0; }
    store.ready=1;
    return 1;
}
static int transform(int encrypt,const Octet *iv,const void *src,int n,Octet *dest) {
    EVP_CIPHER_CTX *ctx=EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int a=0,b=0;
    int ok=EVP_CipherInit_ex(ctx,EVP_aes_128_cbc(),NULL,store.enc,iv,encrypt)==1 &&
           EVP_CipherUpdate(ctx,dest,&a,src,n)==1 &&
           EVP_CipherFinal_ex(ctx,dest+a,&b)==1;
    EVP_CIPHER_CTX_free(ctx);
    return ok?a+b:-1;
}
static int valid_slot(int slot) {
    return slot>=0 && slot<PD_ACCOUNT_COUNT && store.ready;
}
static void temporary(int slot,char tmp[648]) {
    snprintf(tmp,648,"%s.tmp",store.paths[slot]);
}
void pd_account_forget(int slot) {
    if (!valid_slot(slot)) return;
    char tmp[648];
    temporary(slot,tmp);
    if (unlink(store.paths[slot]) && errno!=ENOENT) warn(PD_STORE_DELETE);
    if (unlink(tmp) && errno!=ENOENT) warn(PD_STORE_DELETE);
}
int pd_account_save(int slot,const void *record,size_t size) {
    if (!valid_slot(slot) || !record || size<1 || size>LIMIT) {
        warn(PD_STORE_UNAVAILABLE); return 0;
    }
    Octet buf[PREFIX+LIMIT+IV+TAG];
    char tmp[648];
    int ok=0;
    temporary(slot,tmp);
    memcpy(buf,"PDA1",4); buf[4]=(Octet)slot;
    if (RAND_bytes(buf+HEADER,IV)!=1) goto done;
    int len=transform(1,buf+HEADER,record,(int)size,buf+PREFIX);
    if (len<=0 || !mac(store.mac,buf,PREFIX+len,buf+PREFIX+len)) goto done;
    size_t n=PREFIX+len+TAG;
    if (unlink(tmp) && errno!=ENOENT) goto done;
    FILE *f=fopen(tmp,"wb");
    if (!f) goto done;
    int written=fwrite(buf,1,n,f)==n;
    if (!fclose(f) && written && !rename(tmp,store.paths[slot])) ok=1;
done:
    pd_wipe(buf,sizeof(buf));
    if (!ok) { unlink(tmp); warn(PD_STORE_UNAVAILABLE); }
    return ok;
}
int pd_account_load(int slot,void *record,size_t size) {
    return pd_account_load_legacy(slot,record,size,0);
}
int pd_account_load_legacy(int slot,void *record,size_t size,size_t legacy) {
    if (!valid_slot(slot) || !record || size<1 || size>LIMIT) return 0;
    FILE *f=fopen(store.paths[slot],"rb");
    if (!f) {
        if (errno!=ENOENT) warn(PD_STORE_UNAVAILABLE);
        return 0;
    }
    Octet buf[PREFIX+LIMIT+IV+TAG+1],plain[LIMIT+2*IV],tag[TAG];
    size_t n=fread(buf,1,sizeof(buf),f);
    int ok=0;
    if (fclose(f) || legacy>=size || (n!=PREFIX+(size/IV+1)*IV+TAG &&
        (!legacy || n!=PREFIX+(legacy/IV+1)*IV+TAG)) || memcmp(buf,"PDA1",4) || buf[4]!=slot) goto done;
    if (!mac(store.mac,buf,n-TAG,tag)) goto done;
    unsigned diff=0;
    for (int i=0;i<TAG;i++) diff|=tag[i]^buf[n-TAG+i];
    if (!diff) {
        int len=transform(0,buf+HEADER,buf+PREFIX,(int)n-PREFIX-TAG,plain);
        if (len==(int)size || (legacy && len==(int)legacy)) {
            memset(record,0,size);
            memcpy(record,plain,(size_t)len); ok=1;
        }
    }
done:
    pd_wipe(buf,sizeof(buf)); pd_wipe(plain,sizeof(plain)); pd_wipe(tag,sizeof(tag));
    if (!ok) warn(PD_STORE_INVALID);
    return ok;
}
