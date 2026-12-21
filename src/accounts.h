#ifndef PD_ACCOUNTS_H
#define PD_ACCOUNTS_H
#include <stddef.h>

/* Only call open/close outside the lifetime of the device workers. */
enum { PD_ACCOUNT_ARISTON, PD_ACCOUNT_L530, PD_ACCOUNT_P115, PD_ACCOUNT_ECOFLOW, PD_ACCOUNT_RIVER, PD_ACCOUNT_COUNT };
enum { PD_STORE_OK, PD_STORE_UNAVAILABLE, PD_STORE_INVALID, PD_STORE_DELETE };
void pd_reader_accounts(const char *dir);
int pd_accounts_open(const char *dir,const unsigned char seed[32],const char *device,const char *profile);
void pd_accounts_close(void);
int pd_account_save(int slot,const void *record,size_t size);
int pd_account_load(int slot,void *record,size_t size);
/* A valid legacy record is a prefix. The new fields are always cleared. */
int pd_account_load_legacy(int slot,void *record,size_t size,size_t legacy);
void pd_account_forget(int slot);
int pd_account_notice(void);
#endif
