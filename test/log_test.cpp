// rpe::log / rpe::setLogHandler: where the library's messages go.
//
//   1. The API: levels have spdlog's numbers, the default goes to Qt's log
//      (Info and up), a handler gets level / category / message, an empty one
//      restores the default, a throwing or re-entrant handler is survived.
//   2. Threads: many threads logging while the handler is swapped; a handler
//      replaced while a call is still running in it.
//   3. A plugin (loaded at run time) logs into the same handler.
//   4. The mirror's warnings (simulation thread), once each.
//   5. The pin list: logged once its state settles, only what changed; a file
//      that can't be read, read again, malformed lines (capped), lines that show
//      nothing (debug only), a file briefly gone while saved (nothing), many
//      quick saves (one message), another file, no file.
//   6. Settings that can't be saved.
#include <flecs.h>

#include <rpe/core/Log.h>
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>
#include <rttr/registration.h>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLibrary>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

struct FlightData
{
    double altitude = 0.0;
};

RTTR_REGISTRATION
{
    rttr::registration::class_<FlightData>("FlightData").property("altitude", &FlightData::altitude);
}

static int g_fails = 0;
static void check(const std::string& n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n.c_str());
    fflush(stdout);
    if (!ok)
        ++g_fails;
}

using rpe::LogLevel;

// ── What reached the host's handler, and what reached Qt's log ────────────────
struct Msg
{
    LogLevel level;
    QString category;
    QString text;
    std::thread::id thread;
};
static std::mutex g_mutex;
static std::vector<Msg> g_got;
static std::vector<std::pair<QtMsgType, QString>> g_qt;

static void collect()
{
    rpe::setLogHandler([](LogLevel l, const char* c, const QString& m) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_got.push_back({ l, QString::fromLatin1(c), m, std::this_thread::get_id() });
    });
}
static void clearAll()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_got.clear();
    g_qt.clear();
}
static std::vector<Msg> got(const char* category = nullptr)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<Msg> out;
    for (const Msg& m : g_got)
        if (!category || m.category == QLatin1String(category))
            out.push_back(m);
    return out;
}
static int count(const char* category, LogLevel level, const QString& containing = QString())
{
    int n = 0;
    for (const Msg& m : got(category))
        if (m.level == level && (containing.isEmpty() || m.text.contains(containing)))
            ++n;
    return n;
}
static std::vector<std::pair<QtMsgType, QString>> qtGot()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_qt;
}
static void qtCapture(QtMsgType t, const QMessageLogContext&, const QString& m)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_qt.push_back({ t, m });
}
static void dump(const char* category)
{
    for (const Msg& m : got(category))
        printf("    %s [%s] %s\n", rpe::logLevelName(m.level), qPrintable(m.category), qPrintable(m.text));
}

static bool spinUntil(const std::function<bool()>& cond, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms)
    {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (cond())
            return true;
        QThread::msleep(5);
    }
    return cond();
}
// Let the event loop run for a while (nothing should happen in it).
static void spinFor(int ms)
{
    spinUntil([] { return false; }, ms);
}

static bool writeFile(const QString& path, const QByteArray& text)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(text) == text.size();
}

// ── 1. The API ─────────────────────────────────────────────────────────────────
static void testApi()
{
    printf("\n-- the API --\n");
    // spdlog::level::level_enum: trace 0, debug 1, info 2, warn 3, err 4, critical 5.
    static_assert(int(LogLevel::Trace) == 0 && int(LogLevel::Debug) == 1 && int(LogLevel::Info) == 2, "spdlog numbers");
    static_assert(int(LogLevel::Warning) == 3 && int(LogLevel::Error) == 4 && int(LogLevel::Critical) == 5, "spdlog numbers");
    check("level names", QString::fromLatin1(rpe::logLevelName(LogLevel::Warning)) == "warning"
                             && QString::fromLatin1(rpe::logLevelName(LogLevel::Critical)) == "critical");

    // No handler: Qt's log, "category: message"; Trace and Debug dropped.
    rpe::setLogHandler({});
    clearAll();
    check("no handler by default", !rpe::hasLogHandler());
    rpe::log(LogLevel::Trace, "rpe.t", "trace");
    rpe::log(LogLevel::Debug, "rpe.t", "debug");
    rpe::log(LogLevel::Info, "rpe.t", "info");
    rpe::log(LogLevel::Warning, "rpe.t", "warn");
    rpe::log(LogLevel::Error, "rpe.t", "err");
    rpe::log(LogLevel::Critical, "rpe.t", "crit");
    const auto qt = qtGot();
    check("the default: Info and up to Qt's log, Trace / Debug dropped", qt.size() == 4);
    check("...as \"category: message\" at the matching Qt level",
          qt.size() == 4 && qt[0] == std::make_pair(QtInfoMsg, QStringLiteral("rpe.t: info"))
              && qt[1] == std::make_pair(QtWarningMsg, QStringLiteral("rpe.t: warn"))
              && qt[2] == std::make_pair(QtCriticalMsg, QStringLiteral("rpe.t: err"))
              && qt[3] == std::make_pair(QtCriticalMsg, QStringLiteral("rpe.t: crit")));

    // A handler: everything, as given; nothing to Qt.
    collect();
    clearAll();
    check("a handler is set", rpe::hasLogHandler());
    rpe::log(LogLevel::Trace, "rpe.x", "t");
    rpe::log(LogLevel::Debug, "rpe.x", "d");
    rpe::log(LogLevel::Warning, "rpe.x", QStringLiteral("caf\u00E9 \u015F"));
    rpe::logf(LogLevel::Error, "rpe.y", "%d lines in %s", 12, "caf\xc3\xa9.txt");
    rpe::log(LogLevel::Info, nullptr, "no category");
    const auto g = got();
    check("the handler gets every level, Trace and Debug too",
          g.size() == 5 && g[0].level == LogLevel::Trace && g[1].level == LogLevel::Debug);
    check("...the category and the text as given (non-ASCII too)",
          g.size() == 5 && g[2].category == "rpe.x" && g[2].text == QStringLiteral("caf\u00E9 \u015F"));
    check("logf formats printf-style (UTF-8)", g.size() == 5 && g[3].text == QStringLiteral("12 lines in caf\u00E9.txt"));
    check("no category: \"rpe\"", g.size() == 5 && g[4].category == "rpe");
    check("...and nothing goes to Qt's log", qtGot().empty());

    rpe::setLogHandler({});
    clearAll();
    rpe::log(LogLevel::Warning, "rpe.x", "back");
    check("an empty handler restores the default", !rpe::hasLogHandler() && got().empty() && qtGot().size() == 1);

    // A handler that throws: that message goes to Qt, a note says why; the
    // handler stays set (the next message tries it again).
    static int calls = 0;
    rpe::setLogHandler([](LogLevel, const char*, const QString& m) {
        ++calls;
        if (m == QLatin1String("boom"))
            throw std::runtime_error("logger failed");
    });
    clearAll();
    rpe::log(LogLevel::Warning, "rpe.x", "boom");
    rpe::log(LogLevel::Warning, "rpe.x", "fine");
    const auto q2 = qtGot();
    check("a throwing handler: the message goes to Qt's log, with a note",
          q2.size() == 2 && q2[0].second == "rpe.x: boom" && q2[1].second.contains("threw"));
    check("...and the handler is still used afterwards", calls == 2);

    // A handler that logs through rpe::log itself: the inner one goes to Qt.
    static int outer = 0;
    rpe::setLogHandler([](LogLevel, const char*, const QString& m) {
        ++outer;
        rpe::log(LogLevel::Warning, "rpe.inner", QStringLiteral("inside: ") + m);
    });
    clearAll();
    rpe::log(LogLevel::Warning, "rpe.x", "outer");
    check("a re-entrant handler: called once, the inner message goes to Qt (no recursion)",
          outer == 1 && qtGot().size() == 1 && qtGot()[0].second == "rpe.inner: inside: outer");
    rpe::setLogHandler({});
}

// ── 2. Threads ───────────────────────────────────────────────────────────────────
static void testThreads()
{
    printf("\n-- threads --\n");
    // Many threads logging while the main thread swaps the handler (and, now and
    // then, takes it away): every message lands exactly once, in a handler or in
    // Qt's log.
    static std::atomic<int> inHandler{ 0 };
    static std::atomic<int> inQt{ 0 };
    QtMessageHandler prev = qInstallMessageHandler([](QtMsgType t, const QMessageLogContext&, const QString& m) {
        if (t == QtWarningMsg && m.startsWith(QLatin1String("rpe.thread")))
            ++inQt;
    });
    const auto handlerA = [](LogLevel, const char*, const QString&) { ++inHandler; };
    const auto handlerB = [](LogLevel, const char*, const QString&) { ++inHandler; };
    constexpr int kThreads = 8;
    constexpr int kEach = 2000;
    std::atomic<bool> go{ false };
    std::atomic<int> done{ 0 };
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t)
        threads.emplace_back([&go, &done] {
            while (!go)
                std::this_thread::yield();
            for (int i = 0; i < kEach; ++i)
                rpe::log(LogLevel::Warning, "rpe.thread", QStringLiteral("m"));
            ++done;
        });
    go = true;
    // Swap until every thread is through (however slow they run, e.g. under a
    // sanitizer), at least 300 times.
    for (int i = 0; i < 300 || done < kThreads; ++i)
    {
        if (i % 3 == 2)
            rpe::setLogHandler({});
        else
            rpe::setLogHandler(i % 2 ? rpe::LogHandler(handlerA) : rpe::LogHandler(handlerB));
        std::this_thread::yield();
    }
    for (auto& t : threads)
        t.join();
    rpe::setLogHandler({});
    qInstallMessageHandler(prev);
    check("8 threads x 2000 messages while the handler is swapped: each lands exactly once",
          inHandler + inQt == kThreads * kEach);
    check("...some in a handler, some in Qt's log", inHandler > 0 && inQt > 0);

    // A handler replaced (and its captures released by the host) while a call is
    // still running in it on another thread: the running call keeps it alive.
    auto alive = std::make_shared<int>(42);
    std::mutex m;
    std::condition_variable cv;
    bool entered = false;
    bool release = false;
    int seen = 0;
    rpe::setLogHandler([alive, &m, &cv, &entered, &release, &seen](LogLevel, const char*, const QString&) {
        std::unique_lock<std::mutex> lock(m);
        entered = true;
        cv.notify_all();
        cv.wait(lock, [&] { return release; });
        seen = *alive; // the capture must still be there
    });
    std::weak_ptr<int> watch = alive;
    alive.reset();
    std::thread t([] { rpe::log(LogLevel::Warning, "rpe.slow", "slow"); });
    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return entered; });
    }
    rpe::setLogHandler({}); // replaced while the call above is still inside it
    const bool keptAlive = !watch.expired();
    {
        std::lock_guard<std::mutex> lock(m);
        release = true;
    }
    cv.notify_all();
    t.join();
    check("a handler replaced mid-call stays alive until that call returns", keptAlive && seen == 42);
    check("...and is released afterwards", watch.expired());
    QCoreApplication::processEvents();
}

// ── 3. A plugin shares the handler ───────────────────────────────────────────────
static void testPlugin()
{
    printf("\n-- a plugin --\n");
    QLibrary lib(QStringLiteral(RPE_LOG_PLUGIN_PATH));
    check("the test plugin loads", lib.load());
    using LogFn = void (*)(const char*);
    using HasFn = bool (*)();
    auto logFn = reinterpret_cast<LogFn>(lib.resolve("rpe_test_plugin_log"));
    auto hasFn = reinterpret_cast<HasFn>(lib.resolve("rpe_test_plugin_has_handler"));
    check("...and has its functions", logFn && hasFn);
    if (!logFn || !hasFn)
        return;
    rpe::setLogHandler({});
    check("the plugin sees no handler before the host sets one", !hasFn());
    collect();
    clearAll();
    check("...and the host's once it is set", hasFn());
    logFn("from the plugin");
    const auto g = got("plugin.test");
    check("a plugin's message reaches the host's handler",
          g.size() == 1 && g[0].level == LogLevel::Warning && g[0].text == "from the plugin");
    rpe::setLogHandler({});
    lib.unload();
}

// ── 4. The mirror ────────────────────────────────────────────────────────────────
static void testMirror()
{
    printf("\n-- the mirror --\n");
    collect();
    clearAll();
    flecs::world world;
    world.entity("Jet_1").set<FlightData>({ 1.0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    rpe::EcsMirror mirror;
    mirror.attach(&world);
    mirror.setScanIntervalsMs(0, 0);
    mirror.setRequiredComponent(QStringLiteral("NoSuchComponent"));
    // The simulation runs on its own thread, as in the host.
    std::thread sim([&world] {
        for (int i = 0; i < 40; ++i)
            world.progress(0.016f);
    });
    sim.join();
    const int warnings = count("rpe.mirror", LogLevel::Warning, "NoSuchComponent");
    check("a required component that isn't there: one warning, not one per frame", warnings == 1);
    const auto g = got("rpe.mirror");
    check("...from the simulation thread", !g.empty() && g[0].thread != std::this_thread::get_id());
    check("...saying the list stays empty", !g.empty() && g[0].text.contains("stays empty"));
    check("...and nothing to Qt's log", qtGot().empty());
    mirror.detach();
    rpe::setLogHandler({});
}

// ── 5. The pin list ──────────────────────────────────────────────────────────────
struct PinEnv
{
    QTemporaryDir dir;
    QString list;
    flecs::world world;
    rpe::EcsMirror mirror;
    rpe::PinnedPropertiesWidget w;
    QTimer* logTimer = nullptr;
    PinEnv()
    {
        list = dir.path() + "/pins.txt";
        w.setSettingsGroup(QString());
        mirror.attach(&world);
        w.setChannel(mirror.channel());
        logTimer = w.findChild<QTimer*>(QStringLiteral("pinListLogTimer"));
        if (logTimer)
            logTimer->setInterval(150); // 1 s in the app
        w.show(); // a hidden widget logs nothing (see testPinListHidden)
    }
    ~PinEnv()
    {
        mirror.detach();
    }
    void pump(int n = 1)
    {
        for (int i = 0; i < n; ++i)
        {
            world.progress(0.016f);
            w.pollNow();
            QCoreApplication::processEvents();
        }
    }
    // Pump until the log timer has fired and stayed quiet (the state settled).
    void settle()
    {
        QElapsedTimer t;
        t.start();
        int quiet = 0;
        while (t.elapsed() < 4000 && quiet < 30)
        {
            pump();
            QThread::msleep(10);
            quiet = (logTimer && logTimer->isActive()) ? 0 : quiet + 1;
        }
    }
    void save(const QByteArray& text)
    {
        writeFile(list, text);
        w.reloadPinList();
    }
};

static void testPinList()
{
    printf("\n-- the pin list --\n");
    collect();
    PinEnv env;
    check("the log timer is there", env.logTimer != nullptr);
    if (!env.logTimer)
        return;
    clearAll();
    env.settle();
    check("no file: nothing logged", got("rpe.pinlist").empty());
    check("...and pinListFileOk", env.w.pinListFileOk());

    // A good file.
    rpe::TypeBridge::registerTypes<FlightData>();
    env.world.entity("Jet_1").set<FlightData>({ 1.0 });
    writeFile(env.list, "FlightData.altitude | Altitude\n[G]\nFlightData.altitude\n");
    clearAll();
    env.w.setPinListFile(env.list);
    env.settle();
    check("a file: one line, which one and how many lines (info)",
          got("rpe.pinlist").size() == 1
              && count("rpe.pinlist", LogLevel::Info, QStringLiteral("pin list file %1: 2 lines read").arg(QDir::toNativeSeparators(env.list))) == 1);
    dump("rpe.pinlist");

    // Saved again without a change, reloaded, the simulation running: nothing new.
    clearAll();
    env.save("FlightData.altitude | Altitude\n[G]\nFlightData.altitude\n");
    env.w.reloadPinList();
    env.pump(40);
    env.settle();
    check("the same content again, reloads, frames: nothing", got("rpe.pinlist").empty());

    // Malformed lines.
    clearAll();
    env.save("FlightData.altitude\nFlightData.x | n | min=3 max=1\nnot a line\nFlightData.y | n | foo=1\n");
    env.settle();
    check("malformed lines: one summary warning (the host's file read again: by its name)",
          count("rpe.pinlist", LogLevel::Warning, "pins.txt: 4 lines read, 3 malformed") == 1);
    check("...and one warning per line, with file:line, text and reason",
          count("rpe.pinlist", LogLevel::Warning, "pins.txt:2: FlightData.x | n | min=3 max=1 (min is above max)") == 1
              && count("rpe.pinlist", LogLevel::Warning, "pins.txt:3: not a line (not Component.field)") == 1
              && count("rpe.pinlist", LogLevel::Warning, "pins.txt:4:") == 1);
    dump("rpe.pinlist");
    clearAll();
    env.pump(40);
    env.settle();
    check("...not again while the file stays the same", got("rpe.pinlist").empty());

    // A file that's all wrong: capped.
    QByteArray many;
    for (int i = 0; i < 25; ++i)
        many += "bad line " + QByteArray::number(i) + "\n";
    clearAll();
    env.save(many);
    env.settle();
    int perLine = 0;
    for (const Msg& m : got("rpe.pinlist"))
        if (m.level == LogLevel::Warning && m.text.startsWith("pins.txt:") && m.text.contains("bad line"))
            ++perLine;
    check("25 malformed lines: 20 of them logged", perLine == 20);
    check("...then \"and 5 more\"", count("rpe.pinlist", LogLevel::Warning, QStringLiteral("\u2026and 5 more")) == 1);

    // The file goes away: one warning, however often it's reloaded.
    env.save("FlightData.altitude\n");
    env.settle();
    clearAll();
    QFile::remove(env.list);
    env.w.reloadPinList();
    env.settle();
    for (int i = 0; i < 5; ++i)
        env.w.reloadPinList();
    env.pump(20);
    env.settle();
    check("the file can't be read: one warning", count("rpe.pinlist", LogLevel::Warning, "can't read the pin list file") == 1);
    check("...and pinListFileOk says so", !env.w.pinListFileOk());
    check("...nothing else", got("rpe.pinlist").size() == 1);

    // It comes back.
    clearAll();
    env.save("FlightData.altitude\n");
    env.settle();
    check("read again: one info line, with its lines",
          got("rpe.pinlist").size() == 1 && count("rpe.pinlist", LogLevel::Info, "can be read again") == 1
              && count("rpe.pinlist", LogLevel::Info, "1 line read") == 1 && env.w.pinListFileOk());

    // Briefly gone while an editor saves (removed, then written again): nothing.
    clearAll();
    QFile::remove(env.list);
    env.w.reloadPinList();
    env.pump(2);
    env.save("FlightData.altitude\n");
    env.settle();
    check("gone for a moment while saved: nothing logged", got("rpe.pinlist").empty());

    // Many quick saves: only where it ended up.
    clearAll();
    for (int i = 0; i < 10; ++i)
    {
        env.save("FlightData.altitude\n" + QByteArray(i % 2 ? "bad\n" : "FlightData.altitude | A\n"));
        env.pump(2);
    }
    env.save("FlightData.altitude | Final\n");
    env.settle();
    check("ten quick saves: one message, for the last content",
          got("rpe.pinlist").size() == 1 && count("rpe.pinlist", LogLevel::Info, "1 line read") == 1);

    // Lines that show nothing: trace, never a warning.
    clearAll();
    env.save("FlightData.altitude\nNoSuchComponent.x\nFlightData.no_field\n");
    env.settle();
    check("lines that show nothing: trace only",
          count("rpe.pinlist", LogLevel::Trace, "pins.txt:2: NoSuchComponent.x shows nothing") == 1
              && count("rpe.pinlist", LogLevel::Trace, "pins.txt:3: FlightData.no_field shows nothing") == 1
              && count("rpe.pinlist", LogLevel::Debug) == 0 && count("rpe.pinlist", LogLevel::Warning) == 0);
    dump("rpe.pinlist");
    clearAll();
    env.pump(40);
    env.settle();
    check("...not again while they stay that way", got("rpe.pinlist").empty());

    // Before the simulation made its entities every line shows nothing: trace
    // only, then nothing when they appear.
    {
        collect();
        PinEnv fresh;
        writeFile(fresh.list, "FlightData.altitude\n");
        clearAll();
        fresh.w.setPinListFile(fresh.list);
        fresh.settle();
        const int earlyTrace = count("rpe.pinlist", LogLevel::Trace, "shows nothing");
        clearAll();
        fresh.world.entity("Late").set<FlightData>({ 2.0 });
        fresh.settle();
        check("a line with no entity yet: trace, not a warning",
              earlyTrace == 1 && count("rpe.pinlist", LogLevel::Warning) == 0);
        check("...and nothing when the entity appears", got("rpe.pinlist").empty());
    }

    // Another file, then none.
    const QString other = env.dir.path() + "/other.txt";
    writeFile(other, "FlightData.altitude\n");
    clearAll();
    env.w.setUserPinListFile(other);
    env.settle();
    check("another file: one line, the whole path and its lines",
          got("rpe.pinlist").size() == 1
              && count("rpe.pinlist", LogLevel::Info, QDir::toNativeSeparators(other) + ": 1 line read") == 1);
    clearAll();
    env.save(""); // (the host's file, not in use)
    writeFile(other, "FlightData.altitude\nFlightData.mach\n");
    env.w.reloadPinList();
    env.settle();
    check("...read again: still the whole path (not the host's file)",
          count("rpe.pinlist", LogLevel::Info, QDir::toNativeSeparators(other) + ": 2 lines read") == 1);
    clearAll();
    env.w.setUserPinListFile(QString());
    env.w.setPinListFile(QString());
    env.settle();
    check("no file any more: info", count("rpe.pinlist", LogLevel::Info, "no pin list file") == 1 && got("rpe.pinlist").size() == 1);

    // A file that isn't there from the start.
    clearAll();
    env.w.setPinListFile(env.dir.path() + "/missing.txt");
    env.settle();
    check("a file missing from the start: one warning, with the whole path",
          got("rpe.pinlist").size() == 1
              && count("rpe.pinlist", LogLevel::Warning,
                       "can't read the pin list file " + QDir::toNativeSeparators(env.dir.path() + "/missing.txt")) == 1);
    rpe::setLogHandler({});
}

// The widget hidden (a closed dock): nothing logged meanwhile; shown again: only
// what changed since it last logged, and nothing if it's where it was.
static void testPinListHidden()
{
    printf("\n-- the pin list, hidden --\n");
    collect();
    PinEnv env;
    if (!env.logTimer)
        return;
    rpe::TypeBridge::registerTypes<FlightData>();
    env.world.entity("Jet_1").set<FlightData>({ 1.0 });
    env.w.hide();
    writeFile(env.list, "FlightData.altitude\n");
    clearAll();
    env.w.setPinListFile(env.list);
    env.settle();
    env.save("FlightData.altitude\nbad line\n");
    env.settle();
    check("hidden: nothing logged", got("rpe.pinlist").empty());
    env.w.show();
    env.settle();
    check("shown: what it is now, once (one summary + the malformed line)",
          got("rpe.pinlist").size() == 2 && count("rpe.pinlist", LogLevel::Warning, "2 lines read, 1 malformed") == 1
              && count("rpe.pinlist", LogLevel::Warning, "pins.txt:2: bad line") == 1);

    // Hidden and shown again, the file the same: nothing (a dock opened and closed).
    clearAll();
    for (int i = 0; i < 3; ++i)
    {
        env.w.hide();
        env.pump(5);
        env.w.show();
        env.settle();
    }
    check("hidden and shown again, nothing changed: nothing", got("rpe.pinlist").empty());

    // Changed and changed back while hidden: nothing either.
    env.w.hide();
    env.save("FlightData.altitude\n");
    env.settle();
    env.save("FlightData.altitude\nbad line\n");
    env.settle();
    env.w.show();
    env.settle();
    check("changed and back while hidden: nothing", got("rpe.pinlist").empty());

    // Changed while hidden: that, once shown.
    env.w.hide();
    env.save("FlightData.altitude\n");
    env.settle();
    check("...changed while hidden: still nothing", got("rpe.pinlist").empty());
    env.w.show();
    env.settle();
    check("...shown: the change", got("rpe.pinlist").size() == 1 && count("rpe.pinlist", LogLevel::Info, "pins.txt: 1 line read") == 1);

    // Hidden, values still arrive (slower): shown, they're current at once.
    env.w.hide();
    env.world.entity("Jet_1").set<FlightData>({ 77.0 });
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 600)
    {
        env.world.progress(0.016f);
        QCoreApplication::processEvents();
        QThread::msleep(10);
    }
    env.world.progress(0.016f);
    env.w.show();
    QCoreApplication::processEvents();
    bool current = false;
    for (QTreeWidgetItemIterator it(env.w.findChild<QTreeWidget*>()); *it; ++it)
        current = current || (*it)->text(1) == "77";
    check("shown again: the value is current", current);
    rpe::setLogHandler({});
}

// ── Two plugins' scopes, ended in the order they began ───────────────────────────
static void testScopesOutOfOrder()
{
    printf("\n-- scopes ended out of order --\n");
    using rpe::ScopedLogHandler;
    std::vector<std::string> seen;
    const auto to = [&seen](const char* who) {
        return [&seen, who](LogLevel, const char*, const QString&) { seen.emplace_back(who); };
    };
    rpe::setLogHandler(to("host"));
    auto a = std::make_unique<ScopedLogHandler>(to("A"));
    auto b = std::make_unique<ScopedLogHandler>(to("B"));
    auto c = std::make_unique<ScopedLogHandler>(to("C"));
    a.reset(); // plugin A unloads: its code is gone from here on
    rpe::log(LogLevel::Info, "t", "1");
    c.reset();
    rpe::log(LogLevel::Info, "t", "2");
    b.reset();
    rpe::log(LogLevel::Info, "t", "3");
    check("the last one's end brings back the host's handler, never A's",
          seen == std::vector<std::string> { "C", "B", "host" });
    rpe::setLogHandler({});
}

// ── 6. Settings that can't be saved ──────────────────────────────────────────────
static void testSettings()
{
    printf("\n-- settings --\n");
    collect();
    clearAll();
    QTemporaryDir dir;
    {
        rpe::PinnedPropertiesWidget w;
        w.setSettingsFile(dir.path()); // a folder: QSettings can't write it
        w.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
        spinFor(700); // the save is delayed (400 ms)
        check("settings that can't be saved: a warning (rpe.settings)",
              count("rpe.settings", LogLevel::Warning, "could not save its settings") == 1);
        w.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::ByEntity);
        spinFor(700);
    } // and once more when it closes
    check("...once, not at every save", count("rpe.settings", LogLevel::Warning, "could not save its settings") == 1);
    rpe::setLogHandler({});
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    qInstallMessageHandler(qtCapture);
    testApi();
    testThreads();
    qInstallMessageHandler(qtCapture);
    testPlugin();
    testMirror();
    testPinList();
    testPinListHidden();
    testSettings();
    testScopesOutOfOrder();
    rpe::setLogHandler({});
    qInstallMessageHandler(nullptr);
    printf(g_fails ? "\n%d FAILED\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
