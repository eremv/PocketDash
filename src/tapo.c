/* Local SMART client. Only numeric home-network addresses, fixed port,
   fixed methods and one explicitly supplied Tapo account are accepted. */
#define _POSIX_C_SOURCE 200809L
#define OPENSSL_SUPPRESS_DEPRECATED
#include "tapo_private.h"
#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>
#include <openssl/sha.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/evp.h>

#define LIMIT 16384
typedef struct {
    Byte data[LIMIT+1],work[LIMIT+64],plain[LIMIT+32];
    size_t used;
    int http;
    char cookie[160];
    unsigned generation;
    TapoSession *s;
    TapoDevice *d;
    const TapoAuth *auth;
} Exchange;

int tapo_valid_address(const char *address) {
    if (!address || !*address) return 0;
    const char *p=address;
    int octets[4];
    for (int i=0;i<4;i++) {
        const char *first=p;
        int value=0;
        while (*p>='0' && *p<='9') {
            if (p-first>=3) return 0;
            value=10*value+*p++-'0';
        }
        if (p==first || value>255 || (p-first>1 && *first=='0') || *p!=(i<3?'.':0)) return 0;
        octets[i]=value;
        if (i<3) p++;
    }
    return octets[3]>0 && octets[3]<255 && (octets[0]==10 ||
        (octets[0]==192 && octets[1]==168) || (octets[0]==172 && octets[1]>=16 && octets[1]<=31));
}
static int prefix(const char *s,size_t n,const char *start) {
    while (*start) {
        if (!n--) return 0;
        char c=*s++;
        if (c>='A' && c<='Z') c+='a'-'A';
        if (c!=*start++) return 0;
    }
    return 1;
}
static size_t header(char *s,size_t size,size_t count,void *context) {
    Exchange *x=context;
    size_t n=size*count;
    if (prefix(s,n,"set-cookie:")) {
        size_t i=11;
        while (i<n && (s[i]==' ' || s[i]=='\t')) i++;
        if (prefix(s+i,n-i,"tp_sessionid=") || prefix(s+i,n-i,"sessionid=")) {
            i+=prefix(s+i,n-i,"tp_sessionid=")?13:10;
            size_t a=i;
            while (i<n && s[i]!=';' && s[i]>' ' && s[i]<127) i++;
            if (i>a && i-a+13<sizeof(x->cookie)) {
                memcpy(x->cookie,"TP_SESSIONID=",13);
                memcpy(x->cookie+13,s+a,i-a); x->cookie[13+i-a]=0;
            }
        }
    }
    return n;
}
static size_t receive(char *s,size_t size,size_t count,void *context) {
    Exchange *x=context;
    if (!size || count>(LIMIT-x->used)/size) return 0;
    size_t n=size*count;
    memcpy(x->data+x->used,s,n); x->used+=n; x->data[x->used]=0;
    return n;
}
static int stop_transfer(void *context,double a,double b,double c,double d) {
    (void)a; (void)b; (void)c; (void)d;
    Exchange *x=context;
    return !tapo_current(x->generation) || pd_network_blocked();
}
static int post(Exchange *x,const char *path,const void *body,size_t len,int json) {
    x->http=0;
    if (!tapo_current(x->generation) || pd_network_blocked()) return TAP_EXPIRED;
    char url[416];
#ifdef PD_TEST_TAPO
    /* Local mock server only, never connect to hardware during tests. */
    snprintf(url,sizeof(url),"http://127.0.0.1:%s%s",getenv("PD_MOCK_PORT"),path);
#else
    snprintf(url,sizeof(url),"http://%s%s",x->d->ip,path);
#endif
    CURL *c=curl_easy_init();
    if (!c) return TAP_INTERNAL;
    x->used=0; x->cookie[0]=0;
    long status=0; int error=TAP_INTERNAL;
    struct curl_slist *headers=NULL;
    const char *fields[]={json?"Content-Type: application/json":"Content-Type: application/octet-stream",
                          "requestByApp: true",json?"Accept: application/json":"Accept: */*","Expect:"};
#ifdef PD_TEST_TAPO
    char slot[64];
    snprintf(slot,sizeof(slot),"X-Mock-Device: %s",x->d->ip);
    headers=curl_slist_append(NULL,slot);
#endif
    for (int i=0;i<4;i++) {
        struct curl_slist *added=curl_slist_append(headers,fields[i]);
        if (!added) goto done;
        headers=added;
    }
#define OPTION(name,value) if (curl_easy_setopt(c,CURLOPT_##name,value)!=CURLE_OK) goto done
    OPTION(URL,url);
    OPTION(PROXY,"");
    OPTION(FOLLOWLOCATION,0L);
    OPTION(PROTOCOLS,(long)CURLPROTO_HTTP);
    OPTION(NOSIGNAL,1L);
    OPTION(NOPROGRESS,0L);
    OPTION(PROGRESSFUNCTION,stop_transfer);
    OPTION(PROGRESSDATA,x);
    OPTION(CONNECTTIMEOUT,3L);
    OPTION(TIMEOUT,5L);
    OPTION(POSTFIELDSIZE,(long)len);
    OPTION(POSTFIELDS,body);
    OPTION(HTTPHEADER,headers);
    OPTION(HEADERFUNCTION,header);
    OPTION(HEADERDATA,x);
    OPTION(WRITEFUNCTION,receive);
    OPTION(WRITEDATA,x);
    if (x->s->cookie[0]) { OPTION(COOKIE,x->s->cookie); }
#undef OPTION
    CURLcode result=curl_easy_perform(c);
    curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);
    x->http=(int)status;
    error=result!=CURLE_OK ? TAP_OFFLINE : status==200 ? TAP_OK :
          status==403 || status==401 ? TAP_SESSION : TAP_PROTOCOL;
    if (!error && x->cookie[0]) strcpy(x->s->cookie,x->cookie);
done:
    curl_easy_cleanup(c); curl_slist_free_all(headers); pd_wipe(url,sizeof(url));
    return error;
}

static int decode(const char *text,Byte *out,size_t max) {
    size_t n=strlen(text);
    if (n<4 || n%4 || n/4*3>max) return -1;
    int size=EVP_DecodeBlock(out,(const Byte *)text,(int)n);
    if (size<=0) return -1;
    return size-(text[n-1]=='=')-(text[n-2]=='=');
}
static void encoded_sha(const Byte *hash,char *out) {
    static const char digits[]="0123456789abcdef";
    Byte hex[40];
    for (int i=0;i<20;i++) {
        hex[i*2]=digits[hash[i]>>4]; hex[2*i+1]=digits[hash[i]&15];
    }
    EVP_EncodeBlock((Byte *)out,hex,40); pd_wipe(hex,sizeof(hex));
}
int tapo_authorize(TapoAuth *out,const char *user,const char *password) {
    Byte hash[40],uuid[16];
    if (!user || !*user || !password || !*password || RAND_bytes(uuid,16)!=1) return 0;
    EVP_EncodeBlock((Byte *)out->terminal,uuid,16);
    SHA1((const Byte *)user,strlen(user),hash);
    SHA1((const Byte *)password,strlen(password),hash+20);
    SHA256(hash,sizeof(hash),out->klap);
    encoded_sha(hash,out->user); encoded_sha(hash+20,out->password);
    pd_wipe(hash,sizeof(hash)); return 1;
}
/* EVP adds and validates PKCS#7 padding. Output is always at least n+16. */
static int cipher(Exchange *x,const Byte *src,int n,Byte *dest,int encrypt) {
    EVP_CIPHER_CTX *ctx=EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int a=0,b=0;
    int ok=EVP_CipherInit_ex(ctx,EVP_aes_128_cbc(),NULL,x->s->key,x->s->iv,encrypt)==1 &&
           EVP_CipherUpdate(ctx,dest,&a,src,n)==1 && EVP_CipherFinal_ex(ctx,dest+a,&b)==1;
    EVP_CIPHER_CTX_free(ctx);
    return ok?a+b:-1;
}
static int same(const Byte *a,const Byte *b,size_t n) {
    unsigned diff=0;
    for (size_t i=0;i<n;i++) diff|=a[i]^b[i];
    return !diff;
}
static void derive(Exchange *x,const char *label,Byte *result) {
    size_t n=strlen(label);
    memcpy(x->work+3-n,label,n);
    SHA256(x->work+3-n,64+n,result);
}
static int klap_start(Exchange *x,int probe) {
    Byte *local=x->work+3,*remote=local+16,hash[32];
    if (RAND_bytes(local,16)!=1) return TAP_INTERNAL;
    int rc=post(x,"/app/handshake1",local,16,0);
    if (rc) return rc;
    if (x->used!=48 || !x->s->cookie[0]) return TAP_PROTOCOL;
    if (probe) return TAP_OK;
    memcpy(remote,x->data,16);
    memcpy(remote+16,x->auth->klap,32);
    SHA256(local,64,hash);
    if (!same(hash,x->data+16,32)) return TAP_AUTH;
    TapoSession *s=x->s;
    derive(x,"lsk",hash); memcpy(s->key,hash,16);
    derive(x,"iv",hash); memcpy(s->iv,hash,12);
    s->seq=0;
    for (int i=28;i<32;i++) s->seq=(s->seq<<8)|hash[i];
    derive(x,"ldk",hash); memcpy(s->sign,hash,28);
    memcpy(x->work+80,remote,16); memcpy(x->work+96,local,16);
    memcpy(x->work+112,x->auth->klap,32);
    SHA256(x->work+80,64,hash);
    rc=post(x,"/app/handshake2",hash,32,0);
    pd_wipe(hash,sizeof(hash));
    return rc;
}
static int klap_call(Exchange *x,const char *request) {
    TapoSession *s=x->s;
    char path[64]; Byte hash[32];
    s->seq++;
    for (int i=0;i<4;i++) s->iv[15-i]=(Byte)(s->seq>>(8*i));
    snprintf(path,sizeof(path),"/app/request?seq=%d",(int)s->seq);
    int size=cipher(x,(const Byte *)request,(int)strlen(request),x->work+32,1);
    if (size<=0) return TAP_INTERNAL;
    memcpy(x->work,s->sign,28); memcpy(x->work+28,s->iv+12,4);
    SHA256(x->work,32+size,hash);
    memcpy(x->work,hash,32);
    int rc=post(x,path,x->work,32+size,0);
    if (rc) return rc;
    if (x->used<48 || x->used%16) return TAP_PROTOCOL;
    memcpy(x->work,s->sign,28); memcpy(x->work+28,s->iv+12,4);
    memcpy(x->work+32,x->data+32,x->used-32);
    SHA256(x->work,x->used,hash);
    if (!same(hash,x->data,32)) return TAP_DATA;
    int len=cipher(x,x->data+32,(int)x->used-32,x->plain,0);
    if (len<=0) return TAP_DATA;
    x->plain[len]=0;
    return TAP_OK;
}

/* Result documents borrow the exchange buffer until the next request. */
static int result(Json *j,const Byte *body,size_t len,int rejected) {
    if (!j_parse(j,(const char *)body,len)) return TAP_DATA;
    double code;
    if (!j_number(j,j_get(j,0,"error_code"),&code)) { j_free(j); return TAP_DATA; }
    if (code!=0) {
        j_free(j);
        if (code==-2203 || code==-40404) return TAP_LOCKED;
        if (code==9999 || code==-20651) return TAP_SESSION;
        return rejected;
    }
    return TAP_OK;
}
static int field(Json *j,const char *key) {
    return j_get(j,j_get(j,0,"result"),key);
}
#include "tpap_http.inc"

static int aes_call(Exchange *x,const char *request) {
    Byte encrypted[1040],base64[1400];
    char wrapped[1600],path[280]="/app";
    if (strlen(request)>1024) return TAP_INTERNAL;
    int n=cipher(x,(const Byte *)request,(int)strlen(request),encrypted,1);
    if (n<1) return TAP_INTERNAL;
    EVP_EncodeBlock(base64,encrypted,n);
    snprintf(wrapped,sizeof(wrapped),
             "{\"method\":\"securePassthrough\",\"params\":{\"request\":\"%s\"}}",base64);
    if (*x->s->token) snprintf(path,sizeof(path),"/app?token=%s",x->s->token);
    int rc=post(x,path,wrapped,strlen(wrapped),1);
    pd_wipe(path,sizeof(path));
    if (rc) return rc;
    Json j;
    rc=result(&j,x->data,x->used,TAP_SESSION);
    if (rc) return rc;
    int ok=j_string(&j,field(&j,"response"),(char *)x->plain,LIMIT);
    j_free(&j);
    n=ok?decode((char *)x->plain,x->work,LIMIT):-1;
    if (n<16 || n%16) return TAP_DATA;
    n=cipher(x,x->work,n,x->plain,0);
    if (n<1) return TAP_DATA;
    x->plain[n]=0;
    return TAP_OK;
}
/* Older SMART AES v2 devices require an ephemeral RSA-1024 public key. */
static int aes_start(Exchange *x,int probe) {
    RSA *key=RSA_new();
    BIGNUM *e=BN_new();
    Byte der[256],*cursor=der,pub[360];
    char message[640];
    int rc=TAP_INTERNAL;
    Json j;
    if (!key || !e || !BN_set_word(e,65537) || RSA_generate_key_ex(key,1024,e,NULL)!=1) goto done;
    int len=i2d_RSA_PUBKEY(key,&cursor);
    if (len<1 || len>256) goto done;
    EVP_EncodeBlock(pub,der,len);
    snprintf(message,sizeof(message),"{\"method\":\"handshake\",\"params\":{\"key\":"
             "\"-----BEGIN PUBLIC KEY-----\\n%s\\n-----END PUBLIC KEY-----\\n\"}}",pub);
    rc=post(x,"/app",message,strlen(message),1);
    if (rc) goto done;
    rc=result(&j,x->data,x->used,TAP_PROTOCOL);
    if (rc) goto done;
    int ok=j_string(&j,field(&j,"key"),(char *)x->plain,256);
    j_free(&j);
    if (!ok || !*x->s->cookie || decode((char *)x->plain,x->work,256)!=128 ||
        RSA_private_decrypt(128,x->work,x->plain,key,RSA_PKCS1_PADDING)!=32) {
        rc=TAP_PROTOCOL; goto done;
    }
    if (probe) goto done;
    memcpy(x->s->key,x->plain,16); memcpy(x->s->iv,x->plain+16,16);
    snprintf(message,sizeof(message),"{\"method\":\"login_device\",\"params\":{\"username\":\"%s\","
             "\"password2\":\"%s\"},\"request_time_milis\":%ld000}",
             x->auth->user,x->auth->password,(long)time(NULL));
    rc=aes_call(x,message);
    if (rc) goto done;
    rc=result(&j,x->plain,strlen((char *)x->plain),TAP_AUTH);
    if (rc) goto done;
    char *token=x->s->token;
    if (!j_string(&j,field(&j,"token"),token,sizeof(x->s->token)) || !*token) rc=TAP_DATA;
    j_free(&j);
    if (!rc && !token_ok(token)) rc=TAP_DATA;
done:
    pd_wipe(message,sizeof(message));
    BN_free(e); RSA_free(key);
    return rc;
}
static int rpc(Exchange *x,const char *method,const char *params,Json *j) {
    char request[448];
    snprintf(request,sizeof(request),"{\"method\":\"%s\",\"terminal_uuid\":\"%s\","
             "\"request_time_milis\":%ld000%s}",method,x->auth->terminal,(long)time(NULL),params);
    int rc=x->d->protocol==TAP_KLAP?klap_call(x,request):
           x->d->protocol==TAP_TPAP?tpap_call(x,request):aes_call(x,request);
    return rc?rc:result(j,x->plain,strlen((char *)x->plain),TAP_PROTOCOL);
}
static int number(Json *j,const char *name,int max) {
    double value;
    if (!j_number(j,field(j,name),&value) || !(value>=0 && value<=max) || (int)value!=value) return -1;
    return (int)value;
}
static int read_info(Exchange *x,int slot) {
    Json j;
    int rc=rpc(x,"get_device_info","",&j);
    if (rc) return rc;
    int m=field(&j,"model"),on,level=0;
    char id[sizeof(x->s->identity)];
    int lamp=j_equal(&j,m,"L530") || j_equal(&j,m,"L530E") || j_equal(&j,m,"L530B") || j_equal(&j,m,"L530EA");
    if (!(slot==TAP_BULB?lamp:j_equal(&j,m,"P115")) ||
        !j_equal(&j,field(&j,"type"),slot==TAP_BULB?"SMART.TAPOBULB":"SMART.TAPOPLUG")) rc=TAP_MODEL;
    else if (!j_string(&j,field(&j,"device_id"),id,sizeof(id)) || !*id ||
             !j_bool(&j,field(&j,"device_on"),&on) ||
             (slot==TAP_BULB && (level=number(&j,"brightness",100))<1)) rc=TAP_DATA;
    else if (*x->s->identity && strcmp(x->s->identity,id)) rc=TAP_CHANGED;
    else {
        strcpy(x->s->identity,id);
        x->d->on=on; x->d->brightness=level;
    }
    j_free(&j);
    return rc;
}
static int read_meter(Exchange *x) {
    Json j;
    TapoDevice *d=x->d;
    d->milliwatts=d->today_wh=d->month_wh=-1;
    int rc=rpc(x,"get_energy_usage","",&j);
    if (!rc) {
        d->milliwatts=number(&j,"current_power",30000000);
        d->today_wh=number(&j,"today_energy",1000000000);
        d->month_wh=number(&j,"month_energy",1000000000);
        j_free(&j);
    }
    if (rc && rc!=TAP_PROTOCOL) return rc;
    if (d->milliwatts<0) {
        rc=rpc(x,"get_current_power","",&j);
        if (!rc) {
            int watts=number(&j,"current_power",30000);
            if (watts>=0) d->milliwatts=watts*1000;
            j_free(&j);
        }
    }
    return rc==TAP_PROTOCOL ? TAP_OK : rc;
}
static void clear_session(TapoSession *s) {
    char id[sizeof(s->identity)];
    strcpy(id,s->identity); pd_wipe(s,sizeof(*s)); strcpy(s->identity,id);
}
/* Keep all HTTP statuses. A legacy AES error must not hide a denied
   KLAP handshake. No credential proof is sent by any of these checks. */
static int probe(Exchange *x) {
    TapoDevice *d=x->d;
    d->klap_http=d->aes_http=d->tpap_http=0;
    d->protocol=TAP_AUTO;
    clear_session(x->s);
    int rc=klap_start(x,1);
    d->klap_http=x->http;
    if (!rc) { d->protocol=TAP_KLAP; return TAP_OK; }
    if (rc==TAP_EXPIRED || rc==TAP_INTERNAL) return rc;
    clear_session(x->s);
    int newer=tpap_probe(x);
    d->tpap_http=x->http;
    if (!newer || newer==TAP_UNSUPPORTED || newer==TAP_CRYPTO) {
        d->protocol=TAP_TPAP;
        return newer;
    }
    if (newer==TAP_LOCKED || newer==TAP_EXPIRED || newer==TAP_INTERNAL) return newer;
    clear_session(x->s);
    int older=aes_start(x,1);
    d->aes_http=x->http;
    if (!older) { d->protocol=TAP_AES; return TAP_OK; }
    if (older==TAP_EXPIRED || older==TAP_LOCKED) return older;
    if (rc==TAP_SESSION || newer==TAP_SESSION || older==TAP_SESSION) return TAP_DENIED;
    return !d->klap_http && !d->aes_http && !d->tpap_http ? TAP_OFFLINE : TAP_PROTOCOL;
}
static int exchange(Exchange *x,int slot,TapoAction a,double expires) {
    TapoSession *s=x->s;
    TapoDevice *d=x->d;
    int rc;
    if (a.kind==TAP_PROBE) {
        rc=probe(x);
        d->probed=!rc;
        return rc;
    }
    if (!s->active) {
        clear_session(s);
        rc=d->protocol==TAP_KLAP?klap_start(x,0):d->protocol==TAP_AES?aes_start(x,0):
           d->protocol==TAP_TPAP?tpap_start(x):TAP_PROTOCOL;
        if (rc) return rc;
        s->active=1;
    }
    rc=read_info(x,slot);
    if (rc) return rc;
    if (a.kind==TAP_POWER || a.kind==TAP_LEVEL) {
        if (pd_monotonic()>expires || !tapo_current(x->generation)) return TAP_EXPIRED;
        int level=a.kind==TAP_LEVEL;
        if (level && (!d->on || slot!=TAP_BULB || a.value<1 || a.value>100)) return TAP_EXPIRED;
        if (!level && a.value!=0 && a.value!=1) return TAP_DATA;
        if ((level?d->brightness:d->on)!=a.value) {
            char params[80]; Json j;
            if (level) snprintf(params,sizeof(params),",\"params\":{\"brightness\":%d}",a.value);
            else snprintf(params,sizeof(params),",\"params\":{\"device_on\":%s}",a.value?"true":"false");
            rc=rpc(x,"set_device_info",params,&j);
            if (rc) return TAP_UNCONFIRMED;
            j_free(&j);
            if (read_info(x,slot) || (level?d->brightness:d->on)!=a.value) return TAP_UNCONFIRMED;
        }
    }
    return slot==TAP_PLUG?read_meter(x):TAP_OK;
}
int tapo_exchange(int slot,TapoDevice *d,TapoSession *s,const TapoAuth *auth,
                  TapoAction a,unsigned generation,double expires) {
    if (!tapo_valid_address(d->ip)) return TAP_DATA;
    Exchange *x=calloc(1,sizeof(*x));
    if (!x) return TAP_INTERNAL;
    x->d=d; x->s=s; x->auth=auth; x->generation=generation;
    int rc=exchange(x,slot,a,expires);
    if (rc || a.kind==TAP_PROBE) clear_session(s);
    pd_wipe(x,sizeof(*x)); free(x);
    return rc;
}
