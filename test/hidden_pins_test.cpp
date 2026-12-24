// A hidden pin panel (a closed dock, another tab) costs the simulation nothing but
// knowing which rows there are: the mirror doesn't read the pinned values until the
// panel is shown again — then all of them, at once.
#include "pin_test_util.h"

#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/MirrorChannel.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>

#include <rttr/registration.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>

// How often the simulation side read a value.
static int g_reads = 0;
struct Motor
{
    double speed = 1;
    double readSpeed() const
    {
        ++g_reads;
        return speed;
    }
    void writeSpeed(double v)
    {
        speed = v;
    }
};

RTTR_REGISTRATION
{
    rttr::registration::class_<Motor>("Motor").property("speed", &Motor::readSpeed, &Motor::writeSpeed);
}

static int g_fails = 0;
static void check(const char* n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n);
    if (!ok)
        ++g_fails;
}

using rpe::MirrorChannel;

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    QTemporaryDir dir;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    rpe::TypeBridge::registerTypes<Motor>();

    flecs::world world;
    auto a = world.entity("Unit_1").set<Motor>({ 10 });
    auto b = world.entity("Unit_2").set<Motor>({ 20 });
    const auto aid = static_cast<qulonglong>(a.id());
    rpe::EcsMirror mirror;
    mirror.attach(&world);

    const QString list = dir.filePath("pins.txt");
    {
        QFile f(list);
        f.open(QIODevice::WriteOnly);
        f.write("Motor.speed | Speed\n"); // both units: one is a session pin too
    }

    rpe::PinnedPropertiesWidget w;
    w.setMirror(&mirror); // never shown yet: a dock that starts closed
    w.setPinListFile(list);
    w.pin(aid, "Unit_1", "Motor", "speed");
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i)
        {
            world.progress(0.016f);
            w.pollNow();
            QApplication::processEvents();
        }
    };
    auto* tree = w.findChild<QTreeWidget*>();
    const auto texts = [&] {
        QStringList out;
        for (QTreeWidgetItem* it : pintest::rows(tree))
            for (int c = 1; c < tree->columnCount(); ++c)
                if (!it->text(c).isEmpty())
                    out << it->text(c);
        out.sort();
        return out.join(",");
    };

    g_reads = 0;
    frames(20);
    check("not shown yet: no value is read", g_reads == 0);
    check("...the rows are there, waiting (the list's too)", texts() == QStringLiteral("\u2026,\u2026"));

    w.show();
    frames(2);
    check("shown: the values", texts() == "10,20" && g_reads > 0);

    w.hide();
    frames(2);
    g_reads = 0;
    a.set<Motor>({ 11 });
    b.set<Motor>({ 21 });
    frames(20);
    check("hidden: none read", g_reads == 0);

    // What the rows ARE is still followed: an entity the list matches goes, a pin's
    // entity is replaced.
    auto c = world.entity("Unit_3").set<Motor>({ 33 });
    a.destruct();
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 700)
    {
        frames(1);
        QThread::msleep(10);
    }
    const auto pins = w.pins();
    check("...a session pin still follows its entity's replacement",
          pins.size() == 1 && pins[0].entity == static_cast<qulonglong>(c.id()));
    check("...still nothing read", g_reads == 0);

    // An edit queued through the channel is applied all the same.
    mirror.channel()->queuePinEdit({ static_cast<qulonglong>(b.id()), "Motor", "speed", 0 }, rttr::variant(22.0));
    frames(1);
    check("...an edit is still applied", b.get<Motor>().speed == 22.0);

    w.show();
    frames(2);
    check("shown again: every value, current", texts() == "22,33");

    // Hidden and shown with the simulation standing still: the values from before
    // aren't passed off as current ones.
    w.hide();
    frames(2);
    b.set<Motor>({ 23 });
    w.show();
    check("shown while the simulation stands still: at first as before", texts() == "22,33");
    t.restart();
    while (t.elapsed() < 1300)
    {
        QApplication::processEvents();
        QThread::msleep(10);
    }
    check("...then unknown, not stale", texts() == QStringLiteral("\u2026,\u2026"));
    frames(2);
    check("...and there with its next frame", texts() == "23,33");

    // The pause belongs to that panel's pins: another consumer of the channel, or the
    // panel leaving it, starts unpaused.
    w.hide();
    frames(1);
    const quint64 old = mirror.channel()->setPins({ { static_cast<qulonglong>(b.id()), "Motor", "speed", 0 } });
    mirror.channel()->pollPinValues();
    world.progress(0.016f);
    check("another consumer's pins aren't paused", mirror.channel()->pollPinValues().size() >= 1);
    mirror.channel()->setPins({ { static_cast<qulonglong>(c.id()), "Motor", "speed", 0 } });
    mirror.channel()->setPinValuesPaused(old, true); // from the one before
    world.progress(0.016f);
    check("...nor by whoever was there before", mirror.channel()->pollPinValues().size() >= 1);

    {
        rpe::PinnedPropertiesWidget closed;
        closed.setMirror(&mirror);
        closed.pin(static_cast<qulonglong>(b.id()), "Unit_2", "Motor", "speed");
        world.progress(0.016f);
    }
    const MirrorChannel::Intent in = mirror.channel()->takeIntent();
    check("a closed panel that goes away leaves no pins and no pause", in.pins.isEmpty() && !in.pinValuesPaused);

    mirror.detach();
    printf(g_fails ? "\n%d FAILED\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
