/* Local TPAP account sessions. SPAKE2+ on P-256, HKDF-SHA256 and AES-CCM.
   The device must confirm its key before any encrypted device request. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include "tapo_private.h"
#include <string.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/obj_mac.h>
#include <openssl/sha.h>

/* Some readers ship a reduced libcrypto. Keep KLAP, AES and the dashboard
   usable even if one of the additional TPAP algorithms is unavailable. */
#if defined(__linux__) && defined(PD_LEGACY_OPENSSL)
#pragma weak EC_GROUP_new_by_curve_name
#pragma weak EC_GROUP_free
#pragma weak EC_GROUP_get_order
#pragma weak EC_POINT_new
#pragma weak EC_POINT_clear_free
#pragma weak EC_POINT_oct2point
#pragma weak EC_POINT_point2oct
#pragma weak EC_POINT_is_on_curve
#pragma weak EC_POINT_is_at_infinity
#pragma weak EC_POINT_mul
#pragma weak EC_POINT_add
#pragma weak EC_POINT_invert
#pragma weak BN_CTX_new
#pragma weak BN_CTX_free
#pragma weak BN_bin2bn
#pragma weak BN_nnmod
#pragma weak BN_rand_range
#pragma weak BN_num_bits
#pragma weak BN_bn2bin
#pragma weak BN_clear_free
#pragma weak EVP_sha256
#pragma weak HMAC
#pragma weak PKCS5_PBKDF2_HMAC
#pragma weak EVP_aes_128_ccm
#pragma weak EVP_CIPHER_CTX_ctrl
int tpap_available(void) {
    return EC_GROUP_new_by_curve_name &&
           EC_GROUP_free &&
           EC_GROUP_get_order &&
           EC_POINT_new &&
           EC_POINT_clear_free &&
           EC_POINT_oct2point &&
           EC_POINT_point2oct &&
           EC_POINT_is_on_curve &&
           EC_POINT_is_at_infinity &&
           EC_POINT_mul &&
           EC_POINT_add &&
           EC_POINT_invert &&
           BN_CTX_new &&
           BN_CTX_free &&
           BN_bin2bn &&
           BN_nnmod &&
           BN_rand_range &&
           BN_num_bits &&
           BN_bn2bin &&
           BN_clear_free &&
           EVP_sha256 &&
           HMAC &&
           PKCS5_PBKDF2_HMAC &&
           EVP_aes_128_ccm &&
           EVP_CIPHER_CTX_ctrl;
}
#else
int tpap_available(void) { return 1; }
#endif

/* Standard compressed SPAKE2+ P-256 points from RFC 9383. */
static const Byte fixed[2][33]={
    {0x02,0x88,0x6e,0x2f,0x97,0xac,0xe4,0x6e,0x55,0xba,0x9d,0xd7,0x24,0x25,0x79,0xf2,0x99,0x3b,0x64,0xe1,0x6e,0xf3,0xdc,0xab,0x95,0xaf,0xd4,0x97,0x33,0x3d,0x8f,0xa1,0x2f},
    {0x03,0xd8,0xbb,0xd6,0xc6,0x39,0xc6,0x29,0x37,0xb0,0x4d,0x99,0x7f,0x38,0xc3,0x77,0x07,0x19,0xc6,0x29,0xd7,0x01,0x4d,0x49,0xa2,0x4b,0x4f,0x98,0xba,0xa1,0x29,0x2b,0x49}
};

static int mac(const Byte *key,int size,const Byte *data,int len,Byte *out) {
    unsigned n=0;
    return HMAC(EVP_sha256(),key,size,data,len,out,&n)!=NULL && n==32;
}
/* RFC 5869, one 32-byte input key, at most two output blocks. */
static int expand(const Byte secret[32],const char *salt,const char *info,Byte *dest,int n) {
    Byte prk[32],block[32],buf[80],zero[32]={0};
    int used=0,ok=0,len=(int)strlen(info);
    if (len>46 || n>64 || !mac(salt?(const Byte *)salt:zero,salt?(int)strlen(salt):32,secret,32,prk)) goto done;
    for (int ctr=1;n>0;ctr++) {
        memcpy(buf+used,info,len); buf[used+len]=(Byte)ctr;
        if (!mac(prk,32,buf,used+len+1,block)) goto done;
        int take=n<32?n:32;
        memcpy(dest,block,take); dest+=take; n-=take;
        memcpy(buf,block,32); used=32;
    }
    ok=1;
done:
    pd_wipe(prk,sizeof(prk)); pd_wipe(block,sizeof(block)); pd_wipe(buf,sizeof(buf));
    return ok;
}
static void append(Byte **p,const Byte *value,int length) {
    /* Transcript lengths are 64-bit little endian, all values are <=65. */
    memset(*p,0,8); **p=(Byte)length; *p+=8;
    if (length) { memcpy(*p,value,length); *p+=length; }
}
static int keys(TpapHandshake *h,Byte points[6][65],const BIGNUM *w) {
    Byte context[71],digest[32],scalar[32]={0},transcript[534],*cursor=transcript;
    Byte confirm[64],shared[32];
    int n=(BN_num_bits(w)+7)/8;
    if (!n || n>32 || BN_bn2bin(w,scalar+32-n)!=n) return 0;
    memcpy(context,"PAKE V1",7); memcpy(context+7,h->local,32); memcpy(context+39,h->remote,32);
    SHA256(context,sizeof(context),digest);
    append(&cursor,digest,32);
    append(&cursor,NULL,0); append(&cursor,NULL,0);
    for (int i=0;i<6;i++) append(&cursor,points[i],65);
    append(&cursor,scalar,32);
    SHA256(transcript,(size_t)(cursor-transcript),digest);
    int ok=expand(digest,NULL,"ConfirmationKeys",confirm,64) &&
           expand(digest,NULL,"SharedKey",shared,32) &&
           mac(confirm,32,points[3],65,h->proof) &&
           mac(confirm+32,32,points[2],65,h->expected) &&
           expand(shared,"tp-kdf-salt-aes128-key","tp-kdf-info-aes128-key",h->key,16) &&
           expand(shared,"tp-kdf-salt-aes128-iv","tp-kdf-info-aes128-iv",h->nonce,12);
    pd_wipe(scalar,sizeof(scalar)); pd_wipe(transcript,sizeof(transcript));
    pd_wipe(digest,sizeof(digest)); pd_wipe(confirm,sizeof(confirm)); pd_wipe(shared,sizeof(shared));
    return ok;
}
int tpap_compute(TpapHandshake *h,const char *credential) {
    if (!tpap_available() || !credential || !*credential || h->iterations<1 || h->iterations>100000 ||
        h->salt_len<1 || h->salt_len>64 || (h->peer_len!=65 && h->peer_len!=33) ||
        (h->peer_len==65 ? h->peer[0]!=4 : (h->peer[0]!=2 && h->peer[0]!=3))) return 0;
    enum { M,N,X,Y,Z,V,T,COUNT };
    EC_GROUP *curve=EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *p[COUNT]={0};
    BN_CTX *ctx=BN_CTX_new();
    BIGNUM *order=BN_new(),*x=BN_new(),*w0=BN_new(),*w1=BN_new();
    Byte material[80],points[6][65];
    int ok=0;
    if (!curve || !ctx || !order || !x || !w0 || !w1 || !EC_GROUP_get_order(curve,order,ctx)) goto done;
    for (int i=0;i<COUNT;i++) if (!(p[i]=EC_POINT_new(curve))) goto done;
    if (!EC_POINT_oct2point(curve,p[Y],h->peer,h->peer_len,ctx) ||
        EC_POINT_is_on_curve(curve,p[Y],ctx)!=1 || EC_POINT_is_at_infinity(curve,p[Y]) ||
        !EC_POINT_oct2point(curve,p[M],fixed[0],33,ctx) ||
        !EC_POINT_oct2point(curve,p[N],fixed[1],33,ctx)) goto done;
    if (!PKCS5_PBKDF2_HMAC(credential,(int)strlen(credential),h->salt,h->salt_len,h->iterations,
                            EVP_sha256(),80,material) ||
        !BN_bin2bn(material,40,w0) || !BN_bin2bn(material+40,40,w1) ||
        !BN_nnmod(w0,w0,order,ctx) || !BN_nnmod(w1,w1,order,ctx) ||
        !BN_num_bits(w0) || !BN_num_bits(w1)) goto done;
    do { if (!BN_rand_range(x,order)) goto done; } while (!BN_num_bits(x));
    /* X = xG + w0 M, T = Y - w0 N, Z = xT, V = w1 T. */
    if (!EC_POINT_mul(curve,p[X],x,NULL,NULL,ctx) ||
        !EC_POINT_mul(curve,p[T],NULL,p[M],w0,ctx) || !EC_POINT_add(curve,p[X],p[X],p[T],ctx) ||
        !EC_POINT_mul(curve,p[T],NULL,p[N],w0,ctx) || !EC_POINT_invert(curve,p[T],ctx) ||
        !EC_POINT_add(curve,p[T],p[Y],p[T],ctx) || EC_POINT_is_at_infinity(curve,p[T]) ||
        !EC_POINT_mul(curve,p[Z],NULL,p[T],x,ctx) || !EC_POINT_mul(curve,p[V],NULL,p[T],w1,ctx)) goto done;
    for (int i=0;i<6;i++)
        if (EC_POINT_point2oct(curve,p[i],POINT_CONVERSION_UNCOMPRESSED,points[i],65,ctx)!=65) goto done;
    memcpy(h->share,points[X],65);
    ok=keys(h,points,w0);
done:
    pd_wipe(points,sizeof(points)); pd_wipe(material,sizeof(material));
    for (int i=0;i<COUNT;i++) EC_POINT_clear_free(p[i]);
    BN_clear_free(x); BN_clear_free(w0); BN_clear_free(w1); BN_free(order);
    BN_CTX_free(ctx); EC_GROUP_free(curve);
    return ok;
}

/* Frame body is ciphertext followed by a 16-byte authentication tag. */
int tpap_ccm(const TapoSession *s,const Byte *seq,const Byte *input,int n,Byte *out,int encrypt) {
    if (!tpap_available()) return -1;
    if (!encrypt) n-=16;
    if (n<=0 || n>16384) return -1;
    Byte nonce[12],tag[16];
    memcpy(nonce,s->iv,8); memcpy(nonce+8,seq,4);
    if (!encrypt) memcpy(tag,input+n,16);
    EVP_CIPHER_CTX *ctx=EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int size=0,rc=-1;
    if (EVP_CipherInit_ex(ctx,EVP_aes_128_ccm(),NULL,NULL,NULL,encrypt)!=1 ||
        EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_CCM_SET_IVLEN,12,NULL)!=1 ||
        EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_CCM_SET_TAG,16,encrypt?NULL:tag)!=1 ||
        EVP_CipherInit_ex(ctx,NULL,NULL,s->key,nonce,encrypt)!=1 ||
        EVP_CipherUpdate(ctx,NULL,&size,NULL,n)!=1 ||
        EVP_CipherUpdate(ctx,out,&size,input,n)!=1 || size!=n) goto done;
    if (encrypt && (EVP_CipherFinal_ex(ctx,out+n,&size)!=1 || size!=0 ||
                    EVP_CIPHER_CTX_ctrl(ctx,EVP_CTRL_CCM_GET_TAG,16,out+n)!=1)) goto done;
    rc=encrypt?n+16:n;
done:
    EVP_CIPHER_CTX_free(ctx);
    return rc;
}
