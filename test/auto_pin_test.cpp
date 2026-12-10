// The pin list file: a plain text file (one "Component.field" per line) whose
// lines watch the field on EVERY entity having it, through the mirror:
//   • the format: comments, [groups], blank lines, BOM / CRLF, malformed lines;
//   • matching by component name ('*' / '?'), leaf or scoped, and only fields
//     the component really has;
//   • "N lines not found" in the footer, the lines in its tooltip;
//   • the file reloads by itself when saved — also when saved by replacing it,
//     created later or deleted — and the app never writes it;
//   • entities created later, destroyed, created again, losing / regaining the
//     component — the list follows by itself;
//   • rows in file order, entities by name; a field pinned both ways shows once;
//   • editing a value from the file; the "Side by side" view; the filter;
//   • the view and the column split kept in QSettings (the rules are not);
//   • the menus: no unpin for rows from the file, no rule entries in the grid.
#include "pin_test_util.h"
#include <rpe/core/TypeBridge.h>
#include <rpe/core/TypeRenderer.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/EntityComponentBrowser.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>
#include <rpe/gui/PropertyEditor.h>
#include <rpe/gui/PropertyModel.h>
#include <rpe/gui/VariantEditorFactory.h>

#include <rttr/registration.h>

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleOptionViewItem>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>

#include <cstdio>
#include <functional>
#include <string>

struct FlightData
{
    double calibrated_airspeed = 0.0;
    double altitude = 0.0;
    int mode = 0;
};
// The same model in two versions: the version is part of the type name.
struct ExtU_ModelA_V_1_12_T
{
    double flap_deg = 0.0;
};
struct ExtU_ModelA_V_1_13_T
{
    double flap_deg = 0.0;
};
struct Other
{
    int x = 1;
};

RTTR_REGISTRATION
{
    rttr::registration::class_<FlightData>("FlightData")
        .property("calibrated_airspeed", &FlightData::calibrated_airspeed)
        .property("altitude", &FlightData::altitude)
        .property("mode", &FlightData::mode);
    rttr::registration::class_<ExtU_ModelA_V_1_12_T>("ExtU_ModelA_V_1_12_T").property("flap_deg", &ExtU_ModelA_V_1_12_T::flap_deg);
    rttr::registration::class_<ExtU_ModelA_V_1_13_T>("ExtU_ModelA_V_1_13_T").property("flap_deg", &ExtU_ModelA_V_1_13_T::flap_deg);
    rttr::registration::class_<Other>("Other").property("x", &Other::x);
}

static int g_fails = 0;
static void check(const std::string& n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n.c_str());
    if (!ok)
        ++g_fails;
}

static QString shown(double v)
{
    return rpe::TypeRenderer::toDisplayString(rttr::variant(v));
}

using Widget = rpe::PinnedPropertiesWidget;

static bool writeFile(const QString& path, const QByteArray& text)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(text) == text.size();
}

static QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Let the event loop run for a while (file watcher signals, timers).
static bool spinUntil(const std::function<bool()>& cond, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms)
    {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (cond())
            return true;
        QThread::msleep(10);
    }
    return cond();
}

// A world + mirror + watch list + a pin list file in a scratch folder,
// persistence off (the settings tests turn it on).
struct Env
{
    QTemporaryDir dir;
    QString list;
    flecs::world world;
    rpe::EcsMirror mirror;
    Widget w;
    QTreeWidget* tree = nullptr;
    QLabel* footer = nullptr;

    Env()
    {
        list = dir.path() + "/pins.txt";
        w.setSettingsGroup(QString());
        mirror.attach(&world);
        w.setChannel(mirror.channel());
        w.resize(600, 400);
        w.show();
        tree = w.findChild<QTreeWidget*>();
        footer = w.findChild<QLabel*>("pinListFooter");
    }
    ~Env()
    {
        mirror.detach();
    }
    // Write the file and make the widget read it (as saving it in Notepad would).
    void setList(const QByteArray& text)
    {
        writeFile(list, text);
        if (w.pinListFile().isEmpty())
            w.setPinListFile(list);
        else
            w.reloadPinList();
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
    // Pump until `cond` holds (targets are re-resolved every ~250 ms).
    bool waitFor(const std::function<bool()>& cond, int ms = 3000)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms)
        {
            pump();
            if (cond())
                return true;
            QThread::msleep(10);
        }
        return cond();
    }
    // The value shown for an entity's "Component.field" (By entity view).
    QString value(const QString& entityLabel, const QString& prop) const
    {
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
        {
            QTreeWidgetItem* e = tree->topLevelItem(i);
            if (e->text(0) != entityLabel)
                continue;
            QVector<QTreeWidgetItem*> rows;
            pintest::collectRows(e, rows);
            for (QTreeWidgetItem* r : rows)
                if (pintest::property(r) == prop)
                    return r->text(1);
        }
        return QStringLiteral("<no row>");
    }
    QStringList entityGroups() const
    {
        QStringList out;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            out << tree->topLevelItem(i)->text(0);
        return out;
    }
    // "Component.field" rows under one entity, in order.
    QStringList rowsOf(const QString& entityLabel) const
    {
        QStringList out;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
        {
            QTreeWidgetItem* e = tree->topLevelItem(i);
            if (e->text(0) != entityLabel)
                continue;
            QVector<QTreeWidgetItem*> rows;
            pintest::collectRows(e, rows);
            for (QTreeWidgetItem* r : rows)
                out << pintest::property(r);
        }
        return out;
    }
    QString footerText() const
    {
        return footer && footer->isVisibleTo(&w) ? footer->text() : QString();
    }
};

// ── 0. The format ───────────────────────────────────────────────────────────────
static void testParser()
{
    printf("\n-- the pin list format --\n");
    using Rule = rpe::MirrorChannel::AutoPinRule;
    check("'*' spans any text", Rule::matches("ExtU_*_T", "ExtU_ModelA_V_1_12_T"));
    check("'?' is one character", Rule::matches("a?c", "abc") && !Rule::matches("a?c", "ac"));
    check("case doesn't matter", Rule::matches("flightdata", "FlightData"));

    const QString text = QString::fromUtf8("\xEF\xBB\xBF# Pinned properties: one per line.\r\n"
                                           "FlightData.altitude\r\n"
                                           "\r\n"
                                           "[Flight]\r\n"
                                           "  FlightData.calibrated_airspeed   # trailing comment\r\n"
                                           "sim::Gear.gear.[0].load\r\n"
                                           "[ Controls ]\r\n"
                                           "ExtU_*_T.flap_deg\n"
                                           "just_a_word\n"
                                           ".x\n"
                                           "Y.\n"
                                           "# [Not a group]\n");
    const Widget::PinList list = Widget::parsePinList(text);
    check("groups in file order, comments and blanks skipped", list.groups == QStringList({ "Flight", "Controls" }));
    check("one entry per field line", list.entries.size() == 7);
    if (list.entries.size() == 7)
    {
        const auto& e = list.entries;
        check("a BOM and CRLF don't get in the way",
              e[0].valid && e[0].component == "FlightData" && e[0].field == "altitude" && e[0].line == 2 && e[0].group.isEmpty());
        check("a line keeps its group and line number; a trailing comment goes",
              e[1].group == "Flight" && e[1].line == 5 && e[1].text == "FlightData.calibrated_airspeed"
                  && e[1].field == "calibrated_airspeed");
        check("the component is the text before the first '.' (scoped with ::)",
              e[2].component == "sim::Gear" && e[2].field == "gear.[0].load" && e[2].valid);
        check("group titles are trimmed", e[3].group == "Controls" && e[3].component == "ExtU_*_T");
        check("malformed lines are kept, marked invalid", !e[4].valid && !e[5].valid && !e[6].valid && e[4].line == 9);
    }
    check("an empty file: nothing", Widget::parsePinList(QString()).entries.isEmpty());
}

// ── 1. Lines resolve to every entity that has the field ────────────────────────
static void testRules()
{
    printf("\n-- lines --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 1 }).set<ExtU_ModelA_V_1_12_T>({ -2.5 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 2 }).set<ExtU_ModelA_V_1_13_T>({ 1.5 });
    env.world.entity("Truck").set<Other>({});
    rpe::TypeBridge::registerTypes<FlightData, ExtU_ModelA_V_1_12_T, ExtU_ModelA_V_1_13_T, Other>();

    const QByteArray text = "FlightData.calibrated_airspeed\n";
    env.setList(text);
    check("one line → a row on every entity that has it",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == shown(100.0)
                                   && env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(200.0); }));
    check("...entities without the component get none", !env.entityGroups().contains("Truck"));
    check("rows from the file are not hand-made pins", env.w.pins().isEmpty());
    check("isFromPinList / isPinned", env.w.isFromPinList(jet1.id(), "FlightData", "calibrated_airspeed")
                                          && env.w.isPinned(jet2.id(), "FlightData", "calibrated_airspeed"));
    check("pinListPaths (for the grid's tint)", env.w.pinListPaths(jet1.id(), "FlightData") == QSet<QString>({ "calibrated_airspeed" }));
    check("the row's tooltip names the file line", pintest::row(env.tree, "calibrated_airspeed")
                                                       && pintest::row(env.tree, "calibrated_airspeed")->toolTip(0).contains("line 1"));

    env.setList("FlightData.calibrated_airspeed\nFlightData.altitude\nExtU_ModelA_*_T.flap_deg\nFlightData.no_such_field\n");
    check("a component pattern matches both model versions",
          env.waitFor([&] { return env.value("Jet_1", "ExtU_ModelA_V_1_12_T.flap_deg") == shown(-2.5)
                                   && env.value("Jet_2", "ExtU_ModelA_V_1_13_T.flap_deg") == shown(1.5); }));
    check("a field the component doesn't have gives no row",
          !env.rowsOf("Jet_1").join(',').contains("no_such_field") && !env.rowsOf("Jet_2").join(',').contains("no_such_field"));
    check("entities by name, rows in file order",
          env.entityGroups() == QStringList({ "Jet_1", "Jet_2" })
              && env.rowsOf("Jet_1") == QStringList({ "FlightData.calibrated_airspeed", "FlightData.altitude",
                                                       "ExtU_ModelA_V_1_12_T.flap_deg" }));

    // Move altitude first in the file.
    env.setList("FlightData.altitude\nFlightData.calibrated_airspeed\nExtU_ModelA_*_T.flap_deg\n");
    env.pump(2);
    check("reordering the lines reorders the rows",
          env.rowsOf("Jet_1").mid(0, 2) == QStringList({ "FlightData.altitude", "FlightData.calibrated_airspeed" }));

    jet2.get_mut<FlightData>().calibrated_airspeed = 250.0;
    check("values follow the simulation", env.waitFor([&] { return env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(250.0); }));

    // Deleting a line shows at once (before the producer confirms it).
    env.setList("FlightData.altitude\nFlightData.calibrated_airspeed\n");
    check("deleting a line removes its rows at once", !env.rowsOf("Jet_1").join(',').contains("flap_deg"));
    env.pump(3);
    check("...and they stay gone", !env.rowsOf("Jet_2").join(',').contains("flap_deg"));

    // The same line twice.
    env.setList("FlightData.altitude\nFlightData.altitude\n");
    env.pump(3);
    check("the same field twice shows once", env.waitFor([&] { return env.rowsOf("Jet_1") == QStringList({ "FlightData.altitude" }); }));
}

// ── 2. "N lines not found" ──────────────────────────────────────────────────────
static void testNotFound()
{
    printf("\n-- not found --\n");
    {
        Widget w; // no channel: only malformed lines can be told
        w.setSettingsGroup(QString());
        w.show();
        auto* footer = w.findChild<QLabel*>("pinListFooter");
        check("no file: no footer", footer && !footer->isVisibleTo(&w));
        QTemporaryDir dir;
        const QString f = dir.path() + "/pins.txt";
        writeFile(f, "FlightData.altitude\nnot a field line\n");
        w.setPinListFile(f);
        check("without a simulation only malformed lines count",
              w.unmatchedPinListLines().size() == 1 && w.unmatchedPinListLines()[0].line == 2
                  && footer->isVisibleTo(&w) && footer->text() == "1 line not found");
        check("...the tooltip says why", footer->toolTip().contains("Line 2: not a field line") && footer->toolTip().contains("not Component.field"));
        w.setPinListFile(dir.path() + "/missing.txt");
        check("a file that isn't there says so", footer->isVisibleTo(&w) && footer->text() == "Pin list file not found"
                                                     && w.pinListEntries().isEmpty());
        w.setPinListFile(QString());
        check("no file again: no footer", !footer->isVisibleTo(&w));
    }

    Env env;
    env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 1 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.setList("[Flight]\nFlightData.altitude\nFlightDta.altitude\nFlightData.altitud\nFlightData.mode\n");
    check("typos are reported", env.waitFor([&] { return env.footerText() == "2 lines not found"; }));
    check("...with their line numbers and text",
          env.footer->toolTip().contains("Line 3: FlightDta.altitude") && env.footer->toolTip().contains("Line 4: FlightData.altitud")
              && !env.footer->toolTip().contains("Line 2:"));
    const auto lines = env.w.unmatchedPinListLines();
    check("unmatchedPinListLines() gives the same", lines.size() == 2 && lines[0].line == 3 && lines[1].line == 4);
    env.setList("FlightData.altitude\nFlightData.mode\n");
    check("fixed: the footer goes", env.waitFor([&] { return env.footerText().isEmpty(); }));
    // A line that matches nothing yet: found once an entity has it.
    env.setList("FlightData.altitude\nOther.x\n");
    check("a component no entity has yet: not found", env.waitFor([&] { return env.footerText() == "1 line not found"; }));
    rpe::TypeBridge::registerTypes<Other>();
    env.world.entity("Truck").set<Other>({});
    check("...until one has it", env.waitFor([&] { return env.footerText().isEmpty() && env.entityGroups().contains("Truck"); }));
}

// ── 3. Live reload ──────────────────────────────────────────────────────────────
static void testLiveReload()
{
    printf("\n-- live reload --\n");
    Env env;
    env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 1 });
    rpe::TypeBridge::registerTypes<FlightData>();
    int changes = 0;
    QObject::connect(&env.w, &Widget::pinListChanged, &env.w, [&] { ++changes; });

    // Set before the file exists: it shows up when the file is created.
    env.w.setPinListFile(env.list);
    check("the file isn't there yet", env.footerText() == "Pin list file not found");
    writeFile(env.list, "FlightData.altitude\n");
    check("creating the file loads it", env.waitFor([&] { return env.rowsOf("Jet_1") == QStringList({ "FlightData.altitude" }); }));

    // Saved in place (truncate + write).
    writeFile(env.list, "FlightData.altitude\nFlightData.mode\n");
    check("saving the file reloads it",
          env.waitFor([&] { return env.rowsOf("Jet_1") == QStringList({ "FlightData.altitude", "FlightData.mode" }); }));

    // Saved by replacing it: write a temp file and rename it over.
    const QString tmp = env.dir.path() + "/pins.txt.tmp";
    writeFile(tmp, "FlightData.calibrated_airspeed\n");
    QFile::remove(env.list);
    QFile::rename(tmp, env.list);
    check("saving by replacing the file reloads it",
          env.waitFor([&] { return env.rowsOf("Jet_1") == QStringList({ "FlightData.calibrated_airspeed" }); }));
    writeFile(env.list, "FlightData.mode\n");
    check("...and it is still watched after that", env.waitFor([&] { return env.rowsOf("Jet_1") == QStringList({ "FlightData.mode" }); }));

    // Saved with no change: nothing to do.
    const int before = changes;
    writeFile(env.list, "FlightData.mode\n");
    spinUntil([] { return false; }, 400);
    check("saving without a change changes nothing", changes == before);

    QFile::remove(env.list);
    check("deleting the file removes its rows",
          env.waitFor([&] { return env.entityGroups().isEmpty() && env.footerText() == "Pin list file not found"; }));
    writeFile(env.list, "FlightData.altitude\n");
    check("...and they come back with it", env.waitFor([&] { return env.rowsOf("Jet_1") == QStringList({ "FlightData.altitude" }); }));
    check("the app never writes the file", readFile(env.list) == "FlightData.altitude\n");
}

// ── 4. Entities come and go ─────────────────────────────────────────────────────
static void testLifecycle()
{
    printf("\n-- entities come and go --\n");
    Env env;
    env.world.entity("Jet_1").set<FlightData>({ 100.0, 0, 0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.setList("FlightData.calibrated_airspeed\n");
    check("the first entity shows", env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == shown(100.0); }));

    auto late = env.world.entity("Jet_3").set<FlightData>({ 300.0, 0, 0 });
    check("an entity created later shows up by itself",
          env.waitFor([&] { return env.value("Jet_3", "FlightData.calibrated_airspeed") == shown(300.0); }));
    int changed = 0;
    QObject::connect(&env.w, &Widget::pinsChanged, &env.w, [&] { ++changed; });

    late.destruct();
    check("a destroyed entity's rows go", env.waitFor([&] { return !env.entityGroups().contains("Jet_3"); }));
    check("...and pinsChanged says so", changed > 0);

    env.world.entity("Jet_3").set<FlightData>({ 333.0, 0, 0 });
    check("created again (a new id): back in the list",
          env.waitFor([&] { return env.value("Jet_3", "FlightData.calibrated_airspeed") == shown(333.0); }));

    auto jet1 = env.world.lookup("Jet_1");
    jet1.remove<FlightData>();
    check("losing the component removes the rows", env.waitFor([&] { return !env.entityGroups().contains("Jet_1"); }));
    jet1.set<FlightData>({ 111.0, 0, 0 });
    check("getting it back brings them back",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == shown(111.0); }));
    check("entities stay in name order", env.entityGroups() == QStringList({ "Jet_1", "Jet_3" }));

    env.world.prefab("JetPrefab").set<FlightData>({ 1.0, 0, 0 });
    env.pump(30);
    QThread::msleep(300);
    env.pump(3);
    check("prefabs are not watched", !env.entityGroups().contains("JetPrefab"));
}

// ── 5. Hand-made pins and the file together, editing, the menu ─────────────────
static QStringList widgetMenu(Widget& w, QTreeWidget* tree, QTreeWidgetItem* row)
{
    QStringList labels;
    if (!row)
        return labels;
    tree->scrollToItem(row);
    const QPoint pos = tree->visualItemRect(row).center();
    QTimer::singleShot(0, [&labels] {
        if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
        {
            for (QAction* a : m->actions())
                if (!a->isSeparator())
                    labels << a->text();
            m->close();
        }
    });
    QMetaObject::invokeMethod(&w, "_onContextMenu", Qt::DirectConnection, Q_ARG(QPoint, pos));
    return labels;
}

static void testPinsAndEditing()
{
    printf("\n-- pins + the file, editing --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.setList("FlightData.calibrated_airspeed\n");
    env.waitFor([&] { return env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(200.0); });

    env.w.pin(jet1.id(), "Jet_1", "FlightData", "altitude");
    env.pump(2);
    check("a hand-made pin joins its entity's group",
          env.rowsOf("Jet_1") == QStringList({ "FlightData.calibrated_airspeed", "FlightData.altitude" })
              && env.value("Jet_1", "FlightData.altitude") == shown(5000.0));
    check("...and is not from the file", !env.w.isFromPinList(jet1.id(), "FlightData", "altitude"));

    const QStringList fileMenu = widgetMenu(env.w, env.tree, pintest::row(env.tree, "calibrated_airspeed"));
    check("a row from the file offers no Unpin", fileMenu.contains("Copy value") && !fileMenu.contains("Unpin"));
    const QStringList pinMenu = widgetMenu(env.w, env.tree, pintest::row(env.tree, "altitude"));
    check("a hand-made pin offers Unpin", pinMenu.contains("Unpin"));
    check("no rule entries any more", !pinMenu.join(',').contains("auto-pin") && !pinMenu.join(',').contains("Auto-pins"));

    env.w.pin(jet1.id(), "Jet_1", "FlightData", "calibrated_airspeed");
    env.pump(2);
    check("pinned both ways: one row", env.rowsOf("Jet_1").size() == 2 && env.w.pins().size() == 2);
    env.setList("");
    env.pump(3);
    check("without the line the hand-made pin stays",
          env.rowsOf("Jet_1").contains("FlightData.calibrated_airspeed") && !env.entityGroups().contains("Jet_2"));
    env.w.clearPins();
    check("clearPins removes the hand-made pins", env.w.pins().isEmpty() && env.entityGroups().isEmpty());

    // Edit a value from the file through the cell's editor.
    env.setList("FlightData.calibrated_airspeed\n");
    env.waitFor([&] { return env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(200.0); });
    QTreeWidgetItem* row = nullptr;
    for (int i = 0; i < env.tree->topLevelItemCount(); ++i)
        if (env.tree->topLevelItem(i)->text(0) == "Jet_2")
            row = env.tree->topLevelItem(i)->child(0)->child(0);
    auto* d = pintest::delegate(env.tree);
    const QModelIndex idx = pintest::index(env.tree, row);
    QStyleOptionViewItem opt;
    QWidget* ed = row ? d->createEditor(env.tree->viewport(), opt, idx) : nullptr;
    check("a value from the file opens an editor", ed != nullptr);
    if (ed)
    {
        d->setEditorData(ed, idx);
        rpe::varedit::setEditorData(ed, rttr::variant(222.0));
        d->setModelData(ed, env.tree->model(), idx);
        emit d->closeEditor(ed);
        delete ed;
    }
    env.pump(2);
    check("...and the edit reaches that entity only",
          jet2.get<FlightData>().calibrated_airspeed == 222.0 && jet1.get<FlightData>().calibrated_airspeed == 100.0);
}

// ── 6. Side by side, filter, column split ───────────────────────────────────────
static void testViews()
{
    printf("\n-- views --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.setList("FlightData.calibrated_airspeed\nFlightData.altitude\n");
    env.waitFor([&] { return env.value("Jet_2", "FlightData.altitude") == shown(6000.0); });

    env.w.setViewMode(Widget::ViewMode::SideBySide);
    auto* tree = env.tree;
    check("side by side: a value column per entity",
          tree->columnCount() == 3 && tree->headerItem()->text(1) == "Jet_1" && tree->headerItem()->text(2) == "Jet_2");
    const auto rows = pintest::rows(tree);
    check("...one row per field", rows.size() == 2 && pintest::property(rows[0]) == "FlightData.calibrated_airspeed");
    check("...values in their entity's column",
          rows.size() == 2 && rows[0]->text(1) == shown(100.0) && rows[0]->text(2) == shown(200.0)
              && rows[1]->text(2) == shown(6000.0));
    jet1.get_mut<FlightData>().altitude = 5100.0;
    check("...and live", env.waitFor([&] { return pintest::rows(tree).value(1) && pintest::rows(tree)[1]->text(1) == shown(5100.0); }));

    {
        QTreeWidgetItem* r = pintest::rows(tree)[0];
        auto* d = pintest::delegate(tree);
        const QModelIndex idx = pintest::index(tree, r, 2);
        QStyleOptionViewItem opt;
        QWidget* ed = d->createEditor(tree->viewport(), opt, idx);
        if (ed)
        {
            d->setEditorData(ed, idx);
            rpe::varedit::setEditorData(ed, rttr::variant(250.0));
            d->setModelData(ed, tree->model(), idx);
            emit d->closeEditor(ed);
            delete ed;
        }
        env.pump(2);
        check("...editing a column edits that entity", ed && jet2.get<FlightData>().calibrated_airspeed == 250.0);
    }
    auto* combo = env.w.findChild<QComboBox*>("pinViewMode");
    check("the view box follows setViewMode", combo && combo->currentIndex() == 1);
    combo->setCurrentIndex(0);
    check("...and sets it", env.w.viewMode() == Widget::ViewMode::ByEntity && tree->columnCount() == 2);

    auto* filter = env.w.findChild<QLineEdit*>("pinFilter");
    filter->setText("altitude");
    int visible = 0;
    for (QTreeWidgetItem* r : pintest::rows(tree))
        visible += r->isHidden() ? 0 : 1;
    check("the filter keeps matching rows", visible == 2);
    filter->setText("Jet_2");
    visible = 0;
    for (QTreeWidgetItem* r : pintest::rows(tree))
        visible += r->isHidden() ? 0 : 1;
    check("...an entity name shows that entity's rows", visible == 2 && tree->topLevelItem(0)->isHidden());
    filter->setText("line");
    visible = 0;
    for (QTreeWidgetItem* r : pintest::rows(tree))
        visible += r->isHidden() ? 0 : 1;
    check("...the 'from the pin list file' note isn't matched", visible == 0);
    filter->clear();

    env.w.resize(800, 400);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    const double share1 = double(tree->header()->sectionSize(0)) / tree->viewport()->width();
    env.w.resize(400, 400);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    const double share2 = double(tree->header()->sectionSize(0)) / tree->viewport()->width();
    check("the Property column keeps its share of the width", std::abs(share1 - 0.55) < 0.03 && std::abs(share2 - 0.55) < 0.03);
    tree->header()->resizeSection(0, int(tree->viewport()->width() * 0.3));
    env.w.resize(700, 400);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    const double share3 = double(tree->header()->sectionSize(0)) / tree->viewport()->width();
    check("...dragging the divider sets a new share", std::abs(share3 - 0.3) < 0.03);
    env.w.resize(120, 400);
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    check("...never narrower than its minimum", tree->header()->sectionSize(0) >= 80);
}

// ── 7. Kept across runs: the view, not the list ─────────────────────────────────
static void testPersistence()
{
    printf("\n-- persistence --\n");
    QTemporaryDir dir;
    const QString list = dir.path() + "/pins.txt";
    writeFile(list, "FlightData.altitude\n");
    {
        Widget a; // default group: persisted
        a.setPinListFile(list);
        a.setViewMode(Widget::ViewMode::SideBySide);
    } // destroyed = the app closing
    {
        QSettings s;
        check("the view is saved under rpe/PinnedProperties", s.value("rpe/PinnedProperties/viewMode").toString() == "sideBySide");
        check("...the lines are not (the file is the list)", !s.contains("rpe/PinnedProperties/autoPins/size")
                                                                  && !s.contains("rpe/PinnedProperties/autoPinsSaved"));
        check("...and nothing else", s.childGroups() == QStringList({ "rpe" }) && s.childKeys().isEmpty());
    }
    {
        Widget b; // the app started again
        check("the view comes back", b.viewMode() == Widget::ViewMode::SideBySide);
        check("the file is the host's to give", b.pinListFile().isEmpty() && b.pinListEntries().isEmpty());
    }
    check("the file was not written", readFile(list) == "FlightData.altitude\n");
    QSettings().remove("rpe");
    {
        Widget f;
        f.setSettingsGroup(QString());
        f.setViewMode(Widget::ViewMode::SideBySide);
    }
    {
        Widget g;
        check("setSettingsGroup(\"\") keeps nothing", g.viewMode() == Widget::ViewMode::ByEntity);
        g.setSettingsGroup("myApp/watch");
        g.setViewMode(Widget::ViewMode::SideBySide);
    }
    {
        Widget h;
        h.setSettingsGroup("myApp/watch");
        check("a group of the host's choosing",
              h.viewMode() == Widget::ViewMode::SideBySide && QSettings().contains("myApp/watch/viewMode"));
    }
    QSettings().remove("myApp");
    QSettings().remove("rpe");

    {
        Widget a;
        a.setSettingsGroup(QString());
        a.setViewMode(Widget::ViewMode::SideBySide);
        const QByteArray state = a.saveState();
        Widget b;
        b.setSettingsGroup(QString());
        check("saveState / restoreState", b.restoreState(state) && b.viewMode() == Widget::ViewMode::SideBySide);
        check("restoreState refuses garbage", !b.restoreState("not json"));
    }
}

// ── 7b. Where it's kept: the host's file, or one of its own ─────────────────────
static void testSettingsStores(const QString& scratch)
{
    printf("\n-- settings stores --\n");
    const QString hostIni = scratch + "/host.ini";
    {
        QSettings host(hostIni, QSettings::IniFormat);
        host.setValue("MainWindow/state", "host-bytes");
    }
    {
        Widget a;
        a.setSettingsFile(hostIni);
        check("settingsLocation() is the host's file", a.settingsLocation() == hostIni);
        a.setViewMode(Widget::ViewMode::SideBySide);
    }
    {
        QSettings host(hostIni, QSettings::IniFormat);
        check("written into the host's file, under rpe/PinnedProperties",
              host.value("rpe/PinnedProperties/viewMode").toString() == "sideBySide");
        check("...the host's own keys untouched", host.value("MainWindow/state").toString() == "host-bytes");
        check("...and not into the default store", !QSettings().contains("rpe/PinnedProperties/viewMode"));
    }
    {
        Widget b;
        check("not given the file: not loaded from it", b.viewMode() == Widget::ViewMode::ByEntity);
        b.setSettingsFile(hostIni);
        check("given the file: the view comes back", b.viewMode() == Widget::ViewMode::SideBySide);
    }

    const QString org = QCoreApplication::organizationName();
    QCoreApplication::setOrganizationName(QString());
    QString location;
    {
        Widget c;
        location = c.settingsLocation();
        const QString expected =
            QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("rpe-pinned-properties.ini");
#ifdef Q_OS_WIN
        const bool scratchPlace = true; // test mode: never the application's real folder
#else
        const bool scratchPlace = location.startsWith(scratch);
#endif
        check("no organization name: an INI file of its own", location == expected && scratchPlace);
        c.setViewMode(Widget::ViewMode::SideBySide);
    }
    check("...the file was written", QFile::exists(location));
    {
        Widget d;
        check("...and read back next run", d.viewMode() == Widget::ViewMode::SideBySide);
        QCoreApplication::setOrganizationName(org);
        d.setViewMode(Widget::ViewMode::ByEntity);
    }
    check("...saves stay in the store it loaded from",
          QSettings(location, QSettings::IniFormat).value("rpe/PinnedProperties/viewMode").toString() == "byEntity"
              && !QSettings().contains("rpe/PinnedProperties/viewMode"));
    QCoreApplication::setOrganizationName(org);
    QFile::remove(location);
    QSettings().remove("rpe");
}

// ── 8. From the property grid ───────────────────────────────────────────────────
static void testGridMenu()
{
    printf("\n-- grid menu --\n");
    flecs::world world;
    rpe::TypeBridge::registerTypes<FlightData>();
    auto jet1 = world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 0 });
    QTemporaryDir dir;
    const QString list = dir.path() + "/pins.txt";
    writeFile(list, "FlightData.calibrated_airspeed\n");

    rpe::EcsMirror mirror;
    mirror.attach(&world);
    rpe::EntityComponentBrowser browser;
    Widget pins;
    pins.setSettingsGroup(QString());
    pins.setPinListFile(list);
    browser.setMirror(&mirror);
    browser.setPinnedPropertiesWidget(&pins);
    browser.resize(800, 700);
    browser.show();
    const auto pump = [&](int n) {
        for (int i = 0; i < n; ++i)
        {
            world.progress(0.016f);
            QCoreApplication::processEvents();
            QThread::msleep(3);
        }
    };
    browser.selectEntity(jet1);
    pump(30);
    auto* comps = browser.componentList()->findChild<QListWidget*>();
    if (comps && comps->count())
        comps->setCurrentRow(0);
    pump(40);
    QThread::msleep(300);
    pump(5);

    auto* ed = browser.propertyEditor();
    auto* view = ed->view();
    const auto indexOf = [&](const QString& path) {
        QModelIndex found;
        std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
            for (int r = 0; r < view->model()->rowCount(parent) && !found.isValid(); ++r)
            {
                const QModelIndex i = view->model()->index(r, 0, parent);
                if (i.data(rpe::PropertyPathRole).toString() == path)
                    found = i;
                walk(i);
            }
        };
        walk({});
        return found;
    };
    const auto menuFor = [&](const QString& path, const QString& choose) {
        QStringList labels;
        const QModelIndex idx = indexOf(path);
        if (!idx.isValid())
            return labels;
        view->scrollTo(idx);
        const QPoint pos = view->visualRect(idx).center();
        QTimer::singleShot(0, [&labels, choose] {
            if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
            {
                for (QAction* a : m->actions())
                    labels << a->text();
                for (QAction* a : m->actions())
                    if (a->text() == choose)
                        a->trigger();
                m->close();
            }
        });
        QMetaObject::invokeMethod(ed, "_onContextMenu", Qt::DirectConnection, Q_ARG(QPoint, pos));
        return labels;
    };

    check("both entities watched from the file", pintest::rows(pins.findChild<QTreeWidget*>()).size() == 2);
    const QStringList inFile = menuFor("calibrated_airspeed", QString());
    check("a field from the file: no pin, unpin or rule entries in the grid",
          !inFile.isEmpty() && !inFile.contains("Pin to watch list") && !inFile.contains("Unpin from watch list")
              && !inFile.join(',').contains("auto-pin"));
    const QStringList first = menuFor("altitude", "Pin to watch list");
    check("another field: Pin, and no 'Pin on every entity'",
          first.contains("Pin to watch list") && !first.contains("Pin on every entity (auto-pin)"));
    pump(5);
    check("...which pins it on this entity", pins.pins().size() == 1 && pins.isPinned(jet1.id(), "FlightData", "altitude"));
    const QStringList second = menuFor("altitude", "Unpin from watch list");
    check("...and then offers Unpin", second.contains("Unpin from watch list"));
    pump(5);
    check("...which unpins it", pins.pins().isEmpty());
    mirror.detach();
}

// ── 9. Many entities ────────────────────────────────────────────────────────────
static void testMany()
{
    printf("\n-- many entities --\n");
    Env env;
    rpe::TypeBridge::registerTypes<FlightData>();
    for (int i = 0; i < 300; ++i)
        env.world.entity().set<FlightData>({ double(i), 0, 0 });
    env.setList("FlightData.calibrated_airspeed\n");
    check("300 entities → 300 rows", env.waitFor([&] { return pintest::rows(env.tree).size() == 300; }, 4000));
    QElapsedTimer t;
    t.start();
    for (int i = 0; i < 60; ++i)
        env.world.progress(0.016f);
    const double ms = t.nsecsElapsed() / 1e6 / 60;
    printf("   (%.3f ms per frame with 300 watched rows)\n", ms);
    check("a frame stays cheap", ms < 20.0);
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    // The settings live in a scratch place, never the user's.
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QCoreApplication::setOrganizationName("rpe-test");
    QCoreApplication::setApplicationName("auto_pin_test");
    QSettings().clear();
    // The widget's own INI (no organization name) goes under the config folder:
    // the scratch folder on Linux, Qt's test folder on Windows (where the config
    // folder can't be moved by an environment variable).
    qputenv("XDG_CONFIG_HOME", dir.path().toLocal8Bit());
#ifdef Q_OS_WIN
    QStandardPaths::setTestModeEnabled(true);
#endif

    testParser();
    testRules();
    testNotFound();
    testLiveReload();
    testLifecycle();
    testPinsAndEditing();
    testViews();
    testPersistence();
    testSettingsStores(dir.path());
    testGridMenu();
    testMany();

    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
