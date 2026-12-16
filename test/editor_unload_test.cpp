// The editor plugin (rpe_gui inside a module) saves the pinned properties'
// settings to an INI file, and the host unloads the module before Qt shuts
// down. Qt keeps that INI file's contents in a cache until the process exits;
// nothing rpe put there may point into the unloaded module (a QStringLiteral
// does: its text stays in the module). This test fails by crashing at exit.
#include <QApplication>
#include <QFile>
#include <QLibrary>
#include <QSettings>
#include <QTemporaryDir>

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

int main(int argc, char** argv)
{
    int result = 0;
    QTemporaryDir dir; // nothing touches the user's own settings
    qputenv("XDG_CONFIG_HOME", dir.path().toLocal8Bit());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
    {
        QApplication app(argc, argv);
        const QString ini = dir.filePath(QStringLiteral("editor.ini"));
        {
            QLibrary lib(QStringLiteral(RPE_EDITOR_PLUGIN_PATH));
            check("the editor plugin loads", lib.load());
            using Run = void (*)(const char*, int);
            auto run = reinterpret_cast<Run>(lib.resolve("rpe_test_editor_run"));
            check("...and has its function", run != nullptr);
            if (!run)
                return 1;
            run(ini.toUtf8().constData(), 1);
            run(ini.toUtf8().constData(), 0); // byEntity: a value written again
            run(ini.toUtf8().constData(), 1);
            check("...unloaded", lib.unload());
#if defined(__linux__)
            QFile maps(QStringLiteral("/proc/self/maps"));
            maps.open(QIODevice::ReadOnly);
            check("...and really gone (not kept mapped)", !maps.readAll().contains("rpe_test_editor_plugin"));
#endif
        }
        QSettings s(ini, QSettings::IniFormat);
        check("the settings were saved", s.value(QStringLiteral("rpe/PinnedProperties/viewMode")).toString() == QLatin1String("sideBySide"));
        result = g_fails == 0 ? 0 : 1;
        printf("%s\n", result == 0 ? "ALL PASS (now exiting: a crash from here is the bug)" : "FAILED");
        fflush(stdout);
    }
    return result;
}
