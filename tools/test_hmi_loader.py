"""Exercise the flash loader with a late HDD and a simulated HMI event."""
import subprocess
import tempfile
from pathlib import Path

src = Path(__file__).resolve().parents[1] / "src"
loader = (src / "plugin/loader.cpp").read_text()
# Host pointers are wider. The target build enforces the real descriptor sizes.
header = (src / "plugin/aap_app.h").read_text()
header = "\n".join(line for line in header.splitlines() if not line.startswith("typedef char delegate_"))
code = loader[:loader.index("template<unsigned Id> static void install")].replace('#include "aap_app.h"', header)
code += """
#include <cassert>
#include <cstring>
static int mounted, starts, calls;
static void start(bmw::PluginApp*) { ++starts; }
static bool dispatch(unsigned id, void*, const bmw::Parcel&) {
    ++calls;
    return id == ACTION_CONNECT;
}
static const AapHmi* entry() {
    static const AapHmi hmi = {start, 0, dispatch};
    return &hmi;
}
extern "C" void* dlopen(const char* path, int) {
    assert(!strcmp(path, "/mnt/hbdebug/aap/libaahmi.so"));
    return mounted ? &mounted : 0;
}
extern "C" void* dlsym(void*, const char* name) {
    assert(!strcmp(name, "aap_hmi_v1"));
    return (void*)entry;
}
bmw::Parcel::Parcel(bool) {}
bmw::Parcel::~Parcel() {}
int main() {
    bmw::Parcel p(false);
    int app;
    assert(!action<ACTION_CONNECT>(&app, p));
    assert(!calls && !starts);
    mounted = 1;
    assert(action<ACTION_CONNECT>(&app, p));
    assert(!action<ACTION_LOGS>(&app, p));
    assert(starts == 1 && calls == 2);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "loader.exe"
    subprocess.run(["g++", "-I", src / "common", "-x", "c++", "-", "-o", exe], input=code.encode(), check=True)
    subprocess.run([exe], check=True)
print("PASS loader delayed HDD, single initialization and action dispatch")
