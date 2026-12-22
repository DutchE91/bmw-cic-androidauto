"""Run the plugin routing policy against a simulated phone and monotonic clock."""
from pathlib import Path
import subprocess
import tempfile

plugin = (Path(__file__).resolve().parents[1] / "src/plugin/AAPlugin.cpp").read_text()
routes = plugin[plugin.index("#define SPEECH_CONN_MIC"):plugin.index("/* Voice/assistant connection")]
needs = plugin[plugin.index("static int speech_needs_tick()"):plugin.index("static void speech_voice_gate")]
target = plugin[plugin.index("#define SPEECH_PTT_MS"):plugin.index("/* aux_thread:")]
def build(second):
    return ("""
#include <cassert>
#include <cstring>
#define O_RDONLY 0
#define AAP_SECOND "second"
static const char *second = %s;
static int open(const char*, int) { return second ? 3 : -1; }
static int read(int, char *b, unsigned n) { unsigned l = strlen(second); if (l > n) l = n; memcpy(b, second, l); return (int)l; }
static int close(int) { return 0; }
static void alog_val(const char*, int) {}
static int in_flight;
static int speech_in_flight() { return in_flight; }
enum { SP_IDLE, SP_REQ, SP_ON, SP_REL };
#define SPEECH_TRIES 3
static struct { int st, conn, tries, want_conn; } g_sp;
static int g_dra_mode, want, g_live_disp = 1;
static unsigned long now;
static long mono_ms() { return now; }
static int phone() { return want; }
static int (*g_aa_speech_want)() = phone;
static int speech_scope() { return g_live_disp; }
""" + routes + target + needs + """
int main() {
    now = 100;
    assert(speech_target() == 0);
    g_ptt_at = now;
    assert(speech_target() == 0x2e);
    want = 2;
    assert(speech_target() == EXPECT_VOICE);
    g_dra_mode = 1;
    assert(speech_target() == EXPECT_VOICE);
    g_dra_mode = 0;
    want = 0;
    g_live_disp = 0;
    assert(speech_target() == 0);
    g_live_disp = 1;
    now += SPEECH_PTT_MS;
    assert(speech_target() == 0);
    want = 1;
    assert(speech_target() == 0x2e);
    want = 2;
    assert(speech_target() == EXPECT_VOICE);
    /* Asian CIC: discarded at once and nothing requested; others only after the refusals */
    assert(voice_unplayable(2) == !EXPECT_VOICE && !voice_unplayable(1) && !voice_unplayable(0));
    assert(speech_needs_tick() == !!EXPECT_VOICE);
    if (EXPECT_VOICE) {
        g_sp.want_conn = EXPECT_VOICE; g_sp.tries = 3;
        assert(voice_unplayable(2) && !speech_needs_tick());
        want = 0;                                      /* prompt over: one tick clears the refusals */
        assert(speech_needs_tick());
        g_sp.want_conn = g_sp.tries = 0;
        assert(!speech_needs_tick());
        want = 2;                                      /* the next prompt asks again */
        assert(speech_needs_tick() && !voice_unplayable(2));
    }
}
""").replace("%s", second).replace("EXPECT_VOICE", "0" if "Asn" in second else "0x58")
for second in ('0', '"usr/HBproject/CicHighEceUsaSecond"', '"usr/HBproject/CicHighAsnSecond"'):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "speech.exe"
        subprocess.run(["g++", "-x", "c++", "-", "-o", str(exe)], input=build(second), text=True, check=True)
        subprocess.run([str(exe)], check=True)
print("PASS ECE/unknown 0x58, Asn none, refusals per prompt, idle, early mic, prompt priority, hidden, timeout, listening and reply")
