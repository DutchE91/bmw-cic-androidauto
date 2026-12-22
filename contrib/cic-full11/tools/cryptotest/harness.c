/* PC test only, never on the stick: the crypto objects of this build, linked with a tiny libc, run by sh4emu.cs. */
#include <string.h>
#include "mbedtls/cipher.h"
#include "cicaa_gcm.h"
typedef struct { unsigned fast, bits, ivn, adn, n, tagn; unsigned char *key, *iv, *ad, *in, *out; unsigned outsz, outn; } req;
static mbedtls_cipher_context_t c;
static const char *kname;
#define KWANT 's'      /* the test only runs with the SH4 assembler in use */
/* the way ssl_msg.c does it: cipher layer, tag appended */
int t_run(req *r, int dec)
{
    int rc; size_t olen = 0;
    cicaa_gcm_select(0); if (r->fast && (cicaa_gcm_select(1) != 1 || !(kname = cicaa_gcm_kernel(1)) || kname[0] != KWANT)) return -99999;
    mbedtls_cipher_init(&c);
    if ((rc = mbedtls_cipher_setup(&c, mbedtls_cipher_info_from_values(MBEDTLS_CIPHER_ID_AES, r->bits, MBEDTLS_MODE_GCM)))) return rc;
    if ((rc = mbedtls_cipher_setkey(&c, r->key, r->bits, dec ? MBEDTLS_DECRYPT : MBEDTLS_ENCRYPT))) return rc;
    rc = dec ? mbedtls_cipher_auth_decrypt_ext(&c, r->iv, r->ivn, r->ad, r->adn, r->in, r->n, r->out, r->outsz, &olen, r->tagn)
             : mbedtls_cipher_auth_encrypt_ext(&c, r->iv, r->ivn, r->ad, r->adn, r->in, r->n, r->out, r->outsz, &olen, r->tagn);
    r->outn = olen;
    mbedtls_cipher_free(&c);
    return rc;
}
/* streaming, in chunks of 'step' bytes, over the redirected interface */
static cicaa_gcm_context g;
int t_stream(req *r, int dec, unsigned step)
{
    size_t o; unsigned at = 0, k; int rc;
    cicaa_gcm_select(0); if (r->fast && (cicaa_gcm_select(1) != 1 || !(kname = cicaa_gcm_kernel(1)) || kname[0] != KWANT)) return -99999;
    cicaa_gcm_init(&g);
    if ((rc = cicaa_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, r->key, r->bits))) return rc;
    if ((rc = cicaa_gcm_starts(&g, dec ? 0 : 1, r->iv, r->ivn))) return rc;
    for (at = 0; at < r->adn; at += k) { k = r->adn - at < step ? r->adn - at : step; if ((rc = cicaa_gcm_update_ad(&g, r->ad + at, k))) return rc; }
    for (at = 0; at < r->n; at += k) { k = r->n - at < step ? r->n - at : step; if ((rc = cicaa_gcm_update(&g, r->in + at, k, r->out + at, k, &o))) return rc; }
    rc = cicaa_gcm_finish(&g, 0, 0, &o, r->out + r->n, r->tagn);
    cicaa_gcm_free(&g);
    return rc;
}
int mbedtls_aes_self_test(int); int cicaaf_aes_self_test(int); int cicaaf_gcm_self_test(int);
int t_self(int which)
{
    return which == 0 ? mbedtls_aes_self_test(0) : which == 1 ? mbedtls_gcm_self_test(0) : which == 2 ? cicaaf_aes_self_test(0) : cicaaf_gcm_self_test(0);
}
void t_blocks(void) {}
/* tiny libc */
static unsigned char heap[131072] __attribute__((aligned(8))); static unsigned hp;
void *calloc(size_t a, size_t b) { void *p; a = (a * b + 7) & ~7; if (hp + a > sizeof heap) hp = 0; p = heap + hp; hp += a; return memset(p, 0, a); }
void free(void *p) { (void)p; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s;
    if (!(((unsigned)a | (unsigned)b) & 3)) while (n >= 4) { *(unsigned *)a = *(const unsigned *)b; a += 4; b += 4; n -= 4; }
    while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s;
    if (a <= b) while (n--) *a++ = *b++; else while (n--) a[n] = b[n]; return d; }
void *memset(void *d, int v, size_t n) { volatile unsigned char *a = d; while (n--) *a++ = v; return d; }
int memcmp(const void *x, const void *y, size_t n) { const unsigned char *a = x, *b = y; while (n--) { if (*a != *b) return *a - *b; ++a; ++b; } return 0; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { ++a; ++b; } return (unsigned char)*a - (unsigned char)*b; }
int printf(const char *f, ...) { return 0; }
int puts(const char *s) { return 0; }
int putchar(int c) { return c; }
int clock_gettime(int c, void *p) { return -1; }
long time(void *p) { return 0; }
