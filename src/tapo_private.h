#ifndef PD_TAPO_PRIVATE_H
#define PD_TAPO_PRIVATE_H
#include "tapo.h"
typedef unsigned char Byte;
typedef struct {
    Byte klap[32];
    char user[60],password[60],terminal[25];
    char initial[512]; /* Only needed by the TPAP account-pair profile. */
} TapoAuth;
typedef struct {
    char cookie[160],token[256],identity[96];
    unsigned seq;
    Byte key[16],iv[16],sign[28];
    int active,needs_pair;
    char terminal[25];
} TapoSession;
typedef struct {
    Byte local[32],remote[32],salt[64],peer[65];
    int salt_len,peer_len,iterations;
    Byte share[65],proof[32],expected[32],key[16],nonce[12];
} TpapHandshake;
int tpap_available(void);
int tpap_compute(TpapHandshake *h,const char *credential);
int tpap_ccm(const TapoSession *s,const Byte *seq,const Byte *input,int n,Byte *out,int encrypt);
int tapo_authorize(TapoAuth *out,const char *user,const char *password);
int tapo_exchange(int slot,TapoDevice *d,TapoSession *session,const TapoAuth *auth,
                  TapoAction action,unsigned generation,double expires);
int tapo_current(unsigned generation);
#endif
