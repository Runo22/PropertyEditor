// A handler set by a plugin, and the plugin unloaded (FreeLibrary / dlclose):
//   - ScopedLogHandler gives the previous handler back when the plugin stops it
//     or when the plugin's static object is destroyed at unload;
//   - a handler left set by an unloaded plugin doesn't crash the process when
//     it exits (rpe never destroys it). This test fails by crashing at exit.
#include <rpe/core/Log.h>

#include <QCoreApplication>
#include <QLibrary>

#include <cstdio>
#include <string>

static int g_fails = 0;
static void check(const std::string& n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n.c_str());
    fflush(stdout);
    if (!ok)
        ++g_fails;
}

static int g_host = 0;

template <typename F>
static F fn(QLibrary& lib, const char* name)
{
    return reinterpret_cast<F>(lib.resolve(name));
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QString path = QStringLiteral(RPE_LOG_PLUGIN_PATH);
    rpe::setLogHandler([](rpe::LogLevel, const char*, const QString&) { ++g_host; });

    // 1. Started and stopped by the plugin: the host's handler comes back.
    {
        QLibrary lib(path);
        check("the plugin loads", lib.load());
        auto begin = fn<void (*)()>(lib, "rpe_test_plugin_scope_begin");
        auto end = fn<int (*)()>(lib, "rpe_test_plugin_scope_end");
        if (!begin || !end)
        {
            check("its functions", false);
            return 1;
        }
        begin();
        g_host = 0;
        rpe::log(rpe::LogLevel::Warning, "t", "to the plugin");
        const int pluginCalls = end();
        check("the plugin's scoped handler gets the messages meanwhile", pluginCalls == 1 && g_host == 0);
        rpe::log(rpe::LogLevel::Warning, "t", "to the host");
        check("...and the host's is back once the plugin stops it", g_host == 1);
        check("...unloaded", lib.unload());
        rpe::log(rpe::LogLevel::Warning, "t", "after unload");
        check("logging after the unload is fine", g_host == 2);
    }

    // 2. A static object of the plugin holds it: destroyed at unload.
    {
        QLibrary lib(path);
        check("loaded again", lib.load());
        auto start = fn<void (*)()>(lib, "rpe_test_plugin_static_main");
        if (!start)
        {
            check("its function", false);
            return 1;
        }
        start();
        g_host = 0;
        rpe::log(rpe::LogLevel::Warning, "t", "to the plugin");
        check("the plugin's static handler is in use", g_host == 0);
        check("...unloaded", lib.unload());
        rpe::log(rpe::LogLevel::Warning, "t", "after unload");
        check("...its static object gave the host's handler back at unload", g_host == 1);
    }

    // 3. A plugin that sets a handler and never takes it away, then is
    //    unloaded: nothing may log through it any more, but the process must
    //    still exit cleanly.
    {
        QLibrary lib(path);
        check("loaded a third time", lib.load());
        auto set = fn<void (*)()>(lib, "rpe_test_plugin_set_handler");
        if (!set)
        {
            check("its function", false);
            return 1;
        }
        set();
        check("...unloaded with its handler still set", lib.unload());
    }
    printf(g_fails ? "\n%d FAILED\n" : "\nALL PASS (and the exit below must not crash)\n", g_fails);
    return g_fails ? 1 : 0;
}
