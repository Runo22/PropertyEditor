// Checks what the build made of the project; see ../project_test.cmake.
#include "Store.h"
#include "ViewerSettings.h"
#include "__/shared/ViewerSettings.names.h" // rule "names"

#include <cstdio>
#include <string>
#ifdef _WIN32
#include <windows.h>
static void* sym(const char* lib, const char* name)
{
    HMODULE m = LoadLibraryA(lib);
    return m ? reinterpret_cast<void*>(GetProcAddress(m, name)) : nullptr;
}
#else
#include <dlfcn.h>
static void* sym(const char* lib, const char* name)
{
    void* m = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    return m ? dlsym(m, name) : nullptr;
}
#endif

// written by the rule "settings"
void load(app::ViewerSettings&, const Store&);
void save(const app::ViewerSettings&, Store&);

static int failures = 0;
static void check(const char* what, bool ok, const std::string& got = {})
{
    std::printf("[%s] %s%s%s\n", ok ? "ok" : "FAIL", what, ok || got.empty() ? "" : ": ", ok ? "" : got.c_str());
    failures += !ok;
}
static std::string call(const char* lib, const char* fn)
{
    auto f = reinterpret_cast<const char* (*)()>(sym(lib, fn));
    return f ? f() : "(not found)";
}

int main(int argc, char** argv)
{
    // project_test.cmake changes alpha's headers and passes what must come out of it.
    const std::string expected = argc > 1 ? argv[1] : "alpha::Belt,alpha::Motor,alpha::Gear";
    const std::string alpha = call(ALPHA, "plugin_types");
    check("alpha: its folder, deep and extra; not nested, unused or excluded", alpha == expected, alpha);
    const std::string nested = call(NESTED, "plugin_types");
    check("nested: a target inside another's folder has its own types", nested == "nested::Part", nested);
    const std::string beta = call(BETA, "plugin_types");
    check("beta", beta == "beta::Pipe,beta::Valve", beta);
    const std::string inv = call(BETA, "plugin_inventory");
#ifdef _DEBUG
    const std::string pipe = "Pipe(length,leaks) ";
#else
    const std::string pipe = "Pipe(length) ";
#endif
    check("rule per target sees every header", inv == pipe + "Valve(opening,label)* ", inv);

    const std::string fields = call(RECORDER, "plugin_fields");
    check("headers by a pattern, from a folder of everybody's", fields == "recorder_settings.hpp: Address(ip) Rate ", fields);

    app::ViewerSettings a;
    a.quality = 42;
    a.scale = 2.25;
    a.lastFile = "x.txt";
    a.frame = 7;
    a.setVolume(9);
    Store s;
    save(a, s);
    check("settings: key, group and accessor saved", s.values["Viewer/render/quality"] == "42" && s.values["Viewer/volume"] == "9");
    check("settings: nosave left out", s.values.size() == 4);
    app::ViewerSettings b;
    load(b, s);
    check("settings: loaded back", b.quality == 42 && b.scale == 2.25 && b.lastFile == "x.txt" && b.getVolume() == 9 && b.frame == 0);
    check("names: a generated header, enumerator labels",
          std::string(toText(app::Theme::Light)) == "Light" && std::string(toText(app::Theme::Dark)) == "Dark (default)");
    return failures ? 1 : 0;
}
