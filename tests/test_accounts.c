#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <inkview.h>
#include "accounts.h"
#include <assert.h>
#include <dirent.h>

/* Only a simulated InkView config is used. The storage and crypto are real. */
struct iconfig { char seed[65]; };
static iconfig config;
static int writes,deny;
static char *reader="test reader",*profile="owner";
char *GetDeviceKey(void) { return reader; }
char *GetSerialNumber(void) { return "other reader"; }
char *GetCurrentProfile(void) { return profile; }
iconfig *OpenConfig(const char *file,iconfigedit *editor) {
    assert(!editor && !strcmp(file,CONFIGPATH "/pocketdash-accounts.cfg"));
    return &config;
}
int SaveConfig(iconfig *c) { assert(c==&config); return !deny; }
void CloseConfig(iconfig *c) { assert(c==&config); }
const char *ReadSecret(iconfig *c,const char *key,const char *value) {
    assert(!strcmp(key,"pd_account_key_v1"));
    return *c->seed?c->seed:value;
}
void WriteSecret(iconfig *c,const char *key,const char *value) {
    assert(!strcmp(key,"pd_account_key_v1") && strlen(value)==64);
    if (!deny) { strcpy(c->seed,value); writes++; }
}
static size_t read_blob(const char *path,unsigned char *out) {
    FILE *f=fopen(path,"rb"); assert(f);
    size_t n=fread(out,1,256,f);
    assert(n>0 && n<256 && !fclose(f));
    return n;
}
int main(void) {
    char dir[]="build/login-XXXXXX",path[512]={0}; assert(mkdtemp(dir));
    const char sample[]="example.login.testing.1234567890";
    char out[sizeof(sample)]={0};
    deny=1;
    pd_reader_accounts(dir);
    assert(!pd_account_save(PD_ACCOUNT_ARISTON,sample,sizeof(sample)));
    assert(pd_account_notice()==PD_STORE_UNAVAILABLE && pd_account_notice()==0);
    deny=0;
    pd_reader_accounts(dir);
    assert(writes==1 && pd_account_save(PD_ACCOUNT_ARISTON,sample,sizeof(sample)));
    DIR *d=opendir(dir); assert(d);
    struct dirent *entry;
    while ((entry=readdir(d))) if (strstr(entry->d_name,"-ariston.bin"))
        snprintf(path,sizeof(path),"%s/%s",dir,entry->d_name);
    closedir(d);
    unsigned char a[256],b[256];
    size_t n=read_blob(path,a);
    for (size_t i=0;i+sizeof(sample)-1<=n;i++) assert(memcmp(a+i,sample,sizeof(sample)-1));
    assert(pd_account_save(PD_ACCOUNT_ARISTON,sample,sizeof(sample)));
    assert(read_blob(path,b)==n && memcmp(a,b,n));
    pd_accounts_close();
    profile="guest"; pd_reader_accounts(dir);
    assert(!pd_account_load(PD_ACCOUNT_ARISTON,out,sizeof(out)));
    reader=NULL; profile="owner"; pd_reader_accounts(dir);
    assert(!pd_account_load(PD_ACCOUNT_ARISTON,out,sizeof(out)));
    reader="test reader"; pd_reader_accounts(dir);
    assert(writes==1 && pd_account_load(PD_ACCOUNT_ARISTON,out,sizeof(out)) && !strcmp(sample,out));
    assert(pd_account_save(PD_ACCOUNT_P115,sample,sizeof(sample)));
    b[24]^=1;
    FILE *f=fopen(path,"wb"); assert(f && fwrite(b,1,n,f)==n && !fclose(f));
    memset(out,0,sizeof(out));
    assert(!pd_account_load(PD_ACCOUNT_ARISTON,out,sizeof(out)) && !*out);
    assert(pd_account_notice()==PD_STORE_INVALID);
    pd_account_forget(PD_ACCOUNT_ARISTON);
    assert(!pd_account_load(PD_ACCOUNT_ARISTON,out,sizeof(out)));
    assert(pd_account_load(PD_ACCOUNT_P115,out,sizeof(out)) && !strcmp(sample,out));
    pd_account_forget(PD_ACCOUNT_P115);
    pd_accounts_close();
    assert(!rmdir(dir));
    puts("PASS: protected account storage, reader/profile isolation, tamper rejection and independent deletion");
    return 0;
}
