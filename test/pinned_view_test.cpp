// The pin list's view: the row you're on stays selected when targets come and go,
// the filter shows matches inside closed groups, and a map key with a dot in it is
// one step of the path.
#include "pin_test_util.h"

#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>

#include <rttr/registration.h>

#include <QApplication>
#include <QImage>
#include <QLineEdit>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cstdio>
#include <functional>
#include <map>
#include <string>

struct Engine
{
    double rpm = 100.0;
    double temp = 20.0;
    std::map<std::string, double> limits { { "max.temp", 90.0 } };
};

RTTR_REGISTRATION
{
    rttr::registration::class_<Engine>("Engine")
        .property("rpm", &Engine::rpm)
        .property("temp", &Engine::temp)
        .property("limits", &Engine::limits);
}

static int g_fails = 0;
static void check(const char* n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n);
    if (!ok)
        ++g_fails;
}

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir tmp;
    qputenv("XDG_CONFIG_HOME", tmp.path().toLocal8Bit()); // never the user's settings
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("rpe-test"));
    app.setApplicationName(QStringLiteral("pinned-view"));

    rpe::TypeBridge::registerType<Engine>();

    flecs::world world;
    auto a = world.entity("A").set<Engine>({});
    auto b = world.entity("B").set<Engine>({});
    rpe::EcsMirror mirror;
    mirror.attach(&world, rpe::EcsMirror::PumpMode::Manual);

    rpe::PinnedPropertiesWidget pins;
    pins.setMirror(&mirror);
    pins.resize(500, 400);
    pins.show();
    const auto sync = [&] {
        for (int i = 0; i < 3; ++i)
        {
            mirror.pump();
            pins.pollNow();
            QCoreApplication::processEvents();
        }
    };
    const QString comp = QStringLiteral("Engine");
    pins.pin(a.id(), QStringLiteral("A"), comp, QStringLiteral("rpm"));
    pins.pin(b.id(), QStringLiteral("B"), comp, QStringLiteral("temp"));
    sync();

    auto* tree = pins.findChild<QTreeWidget*>();
    const auto current = [&]() -> QString {
        QTreeWidgetItem* it = tree->currentItem();
        return it && it->isSelected() ? pintest::property(it) + QLatin1Char('@') + QString::number(tree->currentColumn()) : QString();
    };

    // ── selection ────────────────────────────────────────────────────────────────
    tree->setCurrentItem(pintest::row(tree, QStringLiteral("temp")), 1);
    check("a row is selected", current() == QStringLiteral("Engine.temp@1"));
    pins.pin(a.id(), QStringLiteral("A"), comp, QStringLiteral("temp")); // sorts before the selected row
    sync();
    check("still selected after a pin was added", current() == QStringLiteral("Engine.temp@1")
              && tree->currentItem()->parent() && tree->currentItem()->toolTip(0).contains(QStringLiteral("#%1").arg(b.id())));
    pins.unpin(a.id(), comp, QStringLiteral("rpm"));
    sync();
    check("still selected after a pin was removed", current() == QStringLiteral("Engine.temp@1"));
    pins.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
    check("still selected in the other view (in its entity's column)", current() == QStringLiteral("Engine.temp@2"));
    pins.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::ByEntity);
    pins.unpin(b.id(), comp, QStringLiteral("temp"));
    sync();
    check("the selected pin gone: nothing else gets selected", current().isEmpty());

    // ── filter ───────────────────────────────────────────────────────────────────
    pins.pin(b.id(), QStringLiteral("B"), comp, QStringLiteral("rpm"));
    sync();
    QTreeWidgetItem* groupB = tree->topLevelItem(1);
    groupB->setExpanded(false); // the user closes B
    auto* filter = pins.findChild<QLineEdit*>();
    filter->setText(QStringLiteral("rpm"));
    check("a match in a closed group is shown", tree->topLevelItem(0)->isHidden() && !groupB->isHidden() && groupB->isExpanded());
    filter->clear();
    check("clearing the filter closes it again", !tree->topLevelItem(1)->isExpanded() && tree->topLevelItem(0)->isExpanded());

    // ── a key with a dot in it ───────────────────────────────────────────────────
    const QString dotted = QStringLiteral("limits.[max.temp]");
    pins.pin(a.id(), QStringLiteral("A"), comp, dotted);
    sync();
    auto* r = pintest::row(tree, dotted);
    check("a map entry whose key has a dot shows its value", r && r->text(1) == QStringLiteral("90"));

    // ── a style sheet that sizes fonts in pixels ─────────────────────────────────
    app.setStyleSheet(QStringLiteral("* { font-size: 13px; }"));
    static int warnings = 0;
    const auto old = qInstallMessageHandler([](QtMsgType t, const QMessageLogContext&, const QString& m) {
        if (t == QtWarningMsg && m.contains(QStringLiteral("QFont")))
            ++warnings;
    });
    QImage img(pins.size(), QImage::Format_ARGB32_Premultiplied);
    pins.render(&img);
    qInstallMessageHandler(old);
    check("pixel-sized fonts paint without a font warning", warnings == 0);

    mirror.detach();
    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
