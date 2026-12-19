/* Low priority boot sampling and passive USB discovery for AA. */
#include <fcntl.h>
#include <devctl.h>
#include <sys/procfs.h>

int cicaa_idle_ms(void)
{
    procfs_status s;
    int fd = open("/proc/1/as", O_RDONLY), rc;
    if (fd < 0) return -1;
    memset(&s, 0, sizeof s);
    s.tid = 1;   /* procnto idle thread on this single-core CIC */
    rc = devctl(fd, DCMD_PROC_TIDSTATUS, &s, sizeof s, 0);
    close(fd);
    if (rc || s.tid != 1 || s.priority != 0 || !s.sutime) return -1;
    return (int)((s.sutime / 1000000ULL) & 0x7fffffffu);
}

/* A single io-usb connection, handed from the passive watcher to the
 * transport. Only the worker may touch it while transport_owned is set.
 * Callbacks take g_mx, never owner_lock. No USB I/O on the HMI thread. */
static pthread_mutex_t owner_lock = PTHREAD_MUTEX_INITIALIZER;
static int transport_owned, watching;
static unsigned watch_start;

static int connect_bus(int wait)
{
    static usbd_funcs_t funcs = {_USBDI_NFUNCS, ins, rem, 0};
    static usbd_device_ident_t any = {USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD,
        USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD};
    usbd_connect_parm_t cp;
    int rc;
    memset(&cp, 0, sizeof cp);
    cp.vusb = USB_VERSION; cp.vusbd = USBD_VERSION;
    cp.ident = &any; cp.funcs = &funcs; cp.connect_wait = wait;
    rc = usbd_connect(&cp, &g_conn);
    if (rc) g_conn = 0;
    return rc;
}
static void forget_devices(void)
{
    pthread_mutex_lock(&g_mx);
    g_ninst = 0;
    pthread_mutex_unlock(&g_mx);
}
static int take_bus(void)
{
    int reuse;
    pthread_mutex_lock(&owner_lock);
    transport_owned = 1;
    reuse = watching;
    watching = 0;
    pthread_mutex_unlock(&owner_lock);
    return reuse;
}
static void release_bus(void)
{
    pthread_mutex_lock(&owner_lock);
    transport_owned = 0;
    pthread_mutex_unlock(&owner_lock);
}
static int candidate_epoch(void)
{
    int i, result = 0;
    pthread_mutex_lock(&g_mx);
    if (g_dead) result = 0x7fffffff; /* existing dead_restart path, worker only */
    else for (i = 0; i < g_ninst; ++i)
        if (phone_candidate(&g_inst[i])) { result = (g_gen & 0x3fffffff) + 1; break; }
    pthread_mutex_unlock(&g_mx);
    return result;
}
/* arm 0 = disarm, 1 = poll, 2 = HMI snapshot. -2 = collecting initial
 * reports, -1 = unavailable, 0 = absent, positive = candidate generation. */
int cicaa_watch(int arm)
{
    int result = 0;
    if (arm == 2) return candidate_epoch();
    pthread_mutex_lock(&owner_lock);
    if (!transport_owned) {
        if (!arm) {
            if (watching && g_conn) {
                usbd_disconnect(g_conn); g_conn = 0;
                forget_devices();
            }
            watching = 0;
        } else {
            if (!g_conn) {
                LG = 0;
                if (connect_bus(5)) result = -1;
                else { watching = 1; watch_start = mono_ms(); }
            }
            if (!result) {
                result = candidate_epoch();
                if (!result && watching && mono_ms() - watch_start < 2000u) result = -2;
            }
        }
    }
    pthread_mutex_unlock(&owner_lock);
    return result;
}
