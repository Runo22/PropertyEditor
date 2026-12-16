// A pin list the size of a real one: an "@" block of 400 fields over a model
// component on two entities, among 150 other component types. Checks every
// line resolves on both entities, and prints what it costs (sim-thread pump,
// the periodic re-resolve, the GUI poll) with every value changing each frame.
// The bounds are loose: they only catch something going badly wrong.
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>

#include <rttr/registration.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

constexpr int kFields = 400;
constexpr int kOthers = 150;

struct ExtU_ModelA_V_1_12_T
{
    std::array<double, kFields> f {};
    template <int I>
    double get() const
    {
        return f[I];
    }
    template <int I>
    void set(double v)
    {
        f[I] = v;
    }
};

// A type parameter (RTTR reads a template's arguments as types).
template <typename Tag>
struct OtherT
{
    double a = 0, b = 0, c = 0;
};
template <std::size_t N>
using Other = OtherT<std::integral_constant<std::size_t, N>>;

static std::vector<std::string>& names()
{
    static std::vector<std::string> n;
    return n;
}

template <std::size_t... I>
static void registerModel(std::index_sequence<I...>)
{
    rttr::registration::class_<ExtU_ModelA_V_1_12_T> c("ExtU_ModelA_V_1_12_T");
    (c.property(names()[I], &ExtU_ModelA_V_1_12_T::template get<int(I)>, &ExtU_ModelA_V_1_12_T::template set<int(I)>), ...);
}

template <std::size_t N>
static void registerOther()
{
    static const std::string name = "Other_" + std::to_string(N) + "_T";
    rttr::registration::class_<Other<N>>(name).property("a", &Other<N>::a).property("b", &Other<N>::b).property("c", &Other<N>::c);
}

template <std::size_t... N>
static void registerOthers(std::index_sequence<N...>)
{
    (registerOther<N>(), ...);
    rpe::TypeBridge::registerTypes<Other<N>...>();
}

template <std::size_t... N>
static void spawnOthers(flecs::world& world, std::index_sequence<N...>)
{
    (world.entity(("Thing_" + std::to_string(N)).c_str()).template set<Other<N>>({}), ...);
}

static int g_fails = 0;
static void check(const std::string& n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n.c_str());
    fflush(stdout);
    if (!ok)
        ++g_fails;
}

static double ms(std::chrono::steady_clock::duration d)
{
    return std::chrono::duration<double, std::milli>(d).count();
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    for (int i = 0; i < kFields; ++i)
        names().push_back("signal_" + std::to_string(i) + "_value");
    registerModel(std::make_index_sequence<kFields>());
    rpe::TypeBridge::registerTypes<ExtU_ModelA_V_1_12_T>();
    registerOthers(std::make_index_sequence<kOthers>());

    flecs::world world;
    rpe::EcsMirror mirror;
    mirror.attach(&world);
    spawnOthers(world, std::make_index_sequence<kOthers>());
    auto a1 = world.entity("Aircraft_1").set<ExtU_ModelA_V_1_12_T>({});
    auto a2 = world.entity("Aircraft_2").set<ExtU_ModelA_V_1_12_T>({});

    QTemporaryDir dir;
    const QString list = dir.path() + "/pins.txt";
    {
        QByteArray text = "@ ExtU_ModelA_*_T\n[Signals]\n";
        for (int i = 0; i < kFields; ++i)
            text += QByteArray("signal_") + QByteArray::number(i) + "_value | Signal " + QByteArray::number(i) + " | min=-1e6 max=1e6\n";
        QFile f(list);
        f.open(QIODevice::WriteOnly);
        f.write(text);
    }
    rpe::PinnedPropertiesWidget w;
    w.setSettingsGroup(QString());
    w.setChannel(mirror.channel());
    w.resize(600, 800);
    w.show();
    w.setPinListFile(list);

    // Frames: every value changes each frame (the worst case).
    std::vector<double> frame, poll;
    QElapsedTimer t;
    t.start();
    int n = 0;
    // RPE_SCALE_FRAMES=n: exactly n frames (for a profiler), else 3 seconds.
    const int fixedFrames = qEnvironmentVariableIntValue("RPE_SCALE_FRAMES");
    while (fixedFrames > 0 ? n < fixedFrames : t.elapsed() < 3000)
    {
        ++n;
        for (auto e : { a1, a2 })
        {
            ExtU_ModelA_V_1_12_T& m = e.get_mut<ExtU_ModelA_V_1_12_T>();
            for (int i = 0; i < kFields; ++i)
                m.f[i] = n * 0.5 + i;
        }
        auto s = std::chrono::steady_clock::now();
        world.progress(0.016f);
        frame.push_back(ms(std::chrono::steady_clock::now() - s));
        s = std::chrono::steady_clock::now();
        w.pollNow();
        QCoreApplication::processEvents();
        poll.push_back(ms(std::chrono::steady_clock::now() - s));
        QThread::msleep(5);
    }
    const auto stats = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        return std::make_pair(v[v.size() / 2], v.back());
    };
    const auto [frameMed, frameMax] = stats(frame);
    const auto [pollMed, pollMax] = stats(poll);
    printf("frames: %zu, sim-thread frame median %.2f ms, max %.2f ms (the re-resolve every 250 ms)\n", frame.size(), frameMed, frameMax);
    printf("GUI poll (800 changed values) median %.2f ms, max %.2f ms\n", pollMed, pollMax);

    int rows = 0;
    for (QTreeWidgetItemIterator it(w.findChild<QTreeWidget*>()); *it; ++it)
        if ((*it)->text(0).startsWith("Signal "))
            ++rows;
    check("all 400 lines on both entities: 800 rows", rows == 2 * kFields);
    check("no line reported not found", w.unmatchedPinListLines().isEmpty());
    check("a frame stays well under 50 ms (median)", frameMed < 50.0);
    check("the re-resolve stays under 250 ms", frameMax < 250.0);
    mirror.detach();
    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
