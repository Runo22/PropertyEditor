// Components that share a leaf name ("Stats", "game::Stats", "ai::Stats") must
// never stand in for each other: not in a lookup by name, a removal, a pin, the
// direct-mode list, the required-component filter or the trash's confirm step.
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/ComponentListWidget.h>
#include <rpe/ecs/ComponentScan.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/EntityListWidget.h>

#include <rttr/registration.h>

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QListWidget>
#include <QMouseEvent>

#include <cstdio>

namespace game
{
    struct Stats
    {
        int hp = 0;
    };
} // namespace game
namespace ai
{
    struct Stats
    {
        double aggression = 0;
    };
} // namespace ai
struct Stats
{
    int rank = 0;
};
struct Marker
{
    int m = 0;
};
// Known to flecs by a name of the host's own, given to the bridge unscoped.
struct Xform
{
    double x = 0;
};
// Two unrelated types with one short name; only the bigger one is bridged.
namespace net
{
    struct Packet
    {
        char id = 0;
    };
} // namespace net
namespace io
{
    struct Packet
    {
        double a = 0, b = 0, c = 0;
    };
} // namespace io

RTTR_REGISTRATION
{
    rttr::registration::class_<game::Stats>("game::Stats").property("hp", &game::Stats::hp);
    rttr::registration::class_<ai::Stats>("ai::Stats").property("aggression", &ai::Stats::aggression);
    rttr::registration::class_<Stats>("Stats").property("rank", &Stats::rank);
    rttr::registration::class_<Marker>("Marker").property("m", &Marker::m);
    rttr::registration::class_<Xform>("engine::math::Xform").property("x", &Xform::x);
    rttr::registration::class_<io::Packet>("io::Packet").property("c", &io::Packet::c);
}

static int g_fails = 0;
static void check(const char* n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n);
    if (!ok)
        ++g_fails;
}

static void clickTrash(QListWidget* lw, int row)
{
    QStyleOptionViewItem opt;
    opt.rect = QRect(0, 0, 200, 20);
    const QPoint pos(200 - 10, 10);
    QMouseEvent ev(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    lw->itemDelegate()->editorEvent(&ev, lw->model(), opt, lw->model()->index(row, 0));
}

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    rpe::TypeBridge::registerTypes<game::Stats, ai::Stats, Stats, Marker>();

    flecs::world world;
    // The scoped ones first, so a "first leaf match" lands on the wrong one.
    const auto aiStats = world.component<ai::Stats>();
    const auto gameStats = world.component<game::Stats>();
    const auto rootStats = world.component<Stats>();

    // ── lookup by name ───────────────────────────────────────────────────────────
    check("\"Stats\" is the unscoped component when there is one",
          rpe::findComponentEntity(world, QStringLiteral("Stats")) == rootStats);
    check("\"game.Stats\" finds game::Stats", rpe::findComponentEntity(world, QStringLiteral("game.Stats")) == gameStats);
    check("\"ai::Stats\" finds ai::Stats", rpe::findComponentEntity(world, QStringLiteral("ai::Stats")) == aiStats);
    check("an unknown name finds nothing", !rpe::findComponentEntity(world, QStringLiteral("Nope")).is_valid());

    // ── the type behind a name ───────────────────────────────────────────────────
    {
        rpe::TypeBridge::registerType<Xform>("LocalXf");
        rpe::TypeBridge::registerType<io::Packet>();
        world.component<Xform>("tf::LocalXf");
        world.component<net::Packet>();
        check("an unscoped alias finds the component inside a scope",
              rpe::TypeBridge::resolveByName("tf.LocalXf") == rttr::type::get<Xform>());

        auto e = world.entity("Net").set<Xform>({ 1.5 }).set<net::Packet>({ 7 });
        rpe::EcsMirror mirror;
        mirror.attach(&world, rpe::EcsMirror::PumpMode::Manual);
        mirror.setInterest(e.id(), QString(), {});
        mirror.pump();
        QStringList comps;
        mirror.pollComponents(comps);
        check("the mirror lists it", comps.contains(QStringLiteral("tf.LocalXf")));
        // net::Packet is 1 byte; io::Packet reads 24 — outside the component.
        check("a namesake bigger than the component is not bound to it", !comps.contains(QStringLiteral("net.Packet")));
        rpe::ComponentListWidget w;
        w.setEntity(&world, e);
        const auto keys = w.dataComponents();
        check("nor in direct mode", keys.size() == 1 && keys.first().first == QStringLiteral("tf.LocalXf"));
        e.destruct();
    }

    // ── mirror: remove by name, pins ─────────────────────────────────────────────
    {
        auto e = world.entity("Both").set<Stats>({ 5 }).set<game::Stats>({ 70 }).set<ai::Stats>({ 0.5 });
        rpe::EcsMirror mirror;
        mirror.attach(&world, rpe::EcsMirror::PumpMode::Manual);
        const auto ch = mirror.channel();

        rpe::MirrorChannel::PinKey pin;
        pin.entity = e.id();
        pin.component = QStringLiteral("Stats");
        pin.path = QStringLiteral("rank");
        ch->setPins({ pin });
        mirror.pump();
        QString got;
        for (const auto& v : ch->pollPinValues())
            got = v.text;
        check("a pin on the unscoped component reads it", got == QStringLiteral("5"));

        ch->queuePinEdit(pin, 9);
        mirror.pump();
        check("a pin edit lands in the unscoped component", e.get<Stats>().rank == 9 && e.get<game::Stats>().hp == 70);

        mirror.removeComponent(e.id(), QStringLiteral("game.Stats"));
        mirror.pump();
        check("remove by full path removes that component", !e.has<game::Stats>());
        check("\u2026and only that one", e.has<Stats>() && e.has<ai::Stats>());

        e.set<game::Stats>({ 71 });
        mirror.removeComponent(e.id(), QStringLiteral("ai::Stats"));
        mirror.pump();
        check("remove takes \"::\" paths too", !e.has<ai::Stats>() && e.has<Stats>() && e.has<game::Stats>());

        mirror.removeComponent(e.id(), QStringLiteral("Stats"));
        mirror.pump();
        check("remove \"Stats\" takes the unscoped one, not every Stats", !e.has<Stats>() && e.has<game::Stats>());

        mirror.removeComponent(e.id(), QStringLiteral("Stats"));
        mirror.pump();
        check("a leaf name still removes the one component it fits", !e.has<game::Stats>());

        e.set<game::Stats>({ 1 }).set<ai::Stats>({ 1.0 });
        mirror.removeComponent(e.id(), QStringLiteral("Stats"));
        mirror.pump();
        check("a leaf name that fits several removes none of them", e.has<game::Stats>() && e.has<ai::Stats>());
        e.destruct();
    }

    // ── direct mode: the list binds each row's own type ──────────────────────────
    {
        auto e = world.entity("Hero").set<game::Stats>({ 77 }).set<ai::Stats>({ 0.25 }).set<Marker>({ 1 });
        rpe::ComponentListWidget w;
        w.setComponentEditingEnabled(true);
        w.setEntity(&world, e);
        const auto typeOf = [&](const QString& key) {
            const rpe::ComponentInfo ci = w.componentInfo(key);
            return ci.rttrType.is_valid() ? QString::fromStdString(ci.rttrType.get_name().to_string()) : QString();
        };
        check("direct list: game.Stats is a game::Stats", typeOf(QStringLiteral("game.Stats")) == QStringLiteral("game::Stats"));
        check("direct list: ai.Stats is an ai::Stats", typeOf(QStringLiteral("ai.Stats")) == QStringLiteral("ai::Stats"));

        auto* lw = w.findChild<QListWidget*>();
        qulonglong removed = 0;
        QObject::connect(&w, &rpe::ComponentListWidget::removeComponentIdRequested, &w, [&](qulonglong id) { removed = id; });
        int first = -1, second = -1;
        for (int i = 0; i < lw->count(); ++i)
        {
            if (lw->item(i)->text() == QStringLiteral("Stats"))
                (first < 0 ? first : second) = i;
        }
        check("both Stats rows are listed", first >= 0 && second >= 0);
        clickTrash(lw, first); // arms this row only
        clickTrash(lw, second);
        check("one Stats row's trash doesn't confirm the other's", removed == 0);
        clickTrash(lw, second);
        check("a second click on the same row removes it", removed != 0);

        // Same-leaf rows can be told apart.
        check("a scoped row says its full path in the tooltip",
              lw->item(first)->toolTip().contains(QStringLiteral("ai.Stats"))
                  && lw->item(second)->toolTip().contains(QStringLiteral("game.Stats")));

        // Keep the exact component across a relisting, not just the same leaf.
        lw->setCurrentRow(second);
        e.set<Stats>({ 3 }); // one more "Stats", sorted before the others
        w.setEntity(&world, e);
        check("relisting keeps the selected component, not its namesake",
              w.currentComponentKey() == QStringLiteral("game.Stats"));

        // An armed trash belongs to the entity it was clicked on.
        removed = 0;
        for (int i = 0; i < lw->count(); ++i)
            if (lw->item(i)->text() == QStringLiteral("Marker"))
                clickTrash(lw, i);
        auto other = world.entity("Other").set<Marker>({ 2 });
        w.setEntity(&world, other);
        clickTrash(lw, 0);
        check("switching entity disarms the trash", removed == 0);
        e.destruct();
        other.destruct();
    }

    // ── direct mode: the required component follows its namespace ────────────────
    {
        auto a = world.entity("GameOne").set<game::Stats>({ 1 });
        auto b = world.entity("AiOne").set<ai::Stats>({ 1.0 });
        rpe::EntityListWidget w;
        w.setWorld(&world);
        auto* lw = w.findChild<QListWidget*>();
        const auto labels = [&] {
            QStringList l;
            for (int i = 0; i < lw->count(); ++i)
                l << lw->item(i)->text();
            l.sort();
            return l;
        };
        w.setRequiredComponent(QStringLiteral("game::Stats"), true);
        check("required game::Stats lists only its entities", labels() == QStringList { QStringLiteral("GameOne") });
        w.setRequiredComponent(QStringLiteral("ai.Stats"), true);
        check("required ai.Stats lists only its entities", labels() == QStringList { QStringLiteral("AiOne") });
        world.entity("Enemy"); // a plain entity used as a tag
        a.add(world.entity("Enemy"));
        w.setRequiredComponent(QStringLiteral("Enemy"), true);
        check("a plain tag entity still works as the filter", labels() == QStringList { QStringLiteral("GameOne") });
        a.destruct();
        b.destruct();
    }

    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
