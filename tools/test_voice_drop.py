"""Unplayable AA voice (no connection / no device) must not keep the voice wanted after the prompt."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "src/libcicaa"
mic = (root / "aa_mic.h").read_text()
tick = mic[mic.index("static unsigned g_last_w1, g_last_voice_ms;"):mic.index("/* Automatic voice detection")]
wait = mic[mic.index("    while (g_play_run && !voice_may_write()) {"):mic.index("    rpos = g_play_rpos;\n    if (!g_play_run)")]
code = r"""
#include <assert.h>
#include <stdio.h>
#include "aa_aring.h"
typedef void (*aa_log_fn)(const char *, ...);
static aa_log_fn g_mic_lg;
static aring_hdr ring, *g_aring = &ring;
static unsigned now_ms_, g_voice_route_ms, g_mic_hold_until, g_play_rpos, g_last_play_ms;
static int g_speech_want, g_play_run, g_play_alive, g_mic_on, g_mic_cap_run, g_voice_drop, device_ok;
static unsigned long g_mic_sent, g_mic_acks;
static unsigned mic_ms(void) { return now_ms_; }
static void voice_start(void) { if (!g_play_run) { g_play_run = 1; g_play_alive = device_ok; } }
static int passes;
static int voice_may_write(void) { return passes-- <= 0; }
static void usleep_(int us) { (void)us; }
#define usleep usleep_
""" + tick + r"""
static void thread_pass(void) {      /* one pass of the real wait-for-connection loop */
    if (!g_play_alive) return;
    passes = 1;
""" + wait + r"""
}
static int prompt(int drop, int alive) {      /* 1 s prompt, then 5 s of silence: still wanted? */
    int i;
    device_ok = alive; g_voice_drop = drop; ring.active[1] = 1;
    for (i = 0; i < 300; i++) {
        now_ms_ += 20;
        if (i < 50) ring.wpos[1] += 640; else ring.active[1] = 0;
        speech_tick(); thread_pass();
        if (i == 25) assert(g_speech_want == 2);
    }
    return g_speech_want;
}
int main(void) {
    now_ms_ = 100000;
    assert(prompt(0, 1) == 2);       /* connection may still come: the PCM is kept */
    assert(prompt(1, 1) == 0 && !g_play_run);
    assert(prompt(1, 1) == 0);       /* the next prompt starts and ends by itself */
    assert(prompt(0, 0) == 0);       /* playback device did not open */
    puts("PASS voice kept while pending, discarded when unplayable, device failure, next prompt");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "drop.exe"
    subprocess.run(["gcc", "-std=gnu99", "-I", root, "-x", "c", "-", "-o", exe], input=code.encode(), check=True)
    subprocess.run([exe], check=True)
