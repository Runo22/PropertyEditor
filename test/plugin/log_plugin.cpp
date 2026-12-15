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
