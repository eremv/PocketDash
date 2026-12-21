/* The firmware SDK ships OpenSSL 1.0.2, which needs application-provided thread locks. */
#include <pthread.h>
#include <stdlib.h>
#ifdef PD_LEGACY_OPENSSL
#include <openssl/crypto.h>
#include <openssl/opensslv.h>
#endif

#if defined(PD_LEGACY_OPENSSL) && OPENSSL_VERSION_NUMBER < 0x10100000L
static pthread_mutex_t *locks;
static int lock_count;
static void locking(int mode, int index, const char *file, int line) {
    (void)file; (void)line;
    if (index < 0 || index >= lock_count) return;
    if (mode & CRYPTO_LOCK) pthread_mutex_lock(&locks[index]);
    else pthread_mutex_unlock(&locks[index]);
}
static unsigned long thread_id(void) { return (unsigned long)pthread_self(); }
int pd_ssl_init(void) {
    int i;
    // Respect callbacks already installed by the device runtime.
    if (CRYPTO_get_locking_callback()) return 1;
    lock_count = CRYPTO_num_locks();
    if (lock_count < 1 || lock_count > 4096) return 0;
    locks = calloc((size_t)lock_count, sizeof(*locks)); if (!locks) return 0;
    for (i = 0; i < lock_count; i++) {
        if (pthread_mutex_init(&locks[i], NULL)) {
            while (i--) pthread_mutex_destroy(&locks[i]);
            free(locks); locks = NULL; lock_count = 0; return 0;
        }
    }
    CRYPTO_set_id_callback(thread_id); CRYPTO_set_locking_callback(locking); return 1;
}
void pd_ssl_cleanup(void) {
    int i; if (!locks) return;
    CRYPTO_set_locking_callback(NULL); CRYPTO_set_id_callback(NULL);
    for (i = 0; i < lock_count; i++) pthread_mutex_destroy(&locks[i]);
    free(locks); locks = NULL; lock_count = 0;
}
#else
int pd_ssl_init(void) { return 1; }
void pd_ssl_cleanup(void) {}
#endif
