"""Run the plugin routing policy against a simulated phone and monotonic clock."""
from pathlib import Path
import subprocess
import tempfile

plugin = (Path(__file__).resolve().parents[1] / "src/plugin/AAPlugin.cpp").read_text()
routes = plugin[plugin.index("#define SPEECH_CONN_MIC"):plugin.index("/* Voice/assistant connection")]
target = plugin[plugin.index("#define SPEECH_PTT_MS"):plugin.index("/* aux_thread:")]
code = """
#include <cassert>
static int want, g_live_disp = 1;
static unsigned long now;
static long mono_ms() { return now; }
static int phone() { return want; }
static int (*g_aa_speech_want)() = phone;
static int speech_scope() { return g_live_disp; }
""" + routes + target + """
int main() {
    now = 100;
    assert(speech_target() == 0);
    g_ptt_at = now;
    assert(speech_target() == 0x2e);
    want = 2;
    assert(speech_target() == 0x58);
    want = 0;
    g_live_disp = 0;
    assert(speech_target() == 0);
    g_live_disp = 1;
    now += SPEECH_PTT_MS;
    assert(speech_target() == 0);
    want = 1;
    assert(speech_target() == 0x2e);
    want = 2;
    assert(speech_target() == 0x58);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "speech.exe"
    subprocess.run(["g++", "-x", "c++", "-", "-o", str(exe)], input=code, text=True, check=True)
    subprocess.run([str(exe)], check=True)
print("PASS idle, early mic, prompt priority, hidden, timeout, listening and reply")
