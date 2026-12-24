// Handing a mirror over: another world on the producer side, another mirror (or
// none, or a world) on the GUI side. Nothing of the old one may stay behind — no
// stale lists, no stale pins, and no work left running for a view that's gone.
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/EntityComponentBrowser.h>
#include <rpe/ecs/EntityListWidget.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>
#include <rpe/gui/PropertyEditor.h>

#include <rttr/registration.h>

#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QListWidget>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>
#include <functional>
#include <memory>
#include <thread>

struct Body
{
    double mass = 1.0;
    std::shared_ptr<int> extra;
};

RTTR_REGISTRATION
{
    rttr::registration::class_<Body>("Body").property("mass", &Body::mass);
}

static int g_fails = 0;
static void check(const char* n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n);
    if (!ok)
        ++g_fails;
}

static bool waitFor(const std::function<bool()>& done, const std::function<void()>& step, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!done())
    {
        if (t.elapsed() > ms)
            return false;
        step();
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    return true;
}

static QStringList labels(rpe::EntityComponentBrowser& b)
{
    QStringList out;
    auto* l = b.entityList()->findChild<QListWidget*>();
    for (int i = 0; l && i < l->count(); ++i)
        out << l->item(i)->text();
    return out;
}

int main(int argc, char* argv[])
{
    setvbuf(stdout, nullptr, _IONBF, 0); // keep the results if a step crashes
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir tmp;
    qputenv("XDG_CONFIG_HOME", tmp.path().toLocal8Bit()); // never the user's settings
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("rpe-test"));
    app.setApplicationName(QStringLiteral("mirror-handover"));

    rpe::TypeBridge::registerType<Body>();
    using Ch = rpe::MirrorChannel;

    // ── producer side: attach() to another world ─────────────────────────────────
    {
        flecs::world a, b;
        a.component<Body>();
        a.prefab("Crate").set<Body>({});
        const auto liked = a.entity("Likes").add(flecs::Relationship);
        a.entity("Bob");
        (void)liked;
        a.entity("OnlyInA").set<Body>({});

        rpe::EcsMirror m;
        const auto ch = m.channel();
        Ch::AutoPinRule rule { QStringLiteral("Body"), QStringLiteral("mass"), QString() };
        ch->setAutoPins({ rule });
        m.attach(&a, rpe::EcsMirror::PumpMode::Manual);
        m.pump();
        QVector<Ch::PrefabEntry> prefabs;
        QVector<Ch::CatalogEntry> catalog;
        QVector<Ch::AutoPinTarget> targets;
        QVector<Ch::TargetEntry> cands;
        QVector<Ch::EntityEntry> ents;
        ch->pollPrefabs(prefabs);
        ch->pollCatalogEntries(catalog);
        ch->pollAutoPinTargets(targets);
        ch->pollTargetCandidates(cands);
        ch->pollEntities(ents);
        check("world A: prefab, catalog, auto-pin target and candidates arrive",
              prefabs.size() == 1 && !catalog.isEmpty() && !targets.isEmpty() && !cands.isEmpty() && !ents.isEmpty());

        m.attach(&b, rpe::EcsMirror::PumpMode::Manual); // an empty world
        m.pump();
        check("world B: its (empty) entity list is published", ch->pollEntities(ents) && ents.isEmpty());
        check("world B: its (empty) prefab list is published", ch->pollPrefabs(prefabs) && prefabs.isEmpty());
        check("world B: its (empty) catalog is published", ch->pollCatalogEntries(catalog) && catalog.isEmpty());
        check("world B: its (empty) target list is published", ch->pollTargetCandidates(cands) && cands.isEmpty());
        check("world B: auto-pin targets of A are taken back", ch->pollAutoPinTargets(targets) && targets.isEmpty());
        m.detach();
    }

    // ── GUI side: the browser and the pin list go away ───────────────────────────
    {
        flecs::world w;
        auto e = w.entity("E").set<Body>({});
        rpe::EcsMirror m;
        m.attach(&w, rpe::EcsMirror::PumpMode::Manual);
        const auto ch = m.channel();
        {
            rpe::EntityComponentBrowser browser;
            rpe::PinnedPropertiesWidget pins;
            browser.setPinnedPropertiesWidget(&pins);
            browser.setMirror(&m);
            browser.show();
            pins.pin(e.id(), QStringLiteral("E"), QStringLiteral("Body"), QStringLiteral("mass"));
            const auto step = [&] { m.pump(); };
            waitFor([&] { return ch->takeIntent().entity == e.id(); }, step);
            browser.propertyEditor()->setFilterText(QStringLiteral("mass"));
            waitFor([&] { return false; }, step, 60);
            const Ch::Intent in = ch->takeIntent();
            check("while shown: the entity, a search and the pin are asked for",
                  in.entity == e.id() && in.searchText == QStringLiteral("mass") && in.pins.size() == 1);
        }
        const Ch::Intent in = ch->takeIntent();
        check("browser gone: no entity is mirrored any more", in.entity == 0 && in.paths.isEmpty());
        check("browser gone: no search keeps running", in.searchText.isEmpty());
        check("pin list gone: nothing is watched any more", in.pins.isEmpty() && in.autoPins.isEmpty());

        // A new pin list that took over BEFORE the old one was deleted keeps its pins.
        auto oldPins = std::make_unique<rpe::PinnedPropertiesWidget>();
        rpe::PinnedPropertiesWidget newPins;
        oldPins->setChannel(ch);
        oldPins->pin(e.id(), QStringLiteral("E"), QStringLiteral("Body"), QStringLiteral("mass"));
        newPins.pin(e.id(), QStringLiteral("E"), QStringLiteral("Body"), QStringLiteral("mass"));
        newPins.setChannel(ch);
        oldPins.reset();
        const Ch::Intent in2 = ch->takeIntent();
        check("deleting a replaced pin list leaves the new one's pins", in2.pins.size() == 1 && !in2.autoPins.isEmpty());
        newPins.setChannel(nullptr);
        const Ch::Intent in3 = ch->takeIntent();
        check("setChannel(nullptr) stops the watching", in3.pins.isEmpty() && in3.autoPins.isEmpty());
        m.detach();
    }

    // ── GUI side: from one mirror to another, to none, to a world ────────────────
    {
        flecs::world wa, wb;
        auto ea = wa.entity("InA").set<Body>({ 2.0, nullptr });
        wb.entity("InB").set<Body>({ 3.0, nullptr });
        rpe::EcsMirror ma, mb;
        ma.attach(&wa, rpe::EcsMirror::PumpMode::Manual);
        mb.attach(&wb, rpe::EcsMirror::PumpMode::Manual);
        rpe::EntityComponentBrowser browser;
        rpe::PinnedPropertiesWidget pins;
        rpe::EntityComponentBrowser::Settings s;
        s.editPolicy = rpe::EditPolicy::WriteBack;
        browser.setSettings(s);
        browser.setPinnedPropertiesWidget(&pins);
        browser.setMirror(&ma);
        browser.show();
        const auto step = [&] {
            ma.pump();
            mb.pump();
        };
        check("mirror A is shown", waitFor([&] { return labels(browser) == QStringList { QStringLiteral("InA") }; }, step));
        waitFor([&] { return ma.channel()->takeIntent().entity != 0; }, step);

        browser.setMirror(&mb);
        check("mirror B is shown", waitFor([&] { return labels(browser) == QStringList { QStringLiteral("InB") }; }, step));
        check("mirror A is left alone", ma.channel()->takeIntent().entity == 0);

        browser.setWorld(&wa);
        QCoreApplication::processEvents();
        check("world mode shows the world's entities", labels(browser) == QStringList { QStringLiteral("InA") });
        check("world mode: mirror B is left alone", mb.channel()->takeIntent().entity == 0);
        check("world mode: the pin list lets go of the mirror",
              [&] { pins.pin(1, QStringLiteral("x"), QStringLiteral("Body"), QStringLiteral("mass"));
                    return mb.channel()->takeIntent().pins.isEmpty(); }());
        auto* write = browser.findChild<QCheckBox*>();
        check("world mode: \"write back\" is on, and the editor does it",
              write && write->isChecked() && browser.propertyEditor()->editPolicy() == rpe::EditPolicy::WriteBack);

        write->setChecked(false);
        check("the write toggle is kept in the settings", browser.settings().editPolicy == rpe::EditPolicy::LocalEdit);

        browser.setMirror(&ma);
        waitFor([&] { return ma.channel()->takeIntent().entity == ea.id(); }, step);
        browser.setMirror(nullptr);
        check("no mirror: the panels are empty", labels(browser).isEmpty());
        check("no mirror: mirror A is left alone", ma.channel()->takeIntent().entity == 0);
        ma.detach();
        mb.detach();
    }

    // ── setMirror() from another thread, the mirror gone before the GUI gets to it ──
    {
        flecs::world w;
        w.entity("E").set<Body>({});
        rpe::EntityComponentBrowser browser;
        browser.show();
        std::thread sim([&] {
            auto m = std::make_unique<rpe::EcsMirror>();
            m->attach(&w, rpe::EcsMirror::PumpMode::Manual);
            browser.setMirror(m.get());
            m->pump();
        }); // the mirror dies here
        sim.join();
        for (int i = 0; i < 20; ++i)
        {
            QCoreApplication::processEvents();
            QThread::msleep(5);
        }
        check("a queued setMirror() doesn't touch the dead mirror", true);
    }

    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
