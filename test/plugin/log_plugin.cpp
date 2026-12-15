// A stand-in plugin (loaded at run time, hidden visibility like a Windows DLL)
// that logs through rpe::log: its messages must reach the handler the host set,
// since the handler lives in rpe_core, which the host and the plugin share.
#include <rpe/core/Log.h>

#if defined(_WIN32)
#define RPE_TEST_EXPORT extern "C" __declspec(dllexport)
#else
#define RPE_TEST_EXPORT extern "C" __attribute__((visibility("default")))
#endif

RPE_TEST_EXPORT void rpe_test_plugin_log(const char* text)
{
    rpe::log(rpe::LogLevel::Warning, "plugin.test", QString::fromUtf8(text));
}

RPE_TEST_EXPORT bool rpe_test_plugin_has_handler()
{
    return rpe::hasLogHandler();
}

// The plugin sets the handler itself (as a host's plugin does): the lambda's
// code lives in this module.
RPE_TEST_EXPORT void rpe_test_plugin_set_handler()
{
    rpe::setLogHandler([](rpe::LogLevel, const char*, const QString&) {});
}

// A plugin keeping its handler in an object, the recommended way. Started and
// stopped explicitly…
static rpe::ScopedLogHandler* g_scope = nullptr;
static int g_scopeCalls = 0;
RPE_TEST_EXPORT void rpe_test_plugin_scope_begin()
{
    g_scope = new rpe::ScopedLogHandler([](rpe::LogLevel, const char*, const QString&) { ++g_scopeCalls; });
}
RPE_TEST_EXPORT int rpe_test_plugin_scope_end()
{
    delete g_scope;
    g_scope = nullptr;
    return g_scopeCalls;
}

// …or a static object of the plugin, destroyed when the plugin is unloaded.
struct PluginMain
{
    rpe::ScopedLogHandler log{ [](rpe::LogLevel, const char*, const QString&) {} };
};
RPE_TEST_EXPORT void rpe_test_plugin_static_main()
{
    static PluginMain main;
    (void)main;
}
