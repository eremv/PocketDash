/* The TPAP root endpoint is distinct from /app. The only password mode
   used here is the owner's account on SMART bulbs and sockets. */
static int token_ok(const char *token) {
    if (!*token) return 0;
    for (const char *p=token;*p;p++)
        if (!((*p>='0'&&*p<='9') || (*p>='A'&&*p<='Z') || (*p>='a'&&*p<='z') ||
              *p=='-' || *p=='_' || *p=='.')) return 0;
    return 1;
}
static int login_step(Exchange *x,const char *message,Json *j,int rejected) {
    int rc=post(x,"/",message,strlen(message),1);
    if (rc) return rc;
    return result(j,x->data,x->used,rejected);
}
static int tpap_probe(Exchange *x) {
    Json j;
    int rc=login_step(x,"{\"method\":\"login\",\"params\":{\"sub_method\":\"discover\"}}",
                      &j,TAP_PROTOCOL);
    if (rc) return rc;
    int meta=field(&j,"tpap");
    int tls=j_get(&j,meta,"tls"),port=j_get(&j,meta,"port"),pake=j_get(&j,meta,"pake");
    double v;
    int account=0;
    for (int i=0;i<16;i++) {
        int item=j_at(&j,pake,i);
        if (item<0) break;
        if (j_number(&j,item,&v) && v==2) account=1;
    }
    if (meta<0 || j.tokens[meta].type!=J_OBJECT) rc=TAP_PROTOCOL;
    else if (!account || (tls>=0 && (!j_number(&j,tls,&v) || v!=0)) ||
             (port>=0 && (!j_number(&j,port,&v) || v!=80))) rc=TAP_UNSUPPORTED;
    else if (!tpap_available()) rc=TAP_CRYPTO;
    j_free(&j);
    return rc;
}
static int read64(Json *j,const char *name,Byte *dest,int cap) {
    char text[160]; Byte bin[120];
    if (!j_string(j,field(j,name),text,sizeof(text))) return -1;
    int n=decode(text,bin,sizeof(bin));
    if (n<=0 || n>cap) return -1;
    memcpy(dest,bin,n);
    return n;
}
static int tpap_register(Exchange *x,TpapHandshake *h) {
    char msg[480],random[48];
    if (RAND_bytes(h->local,32)!=1) return TAP_INTERNAL;
    EVP_EncodeBlock((Byte *)random,h->local,32);
    /* The fixed protocol username identifies the IoT login flow.
       Authentication uses the entered account's proof only. */
    snprintf(msg,sizeof(msg),"{\"method\":\"login\",\"params\":{\"sub_method\":\"pake_register\","
             "\"username\":\"21232f297a57a5a743894a0e4a801fc3\",\"user_random\":\"%s\","
             "\"cipher_suites\":[1],\"encryption\":[\"aes_128_ccm\"],\"passcode_type\":\"userpw\"}}",random);
    Json j;
    int rc=login_step(x,msg,&j,TAP_AUTH);
    if (rc) return rc;
    int extra=field(&j,"extra_crypt"),iterations=field(&j,"iterations");
    double rounds=10000,suite;
    char digest[48]={0};
    const char *credential=NULL;
    h->peer_len=read64(&j,"dev_share",h->peer,65);
    h->salt_len=read64(&j,"dev_salt",h->salt,64);
    if (!j_number(&j,field(&j,"cipher_suites"),&suite) || suite!=1 ||
        !j_equal(&j,field(&j,"encryption"),"aes_128_ccm")) rc=TAP_UNSUPPORTED;
    else if ((iterations>=0 && !j_number(&j,iterations,&rounds)) ||
             !(rounds>=1 && rounds<=100000) || rounds!=(int)rounds ||
             read64(&j,"dev_random",h->remote,32)!=32 || h->salt_len<1 ||
             (h->peer_len!=65 && h->peer_len!=33)) rc=TAP_DATA;
    else if (extra<0 || j.tokens[extra].type==J_NULL ||
             (j.tokens[extra].type==J_OBJECT && !j.tokens[extra].count)) {
        if (*x->auth->initial) {
            credential=x->auth->initial;
            x->s->needs_pair=1;
        }
        else rc=TAP_SESSION;
    } else {
        double encoding;
        int params=j_get(&j,extra,"params");
        if (!j_equal(&j,j_get(&j,extra,"type"),"password_shadow") ||
            !j_number(&j,j_get(&j,params,"passwd_id"),&encoding) || encoding!=2) rc=TAP_UNSUPPORTED;
        else if (decode(x->auth->password,(Byte *)digest,sizeof(digest))!=40) rc=TAP_INTERNAL;
        else { digest[40]=0; credential=digest; }
    }
    j_free(&j);
    if (!rc) {
        h->iterations=(int)rounds;
        if (!tpap_compute(h,credential)) rc=TAP_DATA;
    }
    pd_wipe(digest,sizeof(digest));
    return rc;
}
static int tpap_share(Exchange *x,TpapHandshake *h) {
    char msg[380],share[100],proof[48];
    Byte response[32];
    EVP_EncodeBlock((Byte *)share,h->share,65);
    EVP_EncodeBlock((Byte *)proof,h->proof,32);
    snprintf(msg,sizeof(msg),"{\"method\":\"login\",\"params\":{\"sub_method\":\"pake_share\","
             "\"user_share\":\"%s\",\"user_confirm\":\"%s\"}}",share,proof);
    Json j;
    int rc=login_step(x,msg,&j,TAP_AUTH);
    pd_wipe(msg,sizeof(msg)); pd_wipe(proof,sizeof(proof));
    if (rc) return rc;
    TapoSession *s=x->s;
    double seq;
    if (read64(&j,"dev_confirm",response,32)!=32 || !same(response,h->expected,32)) rc=TAP_AUTH;
    else if (!j_string(&j,field(&j,"stok"),s->token,sizeof(s->token)) || !token_ok(s->token) ||
             !j_number(&j,field(&j,"start_seq"),&seq) || !(seq>=0 && seq<4294967295.) ||
             (unsigned)seq!=seq) rc=TAP_DATA;
    else {
        s->seq=(unsigned)seq;
        memcpy(s->key,h->key,16); memcpy(s->iv,h->nonce,12);
    }
    j_free(&j);
    return rc;
}
static int tpap_start(Exchange *x) {
    TpapHandshake h={0};
    int rc=tpap_register(x,&h);
    if (!rc) rc=tpap_share(x,&h);
    pd_wipe(&h,sizeof(h));
    return rc;
}
static int tpap_call(Exchange *x,const char *request) {
    TapoSession *s=x->s;
    if (s->seq==0xffffffffu) return TAP_SESSION;
    unsigned seq=s->seq++;
    for (int i=0;i<4;i++) x->work[3-i]=(Byte)(seq>>(8*i));
    int n=tpap_ccm(s,x->work,(const Byte *)request,(int)strlen(request),x->work+4,1);
    if (n<1) return TAP_CRYPTO;
    char path[280];
    snprintf(path,sizeof(path),"/stok=%s/ds",s->token);
    int rc=post(x,path,x->work,n+4,0);
    pd_wipe(path,sizeof(path));
    if (rc) return rc;
    if (x->used<21 || !same(x->data,x->work,4)) return TAP_SESSION;
    int len=tpap_ccm(s,x->data,x->data+4,(int)x->used-4,x->plain,0);
    if (len<1) return TAP_DATA;
    x->plain[len]=0;
    return TAP_OK;
}
