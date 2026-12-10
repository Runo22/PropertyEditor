// Auto-pins: rules (component + field, no entity) that watch the field on EVERY
// entity having it, through the mirror:
//   • matching by component name ('*' / '?'), leaf or full path, an optional
//     entity-name pattern, and only fields the component really has;
//   • entities created later, destroyed, created again, losing / regaining the
//     component — the list follows by itself;
//   • rows in rule order, entities by name; a field pinned both ways shows once;
//   • editing an auto-pinned value; the "Side by side" view; the filter;
//   • the rules, the view and the column split kept in QSettings across runs
//     (and not when persistence is off), defaults, JSON export/import;
//   • the property grid's "Pin on every entity (auto-pin)" / "Remove auto-pin".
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
#include <QElapsedTimer>
#include <QFile>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSettings>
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
struct ExtU_HURJET_B0_V_1_12_T
{
    double dFlaperonR_deg = 0.0;
};
struct ExtU_HURJET_B0_V_1_13_T
{
    double dFlaperonR_deg = 0.0;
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
    rttr::registration::class_<ExtU_HURJET_B0_V_1_12_T>("ExtU_HURJET_B0_V_1_12_T")
        .property("dFlaperonR_deg", &ExtU_HURJET_B0_V_1_12_T::dFlaperonR_deg);
    rttr::registration::class_<ExtU_HURJET_B0_V_1_13_T>("ExtU_HURJET_B0_V_1_13_T")
        .property("dFlaperonR_deg", &ExtU_HURJET_B0_V_1_13_T::dFlaperonR_deg);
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

using Rule = rpe::AutoPinRule;

// A world + mirror + watch list, persistence off (the settings tests turn it on).
struct Env
{
    flecs::world world;
    rpe::EcsMirror mirror;
    rpe::PinnedPropertiesWidget w;
    QTreeWidget* tree = nullptr;

    Env()
    {
        w.setSettingsGroup(QString());
        mirror.attach(&world);
        w.setChannel(mirror.channel());
        w.resize(600, 400);
        w.show();
        tree = w.findChild<QTreeWidget*>();
    }
    ~Env()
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
    // Pump until `cond` holds (auto-pin targets are re-resolved every ~250 ms).
    bool waitFor(const std::function<bool()>& cond, int ms = 2000)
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
};

// ── 0. The wildcard rule ────────────────────────────────────────────────────────
static void testMatching()
{
    printf("\n-- wildcard matching --\n");
    check("'*' spans any text", Rule::matches("ExtU_*_T", "ExtU_HURJET_B0_V_1_12_T"));
    check("'?' is one character", Rule::matches("a?c", "abc") && !Rule::matches("a?c", "ac"));
    check("the whole text must match", !Rule::matches("ab", "abc") && !Rule::matches("bc", "abc"));
    check("case doesn't matter", Rule::matches("flightdata", "FlightData"));
    check("an empty pattern matches everything", Rule::matches("", "anything") && Rule::matches("*", ""));
    check("several stars backtrack", Rule::matches("*a*b*c", "xxaxxbxxc") && !Rule::matches("*a*b*c", "xxaxxcxxb"));
}

// ── 1. Rules resolve to every entity that has the field ─────────────────────────
static void testRules()
{
    printf("\n-- rules --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 1 }).set<ExtU_HURJET_B0_V_1_12_T>({ -2.5 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 2 }).set<ExtU_HURJET_B0_V_1_13_T>({ 1.5 });
    env.world.entity("Truck").set<Other>({});
    rpe::TypeBridge::registerTypes<FlightData, ExtU_HURJET_B0_V_1_12_T, ExtU_HURJET_B0_V_1_13_T, Other>();

    check("addAutoPin takes a rule", env.w.addAutoPin({ "FlightData", "calibrated_airspeed", "" }));
    check("...but not the same one twice", !env.w.addAutoPin({ "FlightData", "calibrated_airspeed", "" }));
    check("...nor an empty one", !env.w.addAutoPin({ "", "x", "" }) && !env.w.addAutoPin({ "FlightData", " ", "" }));
    check("one rule → a row on every entity that has it",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == shown(100.0)
                                   && env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(200.0); }));
    check("...entities without the component get none", !env.entityGroups().contains("Truck"));
    check("auto-pinned rows are not hand-made pins", env.w.pins().isEmpty());
    check("isAutoPinned / isPinned", env.w.isAutoPinned(jet1.id(), "FlightData", "calibrated_airspeed")
                                         && env.w.isPinned(jet2.id(), "FlightData", "calibrated_airspeed"));
    check("autoPinnedPaths (for the grid's tint and menu)",
          env.w.autoPinnedPaths(jet1.id(), "FlightData") == QSet<QString>({ "calibrated_airspeed" }));

    env.w.addAutoPin({ "FlightData", "altitude", "Jet_1" });
    check("an entity pattern limits the rule",
          env.waitFor([&] { return env.value("Jet_1", "FlightData.altitude") == shown(5000.0); })
              && env.value("Jet_2", "FlightData.altitude") == "<no row>");

    env.w.addAutoPin({ "ExtU_HURJET_*_T", "dFlaperonR_deg", "" });
    check("a component pattern matches both model versions",
          env.waitFor([&] { return env.value("Jet_1", "ExtU_HURJET_B0_V_1_12_T.dFlaperonR_deg") == shown(-2.5)
                                   && env.value("Jet_2", "ExtU_HURJET_B0_V_1_13_T.dFlaperonR_deg") == shown(1.5); }));

    env.w.addAutoPin({ "FlightData", "no_such_field", "" });
    env.pump(3);
    check("a field the component doesn't have gives no row",
          !env.rowsOf("Jet_1").join(',').contains("no_such_field") && !env.rowsOf("Jet_2").join(',').contains("no_such_field"));

    check("entities by name, rows in rule order (component groups where their first rule is)",
          env.entityGroups() == QStringList({ "Jet_1", "Jet_2" })
              && env.rowsOf("Jet_1") == QStringList({ "FlightData.calibrated_airspeed", "FlightData.altitude",
                                                       "ExtU_HURJET_B0_V_1_12_T.dFlaperonR_deg" }));
    // Move altitude first.
    auto rules = env.w.autoPins();
    std::swap(rules[0], rules[1]);
    env.w.setAutoPins(rules);
    env.pump(2);
    check("reordering the rules reorders the rows",
          env.rowsOf("Jet_1").mid(0, 2) == QStringList({ "FlightData.altitude", "FlightData.calibrated_airspeed" }));

    // Live values follow the world.
    jet2.get_mut<FlightData>().calibrated_airspeed = 250.0;
    check("values follow the simulation", env.waitFor([&] { return env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(250.0); }));

    // Removing a rule shows at once (before the producer confirms it).
    env.w.removeAutoPin(env.w.autoPins().indexOf(Rule { "ExtU_HURJET_*_T", "dFlaperonR_deg", "" }));
    check("removing a rule removes its rows at once", !env.rowsOf("Jet_1").join(',').contains("dFlaperonR_deg"));
    env.pump(3);
    check("...and they stay gone", !env.rowsOf("Jet_2").join(',').contains("dFlaperonR_deg"));
    check("removeAutoPinFor drops the rule behind a row",
          env.w.removeAutoPinFor(jet1.id(), "FlightData", "altitude") && env.rowsOf("Jet_1").size() == 1);
}

// ── 2. Entities come and go ─────────────────────────────────────────────────────
static void testLifecycle()
{
    printf("\n-- entities come and go --\n");
    Env env;
    env.world.entity("Jet_1").set<FlightData>({ 100.0, 0, 0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.w.addAutoPin({ "FlightData", "calibrated_airspeed", "" });
    check("the first entity shows", env.waitFor([&] { return env.value("Jet_1", "FlightData.calibrated_airspeed") == shown(100.0); }));

    auto late = env.world.entity("Jet_3").set<FlightData>({ 300.0, 0, 0 });
    check("an entity created later shows up by itself",
          env.waitFor([&] { return env.value("Jet_3", "FlightData.calibrated_airspeed") == shown(300.0); }));
    int changed = 0;
    QObject::connect(&env.w, &rpe::PinnedPropertiesWidget::pinsChanged, &env.w, [&] { ++changed; });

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

    // A prefab with the component is not an entity to watch.
    env.world.prefab("JetPrefab").set<FlightData>({ 1.0, 0, 0 });
    env.pump(30);
    QThread::msleep(300);
    env.pump(3);
    check("prefabs are not watched", !env.entityGroups().contains("JetPrefab"));
}

// ── 3. Pins and auto-pins together, editing ─────────────────────────────────────
static void testPinsAndEditing()
{
    printf("\n-- pins + auto-pins, editing --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.w.addAutoPin({ "FlightData", "calibrated_airspeed", "" });
    env.waitFor([&] { return env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(200.0); });

    env.w.pin(jet1.id(), "Jet_1", "FlightData", "altitude");
    env.pump(2);
    check("a hand-made pin joins its entity's group",
          env.rowsOf("Jet_1") == QStringList({ "FlightData.calibrated_airspeed", "FlightData.altitude" })
              && env.value("Jet_1", "FlightData.altitude") == shown(5000.0));
    check("...and is not an auto-pin", !env.w.isAutoPinned(jet1.id(), "FlightData", "altitude"));

    env.w.pin(jet1.id(), "Jet_1", "FlightData", "calibrated_airspeed");
    env.pump(2);
    check("pinned both ways: one row", env.rowsOf("Jet_1").size() == 2 && env.w.pins().size() == 2);
    env.w.removeAutoPin(0);
    env.pump(3);
    check("without the rule the hand-made pin stays",
          env.rowsOf("Jet_1").contains("FlightData.calibrated_airspeed") && !env.entityGroups().contains("Jet_2"));
    env.w.clearPins();
    check("clearPins removes the hand-made pins", env.w.pins().isEmpty() && env.entityGroups().isEmpty());

    // Edit an auto-pinned value through the cell's editor.
    env.w.addAutoPin({ "FlightData", "calibrated_airspeed", "" });
    env.waitFor([&] { return env.value("Jet_2", "FlightData.calibrated_airspeed") == shown(200.0); });
    QTreeWidgetItem* row = nullptr;
    for (int i = 0; i < env.tree->topLevelItemCount(); ++i)
        if (env.tree->topLevelItem(i)->text(0) == "Jet_2")
            row = env.tree->topLevelItem(i)->child(0)->child(0);
    auto* d = pintest::delegate(env.tree);
    const QModelIndex idx = pintest::index(env.tree, row);
    QStyleOptionViewItem opt;
    QWidget* ed = row ? d->createEditor(env.tree->viewport(), opt, idx) : nullptr;
    check("an auto-pinned value opens an editor", ed != nullptr);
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

// ── 4. Side by side, filter, column split ───────────────────────────────────────
static void testViews()
{
    printf("\n-- views --\n");
    Env env;
    auto jet1 = env.world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    auto jet2 = env.world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 0 });
    rpe::TypeBridge::registerTypes<FlightData>();
    env.w.setAutoPins({ { "FlightData", "calibrated_airspeed", "" }, { "FlightData", "altitude", "" } });
    env.waitFor([&] { return env.value("Jet_2", "FlightData.altitude") == shown(6000.0); });

    env.w.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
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

    // Edit Jet_2's column.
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
    check("...and sets it", env.w.viewMode() == rpe::PinnedPropertiesWidget::ViewMode::ByEntity && tree->columnCount() == 2);

    // Filter.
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
    filter->clear();

    // The Property column keeps its share as the widget resizes.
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

// ── 5b. Where it's kept: the host's file, or one of its own ─────────────────────
static void testSettingsStores(const QString& scratch)
{
    printf("\n-- settings stores --\n");
    const QVector<Rule> rules { { "FlightData", "altitude", "" }, { "FlightData", "mach", "Jet*" } };

    // The host keeps its own state in an INI file: the widget can live in it too.
    const QString hostIni = scratch + "/host.ini";
    {
        QSettings host(hostIni, QSettings::IniFormat);
        host.setValue("MainWindow/state", "host-bytes");
    }
    {
        rpe::PinnedPropertiesWidget a;
        a.setSettingsFile(hostIni);
        check("settingsLocation() is the host's file", a.settingsLocation() == hostIni);
        a.setAutoPins(rules);
    }
    {
        QSettings host(hostIni, QSettings::IniFormat);
        check("rules written into the host's file, under rpe/PinnedProperties",
              host.value("rpe/PinnedProperties/autoPins/size").toInt() == 2);
        check("...the host's own keys untouched", host.value("MainWindow/state").toString() == "host-bytes");
        check("...and not into the default store", !QSettings().contains("rpe/PinnedProperties/autoPinsSaved"));
    }
    {
        rpe::PinnedPropertiesWidget b;
        check("not given the file: not loaded from it", b.autoPins().isEmpty());
        b.setSettingsFile(hostIni);
        check("given the file: the rules come back", b.autoPins() == rules);
    }

    // No organization name: the default QSettings can't keep anything (on Windows
    // nothing at all is written) — the widget uses an INI file of its own.
    const QString org = QCoreApplication::organizationName();
    QCoreApplication::setOrganizationName(QString());
    QString location;
    {
        rpe::PinnedPropertiesWidget c;
        location = c.settingsLocation();
        check("no organization name: an INI file of its own",
              location.endsWith("/rpe-pinned-properties.ini") && location.startsWith(scratch));
        check("...nothing there yet", c.autoPins().isEmpty());
        c.setAutoPins(rules);
        c.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
    }
    check("...the file was written", QFile::exists(location));
    {
        rpe::PinnedPropertiesWidget d;
        check("...and read back next run", d.autoPins() == rules
                                                && d.viewMode() == rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
        // The store is fixed per load: names set later don't split load and save.
        QCoreApplication::setOrganizationName(org);
        d.setAutoPins({ rules[0] });
        check("...saves stay in the store it loaded from",
              QSettings(location, QSettings::IniFormat).value("rpe/PinnedProperties/autoPins/size").toInt() == 1
                  && !QSettings().contains("rpe/PinnedProperties/autoPinsSaved"));
    }
    QCoreApplication::setOrganizationName(org);
    QFile::remove(location);
    QSettings().remove("rpe");
}

// ── 5. Kept across runs ─────────────────────────────────────────────────────────
static void testPersistence()
{
    printf("\n-- persistence --\n");
    const QVector<Rule> rules { { "FlightData", "calibrated_airspeed", "" }, { "ExtU_HURJET_*_T", "dFlaperonR_deg", "Jet*" } };
    {
        rpe::PinnedPropertiesWidget a; // default group: persisted
        check("nothing saved yet: no rules", a.autoPins().isEmpty());
        a.setAutoPins(rules);
        a.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
    } // destroyed = the app closing
    {
        QSettings s;
        check("saved in the app's own settings, under rpe/PinnedProperties",
              s.value("rpe/PinnedProperties/autoPins/size").toInt() == 2
                  && s.value("rpe/PinnedProperties/autoPins/2/entity").toString() == "Jet*"
                  && s.value("rpe/PinnedProperties/viewMode").toString() == "sideBySide");
        QStringList top = s.childGroups();
        check("...and nowhere else", top == QStringList({ "rpe" }) && s.childKeys().isEmpty());
    }
    {
        rpe::PinnedPropertiesWidget b; // the app started again
        check("the rules come back", b.autoPins() == rules);
        check("...and the view", b.viewMode() == rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
        b.setDefaultAutoPins({ { "Other", "x", "" } });
        check("saved rules win over defaults", b.autoPins() == rules);
        b.setAutoPins({});
    }
    {
        rpe::PinnedPropertiesWidget c;
        check("an emptied list stays empty (not the defaults)", (c.setDefaultAutoPins({ { "Other", "x", "" } }), c.autoPins().isEmpty()));
    }
    QSettings().remove("rpe");
    {
        rpe::PinnedPropertiesWidget d;
        d.setDefaultAutoPins({ { "Other", "x", "" } });
        check("nothing saved: the defaults apply", d.autoPins() == QVector<Rule>({ { "Other", "x", "" } }));
    }
    {
        rpe::PinnedPropertiesWidget e;
        check("...but aren't saved (a later default list still applies)", e.autoPins().isEmpty());
    }
    {
        rpe::PinnedPropertiesWidget f;
        f.setSettingsGroup(QString());
        f.setAutoPins(rules);
    }
    {
        rpe::PinnedPropertiesWidget g;
        check("setSettingsGroup(\"\") keeps nothing", g.autoPins().isEmpty());
        g.setSettingsGroup("myApp/watch");
        g.setAutoPins(rules);
    }
    {
        rpe::PinnedPropertiesWidget h;
        h.setSettingsGroup("myApp/watch");
        check("a group of the host's choosing", h.autoPins() == rules && QSettings().contains("myApp/watch/autoPinsSaved"));
    }
    QSettings().remove("myApp");

    // State as bytes, JSON export / import.
    {
        rpe::PinnedPropertiesWidget a;
        a.setSettingsGroup(QString());
        a.setAutoPins(rules);
        a.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
        const QByteArray state = a.saveState();
        rpe::PinnedPropertiesWidget b;
        b.setSettingsGroup(QString());
        check("saveState / restoreState", b.restoreState(state) && b.autoPins() == rules
                                              && b.viewMode() == rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
        check("restoreState refuses garbage", !b.restoreState("not json"));
    }
    bool ok = false;
    check("JSON round trip", rpe::PinnedPropertiesWidget::autoPinsFromJson(rpe::PinnedPropertiesWidget::autoPinsToJson(rules), &ok) == rules && ok);
    rpe::PinnedPropertiesWidget::autoPinsFromJson("{\"x\": 1}", &ok);
    check("...not an auto-pin list → ok = false", !ok);
}

// ── 6. From the property grid ───────────────────────────────────────────────────
static void testGridMenu()
{
    printf("\n-- grid menu --\n");
    flecs::world world;
    rpe::TypeBridge::registerTypes<FlightData>();
    auto jet1 = world.entity("Jet_1").set<FlightData>({ 100.0, 5000.0, 0 });
    world.entity("Jet_2").set<FlightData>({ 200.0, 6000.0, 0 });

    rpe::EcsMirror mirror;
    mirror.attach(&world);
    rpe::EntityComponentBrowser browser;
    rpe::PinnedPropertiesWidget pins;
    pins.setSettingsGroup(QString());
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
    pump(20);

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
    // Open the row's menu, note its entries and trigger `choose` (if given).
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

    const QStringList first = menuFor("altitude", "Pin on every entity (auto-pin)");
    check("the grid offers Pin and Pin on every entity",
          first.contains("Pin to watch list") && first.contains("Pin on every entity (auto-pin)"));
    check("...which adds a rule for that field", pins.autoPins() == QVector<Rule>({ { "FlightData", "altitude", "" } }));
    pump(40);
    QThread::msleep(300);
    pump(5);
    check("...watched on both entities", pintest::rows(pins.findChild<QTreeWidget*>()).size() == 2);
    const QStringList second = menuFor("altitude", "Remove auto-pin (every entity)");
    check("an auto-pinned row offers Remove auto-pin instead",
          second.contains("Remove auto-pin (every entity)") && !second.contains("Pin to watch list")
              && !second.contains("Pin on every entity (auto-pin)"));
    check("...which removes the rule", pins.autoPins().isEmpty());
    pump(5);
    check("...and the rows", pintest::rows(pins.findChild<QTreeWidget*>()).isEmpty());
    mirror.detach();
}

// ── 7. Many entities ────────────────────────────────────────────────────────────
static void testMany()
{
    printf("\n-- many entities --\n");
    Env env;
    rpe::TypeBridge::registerTypes<FlightData>();
    for (int i = 0; i < 300; ++i)
        env.world.entity().set<FlightData>({ double(i), 0, 0 });
    env.w.addAutoPin({ "FlightData", "calibrated_airspeed", "" });
    check("300 entities → 300 rows", env.waitFor([&] { return pintest::rows(env.tree).size() == 300; }, 4000));
    QElapsedTimer t;
    t.start();
    for (int i = 0; i < 60; ++i)
        env.world.progress(0.016f);
    const double ms = t.nsecsElapsed() / 1e6 / 60;
    printf("   (%.3f ms per frame with 300 auto-pinned rows)\n", ms);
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
    // The widget's own INI (no organization name) goes under the config folder.
    qputenv("XDG_CONFIG_HOME", dir.path().toLocal8Bit());

    testMatching();
    testRules();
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
