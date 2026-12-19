"""USB watch/worker handoff and disconnect during AOA, without QNX hardware."""
from pathlib import Path
import tempfile
import subprocess

root = Path(__file__).resolve().parents[1]/"src/libcicaa"
usb = (root/"aa_usb_qnx.c").read_text()
watch = (root/"aa_watch.inc").read_text()
core = (root/"aa_core.c").read_text()
code = r"""
#include <assert.h>
#include <pthread.h>
#include <string.h>
#define MAXDEV 32
#define APPLE_VID 0x05ac
#define CICAA_HOST_TEST
#define CICAA_IN_BYEBYE 1
#define mono_us() 0
static int g_aa_lost;
""" + core[core.index("static pthread_mutex_t g_inmu"):core.index("int cicaa_projection(")] + r"""
static int ticks;
static void usleep(int us){assert(us==100000);if(++ticks==3)cicaa_input(1,0,0);}
""" + usb[usb.index("static int settle_phone"):usb.index("int aa_usb_open(")] + r"""
typedef struct {int iface;struct {unsigned vendor,dclass;} ident;} usbd_device_instance_t;
static usbd_device_instance_t g_inst[MAXDEV];
static int g_ninst,g_dead,g_gen,LG,opens,closes;
static unsigned time_ms;
static unsigned mono_ms(void){return time_ms;}
static pthread_mutex_t g_mx=PTHREAD_MUTEX_INITIALIZER;
static void *g_conn;
static int connect_bus(int wait){assert(wait==5 && !g_conn);++opens;g_conn=&opens;return 0;}
static void usbd_disconnect(void *h){assert(h==&opens);++closes;}
""" + usb[usb.index("static int phone_candidate"):usb.index('#include "aa_watch.inc"')] + watch[
    watch.index("static pthread_mutex_t owner_lock"):watch.index("static int connect_bus(")
] + watch[watch.index("static void forget_devices"):] + r"""
int main(void){
    assert(cicaa_watch(1)==-2 && opens==1);
    time_ms=2100;assert(!cicaa_watch(1));
    g_ninst=1;g_inst[0].ident.dclass=8;
    assert(!cicaa_watch(1)); /* USB stick */
    g_inst[0].ident.dclass=6;g_inst[0].ident.vendor=APPLE_VID;
    assert(!cicaa_watch(1));
    g_inst[0].ident.vendor=0x04e8;
    int first=cicaa_watch(1);assert(first>0 && cicaa_watch(2)==first);
    ++g_gen;assert(cicaa_watch(2)!=first);
    assert(take_bus());cicaa_watch(0);assert(closes==0 && opens==1);
    assert(!cicaa_watch(1) && opens==1);
    usbd_disconnect(g_conn);g_conn=0;forget_devices();release_bus();
    assert(cicaa_watch(1)==-2 && opens==2);
    cicaa_watch(0);assert(closes==2 && !g_conn && !take_bus());
    release_bus();
    aa_inputs_begin();
    for(int i=0;i<32;i++)assert(!cicaa_input(2,1,1));
    assert(settle_phone(8)==-1 && ticks==3 && aa_disconnect_pending());
    assert(g_inw-g_inr==1 && g_inq[g_inr%32].kind==1);
    g_aa_lost=1;aa_inputs_begin();
    assert(!aa_disconnect_pending() && g_inr==g_inw && !g_aa_lost);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/"watch.exe"
    subprocess.run(["gcc","-std=gnu99","-pthread","-x","c","-","-o",str(exe)],
                   input=code.encode(),check=True)
    subprocess.run([exe],check=True)
print("PASS USB device filtering, bus handoff, re-enumeration, cancellation and fresh input queue")
