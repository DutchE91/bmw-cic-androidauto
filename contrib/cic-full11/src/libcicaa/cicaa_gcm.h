/* FULL11d: AES-GCM twice in this library, chosen per session.
 *   old:  mbed TLS as FULL7..FULL11c built it (-Os, 4-bit GHASH table, generic cipher layer per block)
 *   fast: beterFlowControl's way (-O3, 8-bit GHASH table, block-cipher layer, mbedtls-gcm-aligned.patch), names cicaaf_*
 * build.py includes this file into cipher.c and cipher_wrap.c, the only users of GCM: their mbedtls_gcm_* calls land in
 * cicaa_gcm.c, which hands them to the implementation the context was made for. */
#ifndef CICAA_GCM_H
#define CICAA_GCM_H
#ifndef MBEDTLS_ALLOW_PRIVATE_ACCESS
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#endif
#include "mbedtls/gcm.h"
#include "cicaa_gcm_size.h"

typedef struct {
    int fast;
    union { mbedtls_gcm_context old; uint64_t fast[CICAA_GCM_FAST_SIZE / 8]; } u;
} cicaa_gcm_context;

/* Before a session. want: 0 old, 1 fast. Returns what is used: 1 fast, 0 old, -1 old because fast failed its check. */
int cicaa_gcm_select(int want);
/* FULL11g: open records with upstream's block kernel (aa_gcm_fast.c, SH4 assembler), only in fast sessions and only after it
 * gave the same as mbed TLS in its self-test. want 0: off. Returns its name for the log. */
const char *cicaa_gcm_kernel(int want);

void cicaa_gcm_init(cicaa_gcm_context *c);
void cicaa_gcm_free(cicaa_gcm_context *c);
int cicaa_gcm_setkey(cicaa_gcm_context *c, mbedtls_cipher_id_t id, const unsigned char *key, unsigned int bits);
int cicaa_gcm_starts(cicaa_gcm_context *c, int mode, const unsigned char *iv, size_t ivn);
int cicaa_gcm_update_ad(cicaa_gcm_context *c, const unsigned char *ad, size_t adn);
int cicaa_gcm_update(cicaa_gcm_context *c, const unsigned char *in, size_t n, unsigned char *out, size_t outsz, size_t *outn);
int cicaa_gcm_finish(cicaa_gcm_context *c, unsigned char *out, size_t outsz, size_t *outn, unsigned char *tag, size_t tagn);
int cicaa_gcm_crypt_and_tag(cicaa_gcm_context *c, int mode, size_t n, const unsigned char *iv, size_t ivn,
                            const unsigned char *ad, size_t adn, const unsigned char *in, unsigned char *out,
                            size_t tagn, unsigned char *tag);
int cicaa_gcm_auth_decrypt(cicaa_gcm_context *c, size_t n, const unsigned char *iv, size_t ivn,
                           const unsigned char *ad, size_t adn, const unsigned char *tag, size_t tagn,
                           const unsigned char *in, unsigned char *out);

#ifdef CICAA_GCM_REDIRECT
#define mbedtls_gcm_context       cicaa_gcm_context
#define mbedtls_gcm_init          cicaa_gcm_init
#define mbedtls_gcm_free          cicaa_gcm_free
#define mbedtls_gcm_setkey        cicaa_gcm_setkey
#define mbedtls_gcm_starts        cicaa_gcm_starts
#define mbedtls_gcm_update_ad     cicaa_gcm_update_ad
#define mbedtls_gcm_update        cicaa_gcm_update
#define mbedtls_gcm_finish        cicaa_gcm_finish
#define mbedtls_gcm_crypt_and_tag cicaa_gcm_crypt_and_tag
#define mbedtls_gcm_auth_decrypt  cicaa_gcm_auth_decrypt
#endif
#endif
