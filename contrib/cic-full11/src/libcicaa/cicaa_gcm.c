/* AES-GCM: old or fast implementation, see cicaa_gcm.h. */
#include <string.h>
#include "cicaa_gcm.h"

void cicaaf_gcm_init(void *c);
void cicaaf_gcm_free(void *c);
int cicaaf_gcm_setkey(void *c, mbedtls_cipher_id_t id, const unsigned char *key, unsigned int bits);
int cicaaf_gcm_starts(void *c, int mode, const unsigned char *iv, size_t ivn);
int cicaaf_gcm_update_ad(void *c, const unsigned char *ad, size_t adn);
int cicaaf_gcm_update(void *c, const unsigned char *in, size_t n, unsigned char *out, size_t outsz, size_t *outn);
int cicaaf_gcm_finish(void *c, unsigned char *out, size_t outsz, size_t *outn, unsigned char *tag, size_t tagn);
int cicaaf_gcm_crypt_and_tag(void *c, int mode, size_t n, const unsigned char *iv, size_t ivn, const unsigned char *ad,
                             size_t adn, const unsigned char *in, unsigned char *out, size_t tagn, unsigned char *tag);
int cicaaf_gcm_auth_decrypt(void *c, size_t n, const unsigned char *iv, size_t ivn, const unsigned char *ad, size_t adn,
                            const unsigned char *tag, size_t tagn, const unsigned char *in, unsigned char *out);

int aa_gcm_fast_init(void);              /* aa_gcm_fast.c, built with the names and layout of the fast copy */
const char *aa_gcm_kernel(void);
int aa_gcm_fast_decrypt(const void *g, const uint8_t iv[12], const uint8_t *aad, size_t aadlen, const uint8_t *in, size_t len,
                        const uint8_t tag[16], uint8_t *out);     /* 0 ok, 1 not for it, -2 wrong tag (out cleared) */
static int g_kernel = 0;
static int g_fast = 0;              /* for contexts made from now on; an existing one keeps its own */

void cicaa_gcm_init(cicaa_gcm_context *c)
{
    c->fast = g_fast;
    if (c->fast) cicaaf_gcm_init(c->u.fast); else mbedtls_gcm_init(&c->u.old);
}
void cicaa_gcm_free(cicaa_gcm_context *c)
{
    if (!c) return;
    if (c->fast) cicaaf_gcm_free(c->u.fast); else mbedtls_gcm_free(&c->u.old);
}
int cicaa_gcm_setkey(cicaa_gcm_context *c, mbedtls_cipher_id_t id, const unsigned char *key, unsigned int bits)
{
    return c->fast ? cicaaf_gcm_setkey(c->u.fast, id, key, bits) : mbedtls_gcm_setkey(&c->u.old, id, key, bits);
}
int cicaa_gcm_starts(cicaa_gcm_context *c, int mode, const unsigned char *iv, size_t ivn)
{
    return c->fast ? cicaaf_gcm_starts(c->u.fast, mode, iv, ivn) : mbedtls_gcm_starts(&c->u.old, mode, iv, ivn);
}
int cicaa_gcm_update_ad(cicaa_gcm_context *c, const unsigned char *ad, size_t adn)
{
    return c->fast ? cicaaf_gcm_update_ad(c->u.fast, ad, adn) : mbedtls_gcm_update_ad(&c->u.old, ad, adn);
}
int cicaa_gcm_update(cicaa_gcm_context *c, const unsigned char *in, size_t n, unsigned char *out, size_t outsz, size_t *outn)
{
    return c->fast ? cicaaf_gcm_update(c->u.fast, in, n, out, outsz, outn)
                   : mbedtls_gcm_update(&c->u.old, in, n, out, outsz, outn);
}
int cicaa_gcm_finish(cicaa_gcm_context *c, unsigned char *out, size_t outsz, size_t *outn, unsigned char *tag, size_t tagn)
{
    return c->fast ? cicaaf_gcm_finish(c->u.fast, out, outsz, outn, tag, tagn)
                   : mbedtls_gcm_finish(&c->u.old, out, outsz, outn, tag, tagn);
}
int cicaa_gcm_crypt_and_tag(cicaa_gcm_context *c, int mode, size_t n, const unsigned char *iv, size_t ivn,
                            const unsigned char *ad, size_t adn, const unsigned char *in, unsigned char *out,
                            size_t tagn, unsigned char *tag)
{
    return c->fast ? cicaaf_gcm_crypt_and_tag(c->u.fast, mode, n, iv, ivn, ad, adn, in, out, tagn, tag)
                   : mbedtls_gcm_crypt_and_tag(&c->u.old, mode, n, iv, ivn, ad, adn, in, out, tagn, tag);
}
int cicaa_gcm_auth_decrypt(cicaa_gcm_context *c, size_t n, const unsigned char *iv, size_t ivn,
                           const unsigned char *ad, size_t adn, const unsigned char *tag, size_t tagn,
                           const unsigned char *in, unsigned char *out)
{
    if (g_kernel && c->fast && ivn == 12 && tagn == 16) {
        int rc = aa_gcm_fast_decrypt(c->u.fast, iv, ad, adn, in, n, tag, out);
        if (rc == 0) return 0;
        if (rc < 0) return MBEDTLS_ERR_GCM_AUTH_FAILED;
    }
    return c->fast ? cicaaf_gcm_auth_decrypt(c->u.fast, n, iv, ivn, ad, adn, tag, tagn, in, out)
                   : mbedtls_gcm_auth_decrypt(&c->u.old, n, iv, ivn, ad, adn, tag, tagn, in, out);
}

/* 100 bytes sealed by both must be the same, and fast must open them and refuse a wrong tag. */
static int fast_check(void)
{
    static cicaa_gcm_context o, f;
    unsigned char key[16], iv[12], ad[13], p[100], x[100], y[100], t[16], v[16];
    unsigned i;
    int ok;
    for (i = 0; i < sizeof p; ++i) p[i] = (unsigned char)(i * 73 + 41);
    memcpy(key, p + 3, 16); memcpy(iv, p + 21, 12); memcpy(ad, p + 40, 13);
    g_fast = 0; cicaa_gcm_init(&o);
    g_fast = 1; cicaa_gcm_init(&f); g_fast = 0;
    ok = cicaa_gcm_setkey(&o, MBEDTLS_CIPHER_ID_AES, key, 128) == 0 && cicaa_gcm_setkey(&f, MBEDTLS_CIPHER_ID_AES, key, 128) == 0
      && cicaa_gcm_crypt_and_tag(&o, MBEDTLS_GCM_ENCRYPT, sizeof p, iv, 12, ad, 13, p, x, 16, t) == 0
      && cicaa_gcm_crypt_and_tag(&f, MBEDTLS_GCM_ENCRYPT, sizeof p, iv, 12, ad, 13, p, y, 16, v) == 0
      && memcmp(x, y, sizeof x) == 0 && memcmp(t, v, 16) == 0
      && cicaa_gcm_auth_decrypt(&f, sizeof p, iv, 12, ad, 13, t, 16, x, y) == 0 && memcmp(y, p, sizeof p) == 0;
    t[5] ^= 1;
    ok = ok && cicaa_gcm_auth_decrypt(&f, sizeof p, iv, 12, ad, 13, t, 16, x, y) != 0;
    cicaa_gcm_free(&o); cicaa_gcm_free(&f);
    return ok;
}
const char *cicaa_gcm_kernel(int want)
{
    g_kernel = 0;
    if (!want) return "mbed TLS (sh4crypto.off)";
    if (!g_fast) return "mbed TLS (fast crypto is off)";
    g_kernel = aa_gcm_fast_init() == 0;
    return aa_gcm_kernel();
}
int cicaa_gcm_select(int want)
{
    g_kernel = 0;
    g_fast = 0;
    if (!want) return 0;
    if (!fast_check()) return -1;
    g_fast = 1;
    return 1;
}
