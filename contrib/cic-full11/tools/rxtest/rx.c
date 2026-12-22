/* PC test only, never on the stick: the real aa_core.c (receive path, on_video) and aa_video.c with mbed TLS, on made-up TLS 1.2
 * AES-128-GCM keys, run by rxemu.cs. The sender is mbed TLS as well (its AES-GCM was compared with Windows). */
#include "aa_core.c"
#include "ssl_misc.h"

typedef struct { unsigned char *p; unsigned n; int ch; } want_t;
#define NMSG 400
#define WIRE 0x500000
static want_t want[NMSG]; static unsigned nwant;
static unsigned char wire[WIRE]; static unsigned wn, wr, capmin;
static unsigned seed; static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }
static unsigned char sendbuf[70000]; static unsigned sendn; static int nlog;
static int in_frames, errors, first_err; static unsigned long long ticks;
static void err(int e) { if (!errors++) first_err = e; }
static void lgr(const char *f, ...) { (void)f; ++nlog; }
static int t_send(void *c, const void *b, int n) { (void)c; (void)b; return n; }
static int t_recv(void *c, void *b, int n, int ms)
{
    unsigned k = 1 + rnd(rnd(3) ? 16384 : 200); (void)c; (void)ms;
    if ((unsigned)n < capmin) capmin = n;
    if (k > (unsigned)n) k = n;
    if (k > wn - wr) k = wn - wr;
    memcpy(b, wire + wr, k); wr += k; return (int)k;
}
static int cap_send(void *c, const unsigned char *b, size_t n) { (void)c; memcpy(sendbuf + sendn, b, n); sendn += n; return (int)n; }
static int no_recv(void *c, unsigned char *b, size_t n) { (void)c; (void)b; (void)n; return MBEDTLS_ERR_SSL_WANT_READ; }

static int t_rng(void *c, unsigned char *b, size_t n) { (void)c; while (n--) *b++ = rnd(256); return 0; }
static void mk(mbedtls_ssl_context *s, mbedtls_ssl_config *cf, int end)
{
    static const unsigned char key[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,99};
    const mbedtls_cipher_info_t *ci = mbedtls_cipher_info_from_values(MBEDTLS_CIPHER_ID_AES, 128, MBEDTLS_MODE_GCM);
    mbedtls_ssl_transform *t = calloc(1, sizeof *t);
    mbedtls_ssl_config_init(cf); mbedtls_ssl_init(s);
    if (mbedtls_ssl_config_defaults(cf, end, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) err(1);
    mbedtls_ssl_conf_rng(cf, t_rng, 0);
    if (mbedtls_ssl_setup(s, cf)) err(2);
    t->ivlen = 12; t->fixed_ivlen = 4; t->taglen = 16; t->minlen = 24; t->tls_version = MBEDTLS_SSL_VERSION_TLS1_2;
    memcpy(t->iv_enc, "abcd", 4); memcpy(t->iv_dec, "abcd", 4);
    if (mbedtls_cipher_setup(&t->cipher_ctx_enc, ci) || mbedtls_cipher_setup(&t->cipher_ctx_dec, ci)
        || mbedtls_cipher_setkey(&t->cipher_ctx_enc, key, 128, MBEDTLS_ENCRYPT) || mbedtls_cipher_setkey(&t->cipher_ctx_dec, key, 128, MBEDTLS_DECRYPT)) err(3);
    s->tls_version = MBEDTLS_SSL_VERSION_TLS1_2; s->transform_in = s->transform_out = t; s->handshake = 0; s->state = MBEDTLS_SSL_HANDSHAKE_OVER;
    mbedtls_ssl_update_out_pointers(s, t);
}
static void frame(int ch, int fl, unsigned total, const unsigned char *p, unsigned n)
{
    wire[wn] = ch; wire[wn + 1] = fl | F_ENC; wire[wn + 2] = n >> 8; wire[wn + 3] = n; wn += 4;
    if ((fl & 3) == F_FIRST) { wire[wn] = total >> 24; wire[wn+1] = total >> 16; wire[wn+2] = total >> 8; wire[wn+3] = total; wn += 4; }
    memcpy(wire + wn, p, n); wn += n; ++in_frames;
}
static mbedtls_ssl_context tx, rxs; static mbedtls_ssl_config ctx_, crx_;
static void seal(const unsigned char *p, unsigned n)      /* 1..3 records into sendbuf */
{
    unsigned k = rnd(4) ? 1 : 1 + rnd(3), i;
    for (i = 0; i < k && n; ++i) {
        unsigned m = i + 1 == k ? n : 1 + rnd(n);
        if (mbedtls_ssl_write(&tx, p, m) != (int)m) err(4);
        p += m; n -= m;
    }
}
/* a video message: id, time, NALs with 3- or 4-byte start codes, now and then parameter sets, SEI, zeros at the end */
static unsigned video(unsigned char *o, unsigned big, int first)
{
    unsigned n = 0, k, i, j, m; static const unsigned char sps[] = {0x67,0x42,0,0x1f,0xe9,0x01}, pps[] = {0x68,0xce,0x3c,0x80};
    int plain = rnd(3) != 0; o[n++] = 0; o[n++] = 0; for (i = 0; i < 8; ++i) o[n++] = rnd(256);
#define SC() do { if (plain || rnd(2)) o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 1; } while (0)
    if (first || rnd(12) == 0) { SC(); memcpy(o + n, sps, 6); n += 6; if (rnd(4) == 0) o[n++] = 0; SC(); memcpy(o + n, pps, 4); n += 4; first = 1; }
    if (rnd(6) == 0) { SC(); o[n++] = 6; for (i = 0; i < 9; ++i) o[n++] = 1 + rnd(255); }
    k = 1 + rnd(3);
    for (j = 0; j < k; ++j) {
        SC(); o[n++] = first ? 0x65 : 0x41; m = big / k + rnd(40);
        for (i = 0; i < m; ++i) {
            unsigned c = rnd(9) ? rnd(256) : 0;
            if (c < 4 && !o[n-1] && !o[n-2]) c = 7;
            o[n++] = c;
        }
        o[n++] = 0x80; if (!plain && rnd(3) == 0) { o[n++] = 0; if (rnd(2)) o[n++] = 0; }
    }
    if (rnd(5) == 0) o[n++] = 0;
    return n;
}
static void remember(int ch, const unsigned char *p, unsigned n)
{
    want_t *w = &want[nwant++]; w->p = malloc(n); memcpy(w->p, p, n); w->n = n; w->ch = ch;
}
static void build(int msgs, int maxlen)
{
    static unsigned char pl[RXCAP + 100], q[600]; int v1 = 1, g, j; static const int other[] = {0, 1, 2, 4, 5, 6, 7, 8, 200};
    for (g = 0; g < msgs && nwant < NMSG - 40 && wn < WIRE - 400000; ++g) {
        int ch = v1 || rnd(10) < 6 ? CH_VIDEO : other[rnd(9)]; unsigned n, at = 0, i;
        n = rnd(3) ? 1 + rnd(1500) : 1 + rnd(ch == CH_VIDEO ? maxlen : maxlen / 3);
        if (ch == CH_VIDEO) { n = video(pl, n, v1); v1 = 0; } else { n += 2; for (i = 0; i < n; ++i) pl[i] = rnd(256); }
        if (n <= 16000) { sendn = 0; seal(pl, n); frame(ch, F_COMPLETE, 0, sendbuf, sendn); }
        else {
            unsigned part = 4000 + rnd(12385);
            for (j = 0; at < n; ++j) {
                unsigned m = n - at < part ? n - at : part; int fl = (j ? 0 : F_FIRST) | (at + m == n ? F_LAST : 0);
                sendn = 0; seal(pl + at, m); at += m;
                if (j && rnd(8) == 0) {                   /* a record cut over two frames */
                    unsigned c = 1 + rnd(sendn - 1); frame(ch, 0, 0, sendbuf, c); frame(ch, fl, n, sendbuf + c, sendn - c);
                } else frame(ch, fl, n, sendbuf, sendn);
                if (at < n && rnd(4) == 0 && nwant < NMSG - 4) {      /* another channel in between */
                    unsigned qn = 2 + rnd(598); int c2 = 4 + rnd(3); if (c2 == ch) c2 = 9;
                    for (i = 0; i < qn; ++i) q[i] = rnd(256);
                    sendn = 0; seal(q, qn); frame(c2, F_COMPLETE, 0, sendbuf, sendn);
                    remember(c2, q, qn);
                }
            }
        }
        remember(ch, pl, n);
    }
}
/* what the video queue must hold for this message (written apart from aa_video.c) */
static unsigned conv(const unsigned char *p, unsigned n, unsigned char *o)
{
    unsigned i = 10, u = 0;
    while (i + 2 < n && !(p[i] == 0 && p[i+1] == 0 && p[i+2] == 1)) ++i;
    while (i + 2 < n) {
        unsigned b = i + 3, e = b;
        while (e + 2 < n && !(p[e] == 0 && p[e+1] == 0 && p[e+2] == 1)) ++e;
        i = e; if (e + 2 >= n) i = e = n;
        while (e > b && !p[e-1]) --e;
        if ((p[b] & 31) != 7 && (p[b] & 31) != 8) {
            unsigned l = e - b; o[u] = l >> 24; o[u+1] = l >> 16; o[u+2] = l >> 8; o[u+3] = l; memcpy(o + u + 4, p + b, l); u += 4 + l;
        }
    }
    return u;
}
static av_packet held[3]; static unsigned char *hcopy[3]; static unsigned nheld;
static void drop_held(unsigned k)
{
    if (!held[k].data) return;
    if (memcmp(held[k].data, hcopy[k], held[k].size)) err(20);      /* somebody wrote in a buffer that was handed over */
    av_ack_done(held[k].ack, 0, 0); av_packet_free(&held[k]); free(hcopy[k]);
}
static int frames_seen; static unsigned res[16];
unsigned *t_main(unsigned sd, int fast, int zc, int kernel, int msgs, int maxlen, int corrupt)
{
    aa_t *a = &g_aa; static aa_transport_t tr; unsigned i; int rc = 1; static unsigned char o[RXCAP + 100];
    seed = sd; cicaa_gcm_select(0); mk(&tx, &ctx_, MBEDTLS_SSL_IS_SERVER); mbedtls_ssl_set_bio(&tx, 0, cap_send, no_recv, 0);
    if (cicaa_gcm_select(fast) != fast) err(5);
    { const char *k = cicaa_gcm_kernel(kernel); if (kernel && fast && k[0] != 's') err(6); }
    mk(&rxs, &crx_, MBEDTLS_SSL_IS_CLIENT); capmin = ~0u;
    build(msgs, maxlen);
    if (corrupt) wire[wn / 2 + rnd(wn / 3)] ^= 1 << rnd(8);
    memset(a, 0, sizeof *a); a->t = &tr; tr.send = (void *)t_send; tr.recv = (void *)t_recv;
    a->lg = lgr; a->vfd = a->cfd = -1; a->zc = zc; a->ssl = &rxs; a->enc = 1;
    mbedtls_ssl_set_bio(&rxs, a, bio_send, bio_recv, 0); av_ack_reset();
    if (av_open(lgr, 800, 480)) err(7);
    for (i = 0; i < nwant; ++i) {
        want_t *w = &want[i];
        rc = read_msg(a, 1000);
        if (rc != 1) break;
        if (a->msg_ch != w->ch || a->msgn != w->n || memcmp(a->msg, w->p, w->n)) { err(100 + i); break; }
        if (w->ch == CH_VIDEO) {
            av_packet p; unsigned u = conv(w->p, w->n, o), k; int got = 0;
            if (on_video(a, 0, a->msg + 2, a->msgn - 2)) { err(10); break; }
            while (av_take(&p, 0)) {
                if (p.kind == AV_CONFIG) { av_packet_free(&p); continue; }
                ++got; if (p.size != u || memcmp(p.data, o, u)) err(11);
                if ((unsigned)p.data & 7) err(12);
                k = nheld++ % 3; drop_held(k); held[k] = p; hcopy[k] = malloc(p.size); memcpy(hcopy[k], p.data, p.size);
            }
            if (got != 1) err(13);
            ++frames_seen;
        }
        free(w->p); w->p = 0;
    }
    res[8] = i;
    for (i = 0; i < 3; ++i) drop_held(i);
    if (a->vb) { av_buf_put(a->vb); a->vb = 0; }
    av_buf_trim();
    res[0] = errors; res[1] = first_err; res[2] = rc; res[3] = nwant; res[4] = frames_seen; res[5] = a->rs.given; res[6] = a->rs.direct;
    res[7] = wn; res[9] = a->rs.moved; res[10] = capmin; res[11] = in_frames; res[12] = wr;
    return res;
}
#undef putchar
#undef strcmp
#undef strlen
#undef memcmp
#undef memcpy
#undef memset
#undef memmove
/* stubs */
int av_native_start(aa_log_fn l, unsigned w, unsigned h) { (void)l; (void)w; (void)h; return 0; }
int av_native_stop(void) { return 0; }
void av_native_release(void) {}
int av_native_want_idr(void) { return 0; }
int av_ring_consumed(uint32_t e) { (void)e; return 1; }
int av_ring_unread(unsigned long *b) { (void)b; return 0; }
int pthread_mutex_lock(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_mutex_unlock(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_cond_broadcast(pthread_cond_t *c) { (void)c; return 0; }
int clock_gettime(clockid_t c, struct timespec *t) { (void)c; ticks += 7; t->tv_sec = (unsigned)ticks / 1000000; t->tv_nsec = ((unsigned)ticks % 1000000) * 1000; return 0; }
typedef struct blk { unsigned n; struct blk *next; } blk;
static unsigned char heap[0xa00000] __attribute__((aligned(8))); static unsigned hp; static blk *fr;
void *malloc(size_t n)
{
    blk **p, *b; n = (n + 7) & ~7;
    for (p = &fr; (b = *p); p = &b->next) if (b->n >= n && b->n <= n + n / 4 + 64) { *p = b->next; return b + 1; }
    if (hp + n + 8 > sizeof heap) { err(99); return 0; }
    b = (blk *)(heap + hp); hp += n + 8; b->n = n; return b + 1;
}
void free(void *p) { blk *b = p; if (!p) return; --b; memset(p, 0xDD, b->n < 64 ? b->n : 64); b->next = fr; fr = b; }
void *calloc(size_t a, size_t b) { void *p = malloc(a * b); if (p) memset(p, 0, a * b); return p; }
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d; const unsigned char *b = s;
    if (!(((unsigned)a | (unsigned)b) & 3)) while (n >= 4) { *(unsigned *)a = *(const unsigned *)b; a += 4; b += 4; n -= 4; }
    while (n--) *a++ = *b++;
    return d;
}
void *memmove(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s; if (a <= b) return memcpy(d, s, n); while (n--) a[n] = b[n]; return d; }
void *memset(void *d, int v, size_t n) { volatile unsigned char *a = d; while (n--) *a++ = v; return d; }
int memcmp(const void *x, const void *y, size_t n) { const unsigned char *a = x, *b = y; while (n--) { if (*a != *b) return *a - *b; ++a; ++b; } return 0; }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) ++n; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { ++a; ++b; } return (unsigned char)*a - (unsigned char)*b; }
int snprintf(char *b, size_t n, const char *f, ...) { (void)f; if (n) *b = 0; return 0; }
int printf(const char *f, ...) { (void)f; return 0; }
int puts(const char *s) { (void)s; return 0; }
int putchar(int c) { return c; }
time_t time(time_t *t) { (void)t; return 0; }
