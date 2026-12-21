// Keep the BMW entry points in NOR. HDD may still be mounting at create.
#include "aap_app.h"
#include "aap_paths.h"
extern "C" void* dlopen(const char*, int);
extern "C" void* dlsym(void*, const char*);

static const AapHmi* api;
static bmw::PluginApp* started;
// Called only from the HMI thread. Keep the module mapped for native hooks.
static bool bind_runtime(bmw::PluginApp* app) {
    if (started) return started == app;
    if (!api) {
        static void* lib;
        if (!lib) lib = dlopen(AAP_DIR "/libaahmi.so", 2);
        if (!lib) return false;
        typedef const AapHmi* (*Entry)();
        Entry entry = (Entry)dlsym(lib, "aap_hmi_v1");
        if (!entry || !(api = entry())) return false;
    }
    started = app;
    api->start(app);
    return true;
}
template<unsigned Id> static bool action(void* obj, const bmw::Parcel& p) {
    return bind_runtime((bmw::PluginApp*)obj) && api->action(Id, obj, p);
}
template<unsigned Id> static void install(bmw::PluginApp* app) {
    Handler h = {app, &action<Id>};
    app->addHandler(Id, h);
}
static void* aap_create(bmw::IDispatcher& dispatcher, const char* name,
                        const bmw::Bundle& dependencies, const bmw::Bundle& parameters) {
    if (!name || !*name) return 0;
    bmw::PluginApp* app = new bmw::PluginApp(dispatcher, bmw::BasicString<char>(name), dependencies, parameters);
    if (!app) return 0;
    install<ACTION_CONNECT>(app);
    install<ACTION_DISCONNECT>(app);
    install<ACTION_AUDIO>(app);
    install<ACTION_LOGS>(app);
    install<ACTION_AUTO>(app);
    bind_runtime(app);
    return app;
}
static void aap_destroy(void* app) {
    if (!app) return;
    if (started == app) {
        if (!api->stop(app)) return;
        started = 0;
    }
    typedef void (*DeletingDestructor)(void*);
    DeletingDestructor* nativeVtable = *reinterpret_cast<DeletingDestructor**>(app);
    nativeVtable[1](app);   /* native deleting destructor: framework allocator + cleanup */
}

extern "C" {
struct CicPluginAppInfo {
    unsigned int opaque[3];
    void* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&);
    void (*destroy)(void*);
};
typedef char descriptor_must_be_20_bytes[sizeof(CicPluginAppInfo) == 20 ? 1 : -1];
CicPluginAppInfo pluginAppInfo = {{0, 0, 0}, &aap_create, &aap_destroy};
}
