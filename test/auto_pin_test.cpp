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
#include <rpe/core/EditorHints.h>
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
#include <QClipboard>
#include <QDir>
#include <QDoubleSpinBox>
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

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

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
// A panel of switches: numbers offered as a list (combo=…), an array of them.
enum class Fault
{
    None = 0,
    Left = 1,
    Right = 2,
};
struct Panel
{
    bool sw = false;
    int mode = 0;
    double level = 0.0;
    float gain = 0.1f;
    Fault fault = Fault::None;
    std::vector<int> flags{ 0, 0, 0 };
};

// With RTTR hints: a label and a range.
struct Engine
{
    double n1 = 0.0;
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
    rttr::registration::enumeration<Fault>("Fault")(rttr::value("None", Fault::None), rttr::value("Left", Fault::Left),
                                                    rttr::value("Right", Fault::Right));
    rttr::registration::class_<Panel>("Panel")
        .property("sw", &Panel::sw)
        .property("mode", &Panel::mode)
        .property("level", &Panel::level)
        .property("gain", &Panel::gain)
        .property("fault", &Panel::fault)
        .property("flags", &Panel::flags);
    rttr::registration::class_<Engine>("Engine").property("n1", &Engine::n1)(
        rttr::metadata(rpe::hint::Label, "Fan speed"), rttr::metadata(rpe::hint::Min, 0.0), rttr::metadata(rpe::hint::Max, 100.0));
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
    void filter(const QString& text)
    {
        w.findChild<QLineEdit*>()->setText(text);
        QCoreApplication::processEvents();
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
    check("one line \u2192 a row on every entity that has it",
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
                  && footer->isVisibleTo(&w) && footer->text() == "1 malformed line" && !footer->property("rpeDim").toBool());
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
    check("...dimmed (lines no entity has now: not a fault)", env.footer->property("rpeDim").toBool());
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
// ── 0b. Display name, min / max ─────────────────────────────────────────────────
static void testParserColumns()
{
    printf("\n-- names and limits in the file --\n");
    const auto list = Widget::parsePinList("A.b | Name | min=0 max=10\n"
                                           "A.c | Engine #1 | min = -0,5  max=2,5 step=0.1 decimals=3 # a note\n"
                                           "A.d | x | min=5 max=1\n"
                                           "A.e | x | foo=1\n"
                                           "A.f | x | min=abc\n"
                                           "A.g | x | | y\n"
                                           "A.h |  | max=3\n"
                                           "A b.c\n"
                                           "A.i # just a comment after it\n"
                                           "A.j|Gear #2|\n");
    const auto& e = list.entries;
    check("ten lines", e.size() == 10);
    if (e.size() != 10)
        return;
    check("a name and a range", e[0].valid && e[0].name == "Name" && e[0].min == 0.0 && e[0].max == 10.0 && !e[0].step);
    check("\"#1\" in a name is not a comment; spaces around '=', a decimal comma",
          e[1].valid && e[1].name == "Engine #1" && e[1].min == -0.5 && e[1].max == 2.5 && e[1].step == 0.1
              && e[1].decimals == 3);
    check("min above max is an error", !e[2].valid && e[2].error.contains("min is above max"));
    check("an unknown option is an error", !e[3].valid && e[3].error.contains("foo"));
    check("a number that isn't one is an error", !e[4].valid && e[4].error.contains("min=abc"));
    check("too many columns is an error", !e[5].valid);
    check("an empty name: the field's own", e[6].valid && e[6].name.isEmpty() && e[6].max == 3.0 && !e[6].min);
    check("a space in Component.field is an error", !e[7].valid && e[7].error == "not Component.field");
    check("a comment after a line", e[8].valid && e[8].field == "i" && e[8].name.isEmpty());
    check("an empty limits column is fine", e[9].valid && e[9].name == "Gear #2");
    check("the line for a field", Widget::pinListLine("sim::Gear", "gear.[0].load") == "Gear.gear.[0].load");
}

// ── 1a. "@ Component" blocks, options without a name, combo, name[0] ───────────
static void testParserBlocks()
{
    printf("\n-- the pin list format: blocks, combo --\n");
    const auto list = Widget::parsePinList("A.before\n"
                                           "@ ExtU_*_T   # every line below is a field\n"
                                           "[Inputs]\n"
                                           "flap_deg\n"
                                           "gear.load | min=0 max=1\n"
                                           "sw | combo=0, 1\n"
                                           "mode | Mode | combo=1,2,3 precision=2\n"
                                           "flags[2] | Third | combo=0,1\n"
                                           "ExtU_ModelA_V_1_12_T.flap_deg | Pasted\n"
                                           "[Other]\n"
                                           "x | Gear=down now\n"
                                           "a | combo=\n"
                                           "b | combo=0,x\n"
                                           "c | combo=0,5 min=-0,5\n"
                                           "d | a=1 b=2 | max=1\n"
                                           "e | wrong=1\n"
                                           "@\n"
                                           "B.after[0][1]\n"
                                           "@ two words\n"
                                           "lost\n"
                                           "@ *\n"
                                           "gear.load\n");
    const auto& e = list.entries;
    check("seventeen lines", e.size() == 17);
    if (e.size() != 17)
        return;
    check("before any '@': Component.field", e[0].valid && e[0].component == "A" && e[0].field == "before");
    check("'@' gives the lines its component, across [Title]s",
          e[1].valid && e[1].component == "ExtU_*_T" && e[1].field == "flap_deg" && e[1].group == "Inputs"
              && list.groups.contains("Inputs") && e[10].component == "ExtU_*_T" && e[10].group == "Other");
    check("...a dotted line is a nested field there", e[2].valid && e[2].component == "ExtU_*_T" && e[2].field == "gear.load");
    check("options without a name", e[2].name.isEmpty() && e[2].min == 0.0 && e[2].max == 1.0);
    check("combo values, spaces after the comma",
          e[3].valid && e[3].name.isEmpty() && e[3].combo == QVector<double>({ 0.0, 1.0 }));
    check("a name, a combo and precision= (= decimals=)",
          e[4].valid && e[4].name == "Mode" && e[4].combo == QVector<double>({ 1.0, 2.0, 3.0 }) && e[4].decimals == 2);
    check("name[2] reads as name.[2]", e[5].valid && e[5].field == "flags.[2]" && e[5].name == "Third");
    check("a pasted Component.field that matches the '@' keeps its component",
          e[6].valid && e[6].component == "ExtU_ModelA_V_1_12_T" && e[6].field == "flap_deg" && e[6].name == "Pasted");
    check("a second column that isn't all key=value is a name", e[7].valid && e[7].field == "x" && e[7].name == "Gear=down now");
    check("an empty combo is an error", !e[8].valid && e[8].error.contains("combo needs values") && e[8].combo.isEmpty());
    check("a combo value that isn't a number is an error", !e[9].valid && e[9].error.contains("\"x\""));
    check("combo: the comma separates (0,5 is two values); min keeps its decimal comma",
          e[10].valid && e[10].combo == QVector<double>({ 0.0, 5.0 }) && e[10].min == -0.5);
    check("with three columns the second is always the name", e[11].valid && e[11].name == "a=1 b=2" && e[11].max == 1.0);
    check("an unknown option in the second column is reported", !e[12].valid && e[12].error.contains("wrong"));
    check("a bare '@' ends the block; [0][1] reads as .[0].[1]",
          e[13].valid && e[13].component == "B" && e[13].field == "after.[0].[1]");
    check("a malformed '@' is reported", !e[14].valid && e[14].error.contains("@ Component"));
    check("...and its lines don't take the last one", !e[15].valid && e[15].error == "not Component.field");
    check("'@ *': every line is a field, also a dotted one",
          e[16].valid && e[16].component == "*" && e[16].field == "gear.load");
    check("a combo isn't kept on a line with an error", e[9].combo.isEmpty());
    // One "@" line covers a model update: the wildcard takes both versions.
    check("an old file still reads the same", Widget::parsePinList("A.b | Name\n").entries.value(0).name == "Name");
}

// ── 1c. What tools/toml2pins writes reads without an error ───────────────────────
static void testConverterOutput()
{
    printf("\n-- toml2pins output --\n");
    const QByteArray text = readFile(QStringLiteral(RPE_SOURCE_DIR "/tools/toml2pins/test/sample_expected.txt"));
    check("the converter's sample output is there", !text.isEmpty());
    const auto list = Widget::parsePinList(QString::fromUtf8(text));
    const auto& e = list.entries;
    check("every line reads", e.size() == 13 && std::all_of(e.cbegin(), e.cend(), [](const auto& x) { return x.valid; }));
    if (e.size() != 13)
        return;
    check("its groups", list.groups == QStringList({ "Panel Inputs", "Panel Failures" }));
    check("the '@' component on every line",
          std::all_of(e.cbegin(), e.cend(), [](const auto& x) { return x.component == "ExtU_ModelA_*_T"; }));
    check("a combo without a name", e[0].field == "master_switch" && e[0].name.isEmpty() && e[0].combo == QVector<double>({ 0, 1 }));
    check("limits without a name, precision",
          e[1].min == -10000.0 && e[1].max == 10000.0 && e[1].step == 0.1 && e[1].decimals == 1);
    check("a name and limits", e[7].field == "friction_pct" && e[7].name == "Friction" && e[7].max == 1.0);
    check("the whole array, then its elements",
          e[8].field == "enabledFlags" && e[9].field == "enabledFlags.[0]" && e[9].name == "hinge_enabled"
              && e[12].field == "enabledFlags.[3]" && e[12].combo == QVector<double>({ 1, 2, 3 }));
}

// ── 1b. A component whose name changed with the model version ──────────────────
static void testSimilarNames()
{
    printf("\n-- similar names (model versions) --\n");
    Env env;
    env.world.entity("Jet_1").set<ExtU_ModelA_V_1_12_T>({ -2.5 });
    env.world.entity("Jet_2").set<ExtU_ModelA_V_1_13_T>({ 1.5 });
    env.world.entity("Truck").set<Other>({});
    rpe::TypeBridge::registerTypes<ExtU_ModelA_V_1_12_T, ExtU_ModelA_V_1_13_T, Other>();

    env.setList("ExtU_ModelA_V_1_12_T.flap_deg\n");
    check("the version in the file, and the other version too",
          env.waitFor([&] {
              return env.value("Jet_1", "ExtU_ModelA_V_1_12_T.flap_deg") == shown(-2.5)
                  && env.value("Jet_2", "ExtU_ModelA_V_1_13_T.flap_deg") == shown(1.5);
          }));
    env.setList("ExtU_ModelA_V_2_0_T.flap_deg\n");
    check("a version no entity has: the closest on each",
          env.waitFor([&] { return env.entityGroups() == QStringList({ "Jet_1", "Jet_2" }); }) && env.footerText().isEmpty());
    env.setList("ExtU_ModelA_V_1_12_T.no_such_field\nOthr.x\n");
    check("only a field the component has; a one-word name needs the exact name",
          env.waitFor([&] { return env.footerText() == "2 lines not found"; }) && env.entityGroups().isEmpty());
}

// ── 3b. Groups, names, limits ───────────────────────────────────────────────────
static QStringList childTexts(QTreeWidgetItem* parent, QTreeWidget* tree)
{
    QStringList out;
    const int n = parent ? parent->childCount() : tree->topLevelItemCount();
    for (int i = 0; i < n; ++i)
        out << (parent ? parent->child(i) : tree->topLevelItem(i))->text(0);
    return out;
}

static QTreeWidgetItem* entityItem(QTreeWidget* tree, const QString& label)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        if (tree->topLevelItem(i)->text(0) == label)
            return tree->topLevelItem(i);
    return nullptr;
}

static QTreeWidgetItem* rowUnder(QTreeWidgetItem* entity, const QString& prop)
{
    if (!entity)
        return nullptr;
    QVector<QTreeWidgetItem*> rows;
    pintest::collectRows(entity, rows);
    for (QTreeWidgetItem* r : rows)
        if (pintest::property(r) == prop)
            return r;
    return nullptr;
}

static void testGroupsNamesLimits()
{
    printf("\n-- groups, names, limits --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 1 }).set<Engine>({ 50.0 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 2 }).set<Engine>({ 120.0 });
    rpe::TypeBridge::registerTypes<FlightData, Engine>();
    env.setList("FlightData.altitude\n"
                "[Flight]\n"
                "FlightData.calibrated_airspeed | Airspeed | min=0 max=150\n"
                "[Engine]\n"
                "Engine.n1\n");
    env.waitFor([&] { return env.value("Jet_2", "Engine.n1") == shown(120.0); });
    env.w.pin(jet1.id(), "Jet_1", "FlightData", "mode");
    env.pump(3);

    QTreeWidgetItem* j1 = entityItem(env.tree, "Jet_1");
    check("By entity: no group first, then the file's groups, Session last",
          j1 && childTexts(j1, env.tree) == QStringList({ "altitude", "Flight", "Engine", "Session" }));
    QTreeWidgetItem* speed = rowUnder(j1, "FlightData.calibrated_airspeed");
    check("the file's name is shown", speed && speed->text(0) == "Airspeed");
    check("...the field in its tooltip, with the line",
          speed && speed->toolTip(0).contains("FlightData.calibrated_airspeed") && speed->toolTip(0).contains("line 3"));
    QTreeWidgetItem* n1 = rowUnder(j1, "Engine.n1");
    check("no name in the file: the RTTR label", n1 && n1->text(0) == "Fan speed");
    check("filtering by the name", [&] {
        env.filter("airsp");
        const bool ok = speed && !speed->isHidden() && n1 && n1->isHidden();
        env.filter(QString());
        return ok;
    }());

    // Out of range: red (the file's range, else the RTTR one).
    QTreeWidgetItem* j2 = entityItem(env.tree, "Jet_2");
    QTreeWidgetItem* speed2 = rowUnder(j2, "FlightData.calibrated_airspeed");
    QTreeWidgetItem* n12 = rowUnder(j2, "Engine.n1");
    const QColor red(0xE5, 0x48, 0x4D);
    check("above the file's max: red", speed2 && speed2->foreground(1).color() == red
                                           && speed2->toolTip(1).startsWith(QStringLiteral("Out of range (0 \u2026 150)")));
    check("in range: not red", speed && speed->foreground(1).style() == Qt::NoBrush);
    check("above the RTTR max: red", n12 && n12->foreground(1).color() == red);

    // The editor gets the limits.
    auto* d = pintest::delegate(env.tree);
    QStyleOptionViewItem opt;
    std::unique_ptr<QWidget> ed(d->createEditor(env.tree->viewport(), opt, pintest::index(env.tree, speed)));
    auto* sb = qobject_cast<QDoubleSpinBox*>(ed.get());
    check("the editor keeps to the file's range", sb && sb->minimum() == 0.0 && sb->maximum() == 150.0);
    std::unique_ptr<QWidget> ed2(d->createEditor(env.tree->viewport(), opt, pintest::index(env.tree, n1)));
    auto* sb2 = qobject_cast<QDoubleSpinBox*>(ed2.get());
    check("...or the RTTR one", sb2 && sb2->minimum() == 0.0 && sb2->maximum() == 100.0);
    for (QWidget* e : { ed.get(), ed2.get() })
        if (e)
            emit d->closeEditor(e); // the view waits for an open editor to close
    ed.reset();
    ed2.reset();

    // A wider range in the file: not red any more. (Changed in the file rather than
    // in the world: shown at once, no simulation step needed.)
    env.setList("FlightData.altitude\n"
                "[Flight]\n"
                "FlightData.calibrated_airspeed | Airspeed | min=0 max=250\n"
                "[Engine]\n"
                "Engine.n1\n");
    check("in the range now: not red any more", env.waitFor([&] {
        QTreeWidgetItem* r = rowUnder(entityItem(env.tree, "Jet_2"), "FlightData.calibrated_airspeed");
        return r && r->foreground(1).style() == Qt::NoBrush && r->toolTip(1).isEmpty();
    }));

    // Side by side: the same groups, one row per line.
    env.w.setViewMode(Widget::ViewMode::SideBySide);
    check("Side by side: the same groups",
          childTexts(nullptr, env.tree) == QStringList({ "altitude", "Flight", "Engine", "Session" }));
    env.w.setViewMode(Widget::ViewMode::ByEntity);

    // A name changed in the file: shown at once.
    env.setList("[Flight]\nFlightData.calibrated_airspeed | Speed\n");
    check("renaming in the file renames the row",
          env.waitFor([&] {
              QTreeWidgetItem* r = rowUnder(entityItem(env.tree, "Jet_1"), "FlightData.calibrated_airspeed");
              return r && r->text(0) == "Speed";
          }));
    env.setList("FlightData.altitude | Alt | min=7 max=3\n");
    env.pump(3);
    check("a malformed line: its error in the footer's tooltip",
          env.footerText() == "1 malformed line" && env.footer->toolTip().contains("min is above max"));
}

// ── 3c. "@" blocks and combo=… on live entities ─────────────────────────────────
static void testBlocksAndCombo()
{
    printf("\n-- blocks and combo, live --\n");
    Env env;
    env.world.entity("Jet_1").set<ExtU_ModelA_V_1_12_T>({ -2.5 });
    env.world.entity("Jet_2").set<ExtU_ModelA_V_1_13_T>({ 1.5 });
    auto panel = env.world.entity("Panel_1").set<Panel>({});
    rpe::TypeBridge::registerTypes<ExtU_ModelA_V_1_12_T, ExtU_ModelA_V_1_13_T, Panel>();
    env.setList("@ ExtU_ModelA_*_T\n"
                "flap_deg | Flaps\n"
                "@ Pan*\n"
                "[Switches]\n"
                "sw    | combo=0,1\n"
                "mode  | Mode | combo=1,2,3\n"
                "fault | combo=0,1\n"
                "level | combo=0.5,1\n"
                "gain  | combo=0.1,0.2\n"
                "flags[1] | Second | combo=0,1\n");
    check("one '@ \u2026_*_T' line: both model versions",
          env.waitFor([&] {
              return env.value("Jet_1", "ExtU_ModelA_V_1_12_T.flap_deg") == shown(-2.5)
                  && env.value("Jet_2", "ExtU_ModelA_V_1_13_T.flap_deg") == shown(1.5)
                  && env.value("Panel_1", "Panel.flags.[1]") == "0";
          }) && env.footerText().isEmpty());
    QTreeWidgetItem* p1 = entityItem(env.tree, "Panel_1");
    QTreeWidgetItem* mode = rowUnder(p1, "Panel.mode");
    const QColor red(0xE5, 0x48, 0x4D);
    check("a value not in the combo: red, with the values",
          mode && mode->foreground(1).color() == red && mode->toolTip(1).startsWith("Not one of 1, 2, 3"));
    QTreeWidgetItem* sw = rowUnder(p1, "Panel.sw");
    check("a value in the combo: not red", sw && sw->foreground(1).style() == Qt::NoBrush);
    QTreeWidgetItem* second = rowUnder(p1, "Panel.flags.[1]");
    check("name[1] in the file: the element's row, with its name", second && second->text(0) == "Second");

    auto* d = pintest::delegate(env.tree);
    QStyleOptionViewItem opt;
    // Choose a value in a row's combo; returns the items it offered.
    const auto choose = [&](QTreeWidgetItem* row, int item, int* openedAt = nullptr) {
        QStringList items;
        if (!row)
            return items;
        const QModelIndex idx = pintest::index(env.tree, row);
        QWidget* ed = d->createEditor(env.tree->viewport(), opt, idx);
        auto* box = qobject_cast<QComboBox*>(ed);
        if (box)
        {
            for (int i = 0; i < box->count(); ++i)
                items << box->itemText(i);
            d->setEditorData(box, idx);
            if (openedAt)
                *openedAt = box->currentIndex();
            box->setCurrentIndex(item);
            d->setModelData(box, env.tree->model(), idx);
        }
        if (ed)
        {
            emit d->closeEditor(ed);
            delete ed;
        }
        env.pump(3);
        return items;
    };
    int opened = 99;
    check("the editor is a list of the values", choose(mode, 1, &opened) == QStringList({ "1", "2", "3" }));
    check("...none chosen when the value isn't one of them", opened == -1);
    check("...choosing one writes it", panel.get<Panel>().mode == 2);
    check("...and it isn't red any more", env.waitFor([&] {
        QTreeWidgetItem* r = rowUnder(entityItem(env.tree, "Panel_1"), "Panel.mode");
        return r && r->foreground(1).style() == Qt::NoBrush;
    }));
    const QStringList swItems = choose(rowUnder(entityItem(env.tree, "Panel_1"), "Panel.sw"), 1, &opened);
    check("a bool: 0/1 is false/true, opened at false", opened == 0 && panel.get<Panel>().sw);
    check("...listed as the cell shows it", swItems == QStringList({ rpe::TypeRenderer::toDisplayString(false), rpe::TypeRenderer::toDisplayString(true) }));
    const QStringList faultItems = choose(rowUnder(entityItem(env.tree, "Panel_1"), "Panel.fault"), 1);
    check("an enum: its number", panel.get<Panel>().fault == Fault::Left);
    check("...listed by name", faultItems == QStringList({ "None", "Left" }));
    choose(rowUnder(entityItem(env.tree, "Panel_1"), "Panel.level"), 0);
    check("a double: 0.5", panel.get<Panel>().level == 0.5);
    QTreeWidgetItem* gain = rowUnder(entityItem(env.tree, "Panel_1"), "Panel.gain");
    check("a float 0.1 is the combo's 0.1: not red", gain && gain->foreground(1).style() == Qt::NoBrush);
    choose(gain, 1, &opened);
    check("...opened at it; 0.2 written", opened == 0 && panel.get<Panel>().gain == 0.2f);
    choose(rowUnder(entityItem(env.tree, "Panel_1"), "Panel.flags.[1]"), 1);
    check("an array element", panel.get<Panel>().flags == std::vector<int>({ 0, 1, 0 }));
}

// ── 5b. Session pins follow a replacement entity ────────────────────────────────
static void testSessionReplacement()
{
    printf("\n-- session pins: a replacement entity --\n");
    Env env;
    auto jet1 = env.world.entity("Aircraft_A").set<ExtU_ModelA_V_1_12_T>({ -2.5 });
    env.world.entity("Aircraft_B").set<ExtU_ModelA_V_1_13_T>({ 7.0 });
    rpe::TypeBridge::registerTypes<ExtU_ModelA_V_1_12_T, ExtU_ModelA_V_1_13_T>();
    env.w.pin(jet1.id(), "Aircraft_A", "ExtU_ModelA_V_1_12_T", "flap_deg");
    check("a session pin shows",
          env.waitFor([&] { return env.value("Aircraft_A", "ExtU_ModelA_V_1_12_T.flap_deg") == shown(-2.5); }));
    env.pump(20); // the first answer: who has the component now

    jet1.destruct();
    check("its entity deleted: it waits",
          env.waitFor([&] { return env.w.pins().isEmpty() && env.w.waitingPinCount() == 1; })
              && env.entityGroups().isEmpty() && env.footerText().contains("waiting"));
    env.pump(30);
    check("an entity that was already there doesn't take it", env.w.waitingPinCount() == 1);

    auto jet3 = env.world.entity("Aircraft_C").set<ExtU_ModelA_V_1_13_T>({ 3.0 });
    check("a new entity with the same kind of component takes it",
          env.waitFor([&] { return env.value("Aircraft_C", "ExtU_ModelA_V_1_13_T.flap_deg") == shown(3.0); })
              && env.w.waitingPinCount() == 0 && env.w.pins().size() == 1
              && env.w.pins()[0].entity == static_cast<qulonglong>(jet3.id()) && env.footerText().isEmpty());
    jet3.set<ExtU_ModelA_V_1_13_T>({ 4.0 });
    check("...and follows it", env.waitFor([&] { return env.value("Aircraft_C", "ExtU_ModelA_V_1_13_T.flap_deg") == shown(4.0); }));
    env.w.clearPins();
    check("Unpin all: the waiting ones too", env.w.pins().isEmpty() && env.w.waitingPinCount() == 0);
}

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
    check("the copy entries", fileMenu.contains("Copy name") && fileMenu.contains("Copy \"name = value\"")
                                  && fileMenu.contains("Copy line for pin list") && pinMenu.contains("Unpin all session pins"));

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
    QTreeWidgetItem* row = rowUnder(entityItem(env.tree, "Jet_2"), "FlightData.calibrated_airspeed");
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

// Fixes from a review: values that must come back, edits, the footer, the parser.
static void testReviewFixes()
{
    printf("\n-- review fixes --\n");
    {
        Widget::PinList l = Widget::parsePinList("FlightData.altitude | Alt | min=0\tmax=10\nFlightData.mode | M | decimals=1e20\nFlightData.x | X | min=nan\n");
        check("a tab between options", l.entries.size() == 3 && l.entries[0].valid && l.entries[0].max && *l.entries[0].max == 10.0);
        check("decimals=1e20: clamped to 15", l.entries[1].valid && l.entries[1].decimals == 15);
        check("min=nan: malformed", !l.entries[2].valid);
    }

    Env env;
    rpe::TypeBridge::registerTypes<FlightData>();
    auto jet = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    env.setList("FlightData.altitude\nNoSuch.field\n");
    check("a value shows", env.waitFor([&] { return env.value("Jet_1", "FlightData.altitude") == shown(5000.0); }));

    // precision= : shown with that many decimals, and sent again when it changes
    // at that precision (the display's own 3 decimals wouldn't see it).
    jet.set<FlightData>({ 1.234561, 5000.0, 0 });
    env.setList("FlightData.altitude\nNoSuch.field\nFlightData.calibrated_airspeed | Speed | precision=5\n");
    check("precision=5: five decimals",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == "1.23456"; }));
    jet.set<FlightData>({ 1.234581, 5000.0, 0 });
    check("...and a change in the 5th decimal comes",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == "1.23458"; }));
    env.setList("FlightData.altitude\nNoSuch.field\n");
    env.pump(3);

    // The line removed and put back before the simulation ran again: the same
    // targets as before, the value unchanged — it must still be sent again.
    writeFile(env.list, "NoSuch.field\n");
    env.w.reloadPinList();
    env.w.pollNow();
    writeFile(env.list, "FlightData.altitude\nNoSuch.field\n");
    env.w.reloadPinList();
    check("a line removed and put back between frames: its value comes back (not \"\u2026\")",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.altitude") == shown(5000.0); }));

    // The channel set again (the host wiring it twice).
    env.w.setChannel(env.mirror.channel());
    check("the channel set again: the value comes back",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.altitude") == shown(5000.0); }));

    // The footer keeps "not found" while the producer hasn't answered new rules.
    check("the footer says what isn't there", env.waitFor([&] { return env.footerText() == "1 line not found"; }));
    env.w.pin(jet.id(), "Jet_1", "FlightData", "mode"); // sends the rules again
    env.w.pollNow();
    check("...and keeps saying it while the rules are on their way", env.footerText() == "1 line not found");
    env.w.clearPins();
    env.pump(3);

    // A value that arrives while the cell's editor is open shows when it closes.
    QTreeWidgetItem* row = rowUnder(entityItem(env.tree, "Jet_1"), "FlightData.altitude");
    auto* d = pintest::delegate(env.tree);
    const QModelIndex idx = pintest::index(env.tree, row);
    QStyleOptionViewItem opt;
    QWidget* ed = row ? d->createEditor(env.tree->viewport(), opt, idx) : nullptr;
    check("an editor opens", ed != nullptr);
    if (ed)
    {
        d->setEditorData(ed, idx);
        jet.set<FlightData>({ 100.0, 7000.0, 0 });
        env.pump(5);
        check("...the cell isn't touched while it's open", row->text(1) == shown(5000.0));
        emit d->closeEditor(ed); // closed without a change (Esc)
        delete ed;
        check("...closed: the value that came meanwhile shows", row->text(1) == shown(7000.0));
    }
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
    const QString mine = dir.path() + "/mine.txt";
    writeFile(mine, "FlightData.mode\n");
    {
        Widget c;
        c.setPinListFile(list);
        c.setUserPinListFile(mine);
        check("a file chosen in the widget wins", c.pinListFile() == QDir::cleanPath(mine)
                                                      && c.pinListEntries().value(0).field == "mode");
    }
    {
        Widget d;
        d.setPinListFile(list);
        check("...and is remembered", d.pinListFile() == QDir::cleanPath(mine)
                                          && QSettings().value("rpe/PinnedProperties/pinListFile").toString() == QDir::cleanPath(mine));
        d.setUserPinListFile(QString());
        check("Use default: the host's again", d.pinListFile() == QDir::cleanPath(list)
                                                   && d.pinListEntries().value(0).field == "altitude");
    }
    check("...and forgotten", !QSettings().contains("rpe/PinnedProperties/pinListFile"));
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
    rpe::EntityComponentBrowser::Settings settings = browser.settings();
    settings.pinListFile = list;
    browser.setSettings(settings);
    browser.setMirror(&mirror);
    browser.setPinnedPropertiesWidget(&pins);
    check("the browser's settings give the file", pins.pinListFile() == QDir::cleanPath(list));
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
          !inFile.isEmpty() && !inFile.contains("Pin") && !inFile.contains("Unpin")
              && !inFile.join(',').contains("auto-pin"));
    check("the grid's entries",
          inFile.contains("Copy value") && inFile.contains("Freeze value") && inFile.contains("Copy line for pin list")
              && inFile.contains("Unfreeze all"));
    menuFor("altitude", "Copy line for pin list");
    check("Copy line for pin list", QApplication::clipboard()->text() == "FlightData.altitude");
    const QStringList first = menuFor("altitude", "Pin");
    check("another field: Pin, and no 'Pin on every entity'",
          first.contains("Pin") && !first.contains("Pin on every entity (auto-pin)"));
    pump(5);
    check("...which pins it on this entity", pins.pins().size() == 1 && pins.isPinned(jet1.id(), "FlightData", "altitude"));
    const QStringList second = menuFor("altitude", "Unpin");
    check("...and then offers Unpin", second.contains("Unpin"));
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
    check("300 entities \u2192 300 rows", env.waitFor([&] { return pintest::rows(env.tree).size() == 300; }, 4000));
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
    testParserColumns();
    testParserBlocks();
    testConverterOutput();
    testRules();
    testSimilarNames();
    testNotFound();
    testLiveReload();
    testLifecycle();
    testPinsAndEditing();
    testGroupsNamesLimits();
    testBlocksAndCombo();
    testSessionReplacement();
    testViews();
    testPersistence();
    testSettingsStores(dir.path());
    testGridMenu();
    testMany();
    testReviewFixes();

    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
