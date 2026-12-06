/* sampler: tiny PC-sampling profiler for aavc_host on Windows (gprof gets no samples there).
 * A thread suspends the main thread every ~1 ms and records RIP; at exit the samples go to
 * samples.txt (one hex address per line). tools/aavc_host/profile.py maps them to symbols.
 * Build: python tools/aavc_host/build_host.py --cflags "tools/aavc_host/sampler.c" */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define MAXS 2000000
static DWORD64 *g_s;
static volatile LONG g_n, g_stop;
static HANDLE g_main;

static DWORD WINAPI sampler(LPVOID u)
{
    CONTEXT c;
    (void)u;
    timeBeginPeriod(1);
    while (!g_stop) {
        Sleep(1);
        if (SuspendThread(g_main) == (DWORD)-1) break;
        c.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(g_main, &c) && g_n < MAXS) g_s[g_n++] = c.Rip;
        ResumeThread(g_main);
    }
    return 0;
}

static void dump(void)
{
    FILE *f = fopen("samples.txt", "w");
    LONG i;
    g_stop = 1;
    Sleep(5);
    if (!f) return;
    fprintf(f, "base %llx\n", (unsigned long long)(DWORD64)GetModuleHandle(NULL));
    for (i = 0; i < g_n; i++) fprintf(f, "%llx\n", (unsigned long long)g_s[i]);
    fclose(f);
}

__attribute__((constructor)) static void start(void)
{
    g_s = malloc(sizeof *g_s * MAXS);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main,
                    0, FALSE, DUPLICATE_SAME_ACCESS);
    atexit(dump);
    CreateThread(NULL, 0, sampler, NULL, 0, NULL);
}
