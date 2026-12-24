// Display hints: Units, Category and the enumerators' DisplayName / Tooltip
// (rpe/core/EditorHints.h) — in the property grid, its editors, the search and the
// pinned properties — and the editor's digits for small numbers. All of it is
// display only: paths, pins and the values themselves stay as they are, and a type
// without the hints looks as it always did.
#include "pin_test_util.h"

#include <rpe/core/EditorHints.h>
#include <rpe/core/FlagsSupport.h>
#include <rpe/core/OptionalSupport.h>
#include <rpe/core/PropertySearch.h>
#include <rpe/core/RttrBridge.h>
#include <rpe/core/TypeBridge.h>
#include <rpe/core/TypeRenderer.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>
#include <rpe/gui/EditorWidgets.h>
#include <rpe/gui/PropertyEditor.h>
#include <rpe/gui/PropertyModel.h>
#include <rpe/gui/VariantEditorFactory.h>

#include <rttr/registration.h>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

enum class Mode
{
    Idle,
    AutoLand,
    Climb
};
enum class Alert : int
{
    None = 0,
    LowFuel = 1,
    OverSpeed = 2
};
struct Vec3
{
    double x = 1, y = 2, z = 3;
};
struct Limits // small, and in sections
{
    double low = 1, high = 9;
    int count = 4;
};
struct Reading // an array element with a name
{
    std::string name;
    double value = 0;
};
struct Engine
{
    double thrust = 12.5;
    int rpm = 900;
    std::string label = "left";
    float angle = 45.f;
    Mode mode = Mode::AutoLand;
    Alert alerts = Alert(3);
    Vec3 position;
    std::vector<double> temps { 20.5, 21.0 };
    std::optional<double> reserve;
    bool on = true;
    Limits limits;
    std::map<Mode, int> hours { { Mode::AutoLand, 7 }, { Mode::Idle, 2 } };
    std::vector<Reading> readings { { "inlet", 3.5 }, { "outlet", 4.5 } };
    double trim = 0.0002;
    float weight = 1234.56f;
    unsigned long long cycles = 5000000000ull;
    long offset = -40;
};
struct Plain
{
    double a = 0.5;
    Vec3 v;
    int b = 2;
};

static constexpr const char* kDegree = "\xC2\xB0"; // UTF-8

RTTR_REGISTRATION
{
    using namespace rttr;
    using namespace rpe;
    registration::enumeration<Mode>("Mode")(
        value("Idle", Mode::Idle), value("AutoLand", Mode::AutoLand), value("Climb", Mode::Climb),
        metadata("AutoLand.DisplayName", "Automatic landing"), metadata("AutoLand.Tooltip", "Follows the glide path"));
    registration::enumeration<Alert>("Alert")(
        value("None", Alert::None), value("LowFuel", Alert::LowFuel), value("OverSpeed", Alert::OverSpeed),
        metadata("LowFuel.DisplayName", "Low fuel"), metadata("OverSpeed.DisplayName", "Too fast"));
    registration::class_<Vec3>("Vec3").property("x", &Vec3::x).property("y", &Vec3::y).property("z", &Vec3::z);
    registration::class_<Limits>("Limits")
        .property("low", &Limits::low)(metadata(hint::Category, "Range"))
        .property("high", &Limits::high)(metadata(hint::Category, "Range"))
        .property("count", &Limits::count);
    registration::class_<Reading>("Reading")(metadata(hint::ElementLabel, "name"), metadata(hint::ElementValue, "value"))
        .property("name", &Reading::name)(metadata(hint::Category, "Id"))
        .property("value", &Reading::value)(metadata(hint::Category, "Data"));
    registration::class_<Engine>("Engine")
        .property("thrust", &Engine::thrust)(metadata(hint::Units, "kN"), metadata(hint::Category, "Performance"))
        .property("rpm", &Engine::rpm)(metadata(hint::Units, "rpm"), metadata(hint::Category, "Performance"))
        .property("label", &Engine::label)(metadata(hint::Units, "ignored"))
        .property("angle", &Engine::angle)(metadata(hint::Units, kDegree))
        .property("mode", &Engine::mode)(metadata(hint::Category, "State"))
        .property("alerts", &Engine::alerts)(metadata(hint::Category, "State"), metadata(hint::Flags, true))
        .property("position", &Engine::position)(metadata(hint::Units, "m"), metadata(hint::Category, "Performance"))
        .property("temps", &Engine::temps)(metadata(hint::Units, "degC"))
        .property("reserve", &Engine::reserve)(metadata(hint::Units, "kg"))
        .property("on", &Engine::on)(metadata(hint::Units, "ignored"))
        .property("limits", &Engine::limits)
        .property("hours", &Engine::hours)(metadata(hint::Units, "h"))
        .property("readings", &Engine::readings)(metadata(hint::Units, "bar"))
        .property("trim", &Engine::trim)
        .property("weight", &Engine::weight)
        .property("cycles", &Engine::cycles)(metadata(hint::Units, "cyc"))
        .property("offset", &Engine::offset);
    registration::class_<Plain>("Plain").property("a", &Plain::a).property("v", &Plain::v).property("b", &Plain::b);
}

static int g_fails = 0;
static void check(const char* n, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", n);
    if (!ok)
        ++g_fails;
}
static void same(const char* n, const QString& got, const QString& want)
{
    check(n, got == want);
    if (got != want)
        printf("       got \"%s\", want \"%s\"\n", got.toUtf8().constData(), want.toUtf8().constData());
}

static QModelIndex findPath(const QAbstractItemModel* m, const QString& p, const QModelIndex& parent = {})
{
    for (int r = 0; r < m->rowCount(parent); ++r)
    {
        const QModelIndex i = m->index(r, 0, parent);
        if (i.data(rpe::PropertyPathRole).toString() == p)
            return i;
        const QModelIndex sub = findPath(m, p, i);
        if (sub.isValid())
            return sub;
    }
    return {};
}
static QModelIndex findHeader(const QAbstractItemModel* m, const QString& name, const QModelIndex& parent = {})
{
    for (int r = 0; r < m->rowCount(parent); ++r)
    {
        const QModelIndex i = m->index(r, 0, parent);
        if (i.data(rpe::IsCategoryRole).toBool() && i.data().toString() == name)
            return i;
    }
    return {};
}
static QStringList names(const QAbstractItemModel* m, const QModelIndex& parent = {})
{
    QStringList out;
    for (int r = 0; r < m->rowCount(parent); ++r)
        out << m->index(r, 0, parent).data().toString();
    return out;
}
static QString cell(const QAbstractItemModel* m, const char* path)
{
    return findPath(m, QString::fromLatin1(path)).siblingAtColumn(1).data().toString();
}

static void testUnits()
{
    printf("\n-- units: the grid --\n");
    Engine e;
    rpe::PropertyModel m;
    m.bindType(rttr::type::get<Engine>());
    same("no value yet: no lone unit", cell(&m, "thrust"), "");
    m.refresh(rttr::instance(e));
    same("a double", cell(&m, "thrust"), "12.5 kN");
    same("an int", cell(&m, "rpm"), "900 rpm");
    same("degrees: no space", cell(&m, "angle"), QStringLiteral("45\u00B0"));
    same("a 64-bit integer", cell(&m, "cycles"), "5000000000 cyc");
    same("text is no number: no unit", cell(&m, "label"), "left");
    same("...nor is a bool", cell(&m, "on"), "true");
    same("an empty optional has none", cell(&m, "reserve"), "(none)");
    e.reserve = 3.25;
    m.refresh(rttr::instance(e));
    same("...a set one does", cell(&m, "reserve"), "3.25 kg");
    same("a struct's unit covers its summary", cell(&m, "position"), "[1, 2, 3] m");
    same("...and its fields", cell(&m, "position.y"), "2 m");
    same("an array shows its count", cell(&m, "temps"), "[2]");
    same("...its elements the unit", cell(&m, "temps.[0]"), "20.5 degC");
    same("a map's values too", cell(&m, "hours.[Idle]"), "2 h");
    same("...and a named element's", cell(&m, "readings.[1].value"), "4.5 bar");
    const QModelIndex thrust = findPath(&m, "thrust").siblingAtColumn(1);
    same("UnitsRole", thrust.data(rpe::UnitsRole).toString(), "kN");
    check("...invalid where there is none", !findPath(&m, "trim").siblingAtColumn(1).data(rpe::UnitsRole).isValid());
    same("the filter's value text is the number alone", thrust.data(rpe::FilterValueRole).toString(), "12.5");

    printf("\n-- units: the editors --\n");
    rpe::PropertyEditor ed;
    ed.editObject(e); // WriteBack
    auto* view = ed.view();
    auto* proxy = view->model();
    auto* dlg = view->itemDelegateForColumn(1);
    const auto open = [&](const char* path) {
        const QModelIndex idx = findPath(proxy, QString::fromLatin1(path)).siblingAtColumn(1);
        QWidget* w = dlg->createEditor(view->viewport(), QStyleOptionViewItem(), idx);
        if (w)
            dlg->setEditorData(w, idx);
        return std::make_pair(w, idx);
    };
    {
        auto [w, idx] = open("thrust");
        auto* sb = qobject_cast<QDoubleSpinBox*>(w);
        same("the spin box shows the unit", sb ? sb->text() : QString(), "12.5000 kN");
        auto* le = w->findChild<QLineEdit*>();
        le->setText("13,25 kN"); // a comma decimal point, the unit kept
        dlg->setModelData(w, proxy, idx);
        check("typed with the unit: written", e.thrust == 13.25);
        le->setText("7.75"); // the unit deleted
        dlg->setModelData(w, proxy, idx);
        check("typed without it: written", e.thrust == 7.75);
        dlg->destroyEditor(w, idx);
    }
    {
        auto [w, idx] = open("rpm");
        auto* sb = qobject_cast<QSpinBox*>(w);
        same("an int's too", sb ? sb->text() : QString(), "900 rpm");
        sb->setValue(950);
        dlg->setModelData(w, proxy, idx);
        check("...written", e.rpm == 950);
        dlg->destroyEditor(w, idx);
    }
    // 64-bit integers, whichever of long / long long RTTR's converter doesn't know.
    {
        auto [w, idx] = open("cycles");
        auto* le = qobject_cast<QLineEdit*>(w);
        same("a 64-bit integer's: the number alone", le ? le->text() : QString(), "5000000000");
        e.cycles = 1; // the simulation went on
        dlg->setModelData(w, proxy, idx);
        check("...Enter without a change writes nothing", e.cycles == 1);
        le->setText("18446744073709551615");
        dlg->setModelData(w, proxy, idx);
        check("...a new one is written", e.cycles == 18446744073709551615ull);
        dlg->destroyEditor(w, idx);
    }
    {
        auto [w, idx] = open("offset");
        auto* le = qobject_cast<QLineEdit*>(w);
        same("a long", le ? le->text() : QString(), "-40");
        le->setText("-41");
        dlg->setModelData(w, proxy, idx);
        check("...written", e.offset == -41);
        dlg->destroyEditor(w, idx);
    }

    printf("\n-- copying --\n");
    ed.refresh(rttr::instance(e));
    ed.resize(500, 700);
    ed.show();
    QApplication::processEvents();
    const auto menuEntries = [&](const QModelIndex& row, const QString& trigger) {
        QStringList out;
        view->scrollTo(row);
        QTimer::singleShot(0, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            for (QAction* a : menu ? menu->actions() : QList<QAction*>())
            {
                out << a->text();
                if (a->text() == trigger)
                    a->trigger();
            }
            if (menu)
                menu->close();
        });
        emit view->customContextMenuRequested(view->visualRect(row).center());
        return out;
    };
    menuEntries(findPath(proxy, "thrust"), "Copy value");
    same("Copy value: the number, to paste into another field", QApplication::clipboard()->text(), "7.75");
    menuEntries(findPath(proxy, "thrust"), "Copy \"name = value\"");
    same("Copy \"name = value\": as shown", QApplication::clipboard()->text(), "thrust = 7.75 kN");
    ed.setPinningEnabled(true);
    const QStringList header = menuEntries(findHeader(proxy, "Performance"), "Copy name");
    same("a section header: its name", QApplication::clipboard()->text(), "Performance");
    check("...no value to copy, nothing to pin or freeze",
          !header.isEmpty() && !header.contains("Copy value") && !header.contains("Pin") && !header.contains("Freeze value"));
}

static void testSmallNumbers()
{
    printf("\n-- small numbers in the editor --\n");
    const auto box = [](double v, rttr::type t) {
        QWidget* w = rpe::varedit::makeEditor(t, QString(), {}, nullptr);
        rttr::variant value = t == rttr::type::get<float>() ? rttr::variant(static_cast<float>(v)) : rttr::variant(v);
        rpe::varedit::setEditorData(w, value);
        rpe::varedit::rememberOpeningValue(w, t);
        return std::unique_ptr<QDoubleSpinBox>(qobject_cast<QDoubleSpinBox*>(w));
    };
    const auto d = rttr::type::get<double>();
    const auto f = rttr::type::get<float>();
    same("0.5 as before", box(0.5, d)->text(), "0.5000");
    same("1.23456 as before", box(1.23456, d)->text(), "1.2346");
    same("a float as before (no digits it doesn't have)", box(1234.56, f)->text(), "1234.5601");
    same("a large one as before", box(12345678901.1234, d)->text(), "12345678901.1234");
    same("0.00002 is not 0.0000", box(0.00002, d)->text(), "0.00002");
    same("0.00015", box(0.00015, d)->text(), "0.00015");
    same("a float 0.0002", box(0.0002, f)->text(), "0.0002");
    same("zero", box(0.0, d)->text(), "0.0000");
    for (double v : { 0.5, 1.23456, 0.00002, 0.000123456, 1234.56, 1e12 + 0.1, -0.00004 })
    {
        for (const rttr::type& t : { d, f })
        {
            auto sb = box(v, t);
            sb->interpretText(); // what Enter does: the text read back
            if (!rpe::varedit::unchangedSinceOpen(sb.get(), rpe::varedit::readEditorData(sb.get(), t)))
            {
                printf("       %g\n", v);
                check("Enter without a change is no change", false);
            }
        }
    }
    auto sb = box(0.0, d);
    sb->findChild<QLineEdit*>()->setText("0.000015");
    sb->interpretText();
    check("a small number can be typed", sb->value() == 0.000015);
    rpe::varedit::EditorHints two;
    two.decimals = 2;
    std::unique_ptr<QWidget> w(rpe::varedit::makeEditor(d, QString(), two, nullptr));
    rpe::varedit::setEditorData(w.get(), rttr::variant(0.00002));
    same("a Decimals hint is kept to", qobject_cast<QDoubleSpinBox*>(w.get())->text(), "0.00");

    rpe::VectorEditor::Field field;
    rpe::VectorEditor ve({ field });
    ve.setValue(0, 0.00002);
    same("a vector row's boxes too", ve.spinBox(0)->text(), "0.00002");
}

static void testEnumLabels()
{
    printf("\n-- enumerator labels --\n");
    using rpe::TypeRenderer;
    same("a labelled value", TypeRenderer::toDisplayString(rttr::variant(Mode::AutoLand)), "Automatic landing");
    same("one without a label: its name", TypeRenderer::toDisplayString(rttr::variant(Mode::Climb)), "Climb");
    same("a value no enumerator names: its number", TypeRenderer::toDisplayString(rttr::variant(Mode(42))), "42");
    same("flags", TypeRenderer::flagsToDisplayString(rttr::variant(Alert(3))), "Low fuel | Too fast");
    same("...a single one", TypeRenderer::flagsToDisplayString(rttr::variant(Alert::OverSpeed)), "Too fast");
    same("what identifies it stays the name", TypeRenderer::keyString(rttr::variant(Mode::AutoLand)), "AutoLand");
    same("...a number in full", TypeRenderer::keyString(rttr::variant(0.12345678)), "0.12345678");
    same("...a float too", TypeRenderer::keyString(rttr::variant(0.1f)), "0.1");

    Engine e;
    rpe::PropertyEditor ed;
    ed.editObject(e);
    ed.refresh(rttr::instance(e));
    auto* proxy = ed.view()->model();
    auto* dlg = ed.view()->itemDelegateForColumn(1);
    same("in the grid", cell(proxy, "mode"), "Automatic landing");
    same("a map key: labelled...", findPath(proxy, "hours.[AutoLand]").data().toString(), "Automatic landing");
    check("...its path resolves",
          rpe::bridge::getValueByPath(rttr::instance(e), "hours.[AutoLand]").to_int() == 7);

    const QModelIndex idx = findPath(proxy, "mode").siblingAtColumn(1);
    QWidget* w = dlg->createEditor(ed.view()->viewport(), QStyleOptionViewItem(), idx);
    dlg->setEditorData(w, idx);
    auto* cb = qobject_cast<QComboBox*>(w);
    check("the list shows the labels", cb && cb->count() == 3 && cb->itemText(1) == "Automatic landing" && cb->itemText(2) == "Climb");
    same("...opens at the value", cb->currentText(), "Automatic landing");
    same("...with the tooltip", cb->itemData(1, Qt::ToolTipRole).toString(), "Follows the glide path");
    dlg->setModelData(w, proxy, idx);
    check("unchanged: not written", e.mode == Mode::AutoLand);
    cb->setCurrentIndex(0);
    dlg->setModelData(w, proxy, idx);
    check("another one: written", e.mode == Mode::Idle);
    dlg->destroyEditor(w, idx);
    w = dlg->createEditor(ed.view()->viewport(), QStyleOptionViewItem(), idx);
    dlg->setEditorData(w, idx);
    qobject_cast<QComboBox*>(w)->setCurrentIndex(1);
    dlg->setModelData(w, proxy, idx);
    check("the labelled one: written", e.mode == Mode::AutoLand);
    dlg->destroyEditor(w, idx);

    std::unique_ptr<QWidget> odd(rpe::varedit::makeEditor(rttr::type::get<Mode>(), QString(), {}, nullptr));
    rpe::varedit::setEditorData(odd.get(), rttr::variant(Mode(42)));
    check("a value no enumerator names: none chosen, nothing to write",
          qobject_cast<QComboBox*>(odd.get())->currentIndex() == -1
              && !rpe::varedit::readEditorData(odd.get(), rttr::type::get<Mode>()).is_valid());

    rpe::varedit::EditorHints hints;
    hints.flags = true;
    std::unique_ptr<QWidget> flags(rpe::varedit::makeEditor(rttr::type::get<Alert>(), QString(), hints, nullptr));
    rpe::varedit::setEditorData(flags.get(), rttr::variant(Alert(3)));
    same("the flags editor", qobject_cast<QComboBox*>(flags.get())->currentText().isEmpty()
                                 ? flags->findChild<QLineEdit*>()->text()
                                 : qobject_cast<QComboBox*>(flags.get())->currentText(),
         "Low fuel | Too fast");
}

static void testCategories()
{
    printf("\n-- sections --\n");
    Engine e;
    rpe::PropertyModel m;
    m.bindType(rttr::type::get<Engine>());
    m.refresh(rttr::instance(e));
    same("the fields without one first, then the sections as they come", names(&m).join(","),
         "label,angle,temps,reserve,on,limits,hours,readings,trim,weight,cycles,offset,Performance,State");
    const QModelIndex perf = findHeader(&m, "Performance");
    same("...each with its own", names(&m, perf).join(","), "thrust,rpm,position");
    check("a header has no value and no editor",
          perf.siblingAtColumn(1).data().toString().isEmpty() && !(m.flags(perf.siblingAtColumn(1)) & Qt::ItemIsEditable)
              && (m.flags(perf) & Qt::ItemIsSelectable) && !perf.data(rpe::IsLeafRole).toBool());
    check("paths don't change", findPath(&m, "thrust").isValid() && findPath(&m, "position.x").isValid());
    same("a named element whose fields are in sections is one row still",
         findPath(&m, "readings").isValid() ? names(&m, findPath(&m, "readings")).join(",") : QString(), "inlet,outlet");
    check("...with none left over", m.rowCount(m.index(0, 0, findPath(&m, "readings"))) == 0);
    same("a struct in sections: its summary has all its fields", cell(&m, "limits"), "[4, 1, 9]");
    same("...in a section below it", names(&m, findPath(&m, "limits")).join(","), "count,Range");
    check("...not an inline vector", !findPath(&m, "limits").siblingAtColumn(1).data(rpe::InlineVectorRole).toBool());
    QStringList leaves = m.allLeafPaths();
    check("a header is no leaf", leaves.contains("limits.low") && std::none_of(leaves.cbegin(), leaves.cend(), [](const QString& p) {
              return p.contains(QChar(0x1E));
          }));

    // Values pushed by path, live refresh and freezing work on them as on any row.
    m.setPropertyValue("thrust", rttr::variant(99.0));
    QApplication::processEvents();
    same("a value pushed by path", cell(&m, "thrust"), "99 kN");
    m.beginLocalEdit("limits.low");
    e.limits.low = 5;
    e.limits.high = 6;
    m.refresh(rttr::instance(e));
    same("frozen and live fields side by side", cell(&m, "limits"), "[4, 1, 6]");
    m.resetAll();

    Plain p;
    m.bindType(rttr::type::get<Plain>());
    m.refresh(rttr::instance(p));
    check("a type without sections: as before", !m.hasCategories() && names(&m) == QStringList({ "a", "v", "b" }));

    printf("\n-- sections: the view --\n");
    rpe::PropertyEditor ed;
    ed.editObject(e);
    ed.refresh(rttr::instance(e));
    ed.resize(500, 700);
    ed.show();
    QApplication::processEvents();
    auto* view = ed.view();
    auto* proxy = view->model();
    const auto isOpen = [&](const QModelIndex& i) { return i.isValid() && view->isExpanded(i); };
    check("sections start open", isOpen(findHeader(proxy, "Performance")) && isOpen(findHeader(proxy, "State")));
    check("...so does what they hold at the top level", isOpen(findPath(proxy, "position")) == isOpen(findPath(proxy, "limits"))
              && isOpen(findPath(proxy, "position")));
    check("...and one inside a struct", isOpen(findHeader(proxy, "Range", findPath(proxy, "limits"))));
    check("a header spans both columns", view->isFirstColumnSpanned(findHeader(proxy, "State").row(), {}));
    QStringList shown = ed.visibleLeafPaths(true);
    check("the fields of an open section are watched", shown.contains("thrust") && shown.contains("limits.low"));

    const auto doubleClick = [&](const QModelIndex& i) {
        view->scrollTo(i);
        const QPoint at = view->visualRect(i).center();
        for (const QEvent::Type t : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease })
        {
            QMouseEvent ev(t, at, view->viewport()->mapToGlobal(at), Qt::LeftButton,
                           t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &ev);
        }
    };
    doubleClick(findHeader(proxy, "Performance"));
    check("a double-click closes it", !isOpen(findHeader(proxy, "Performance")));
    doubleClick(findHeader(proxy, "Performance"));
    check("...and opens it", isOpen(findHeader(proxy, "Performance")));
    doubleClick(findHeader(proxy, "Performance"));
    shown = ed.visibleLeafPaths(true);
    check("a closed one's aren't", !shown.contains("thrust") && !shown.contains("position.x") && shown.contains("mode"));
    view->collapse(findPath(proxy, "limits"));
    shown = ed.visibleLeafPaths(true);
    check("a collapsed struct's summary still is, sections or not", shown.contains("limits.low") && shown.contains("limits.count"));

    ed.setFilterText("perform");
    check("the filter finds a section by its name, with all it holds",
          names(proxy) == QStringList({ "Performance" })
              && names(proxy, findHeader(proxy, "Performance")) == QStringList({ "thrust", "rpm", "position" })
              && isOpen(findHeader(proxy, "Performance")));
    ed.setFilterText("rpm");
    check("...and a field in its section",
          names(proxy) == QStringList({ "Performance" }) && names(proxy, findHeader(proxy, "Performance")) == QStringList({ "rpm" }));
    ed.setFilterText("");
    check("cleared: closed again, as it was", !isOpen(findHeader(proxy, "Performance")) && isOpen(findHeader(proxy, "State"))
              && !isOpen(findPath(proxy, "limits")));
    check("...and spanned", view->isFirstColumnSpanned(findHeader(proxy, "Performance").row(), {}));

    ed.bindType(rttr::type::get<Plain>());
    ed.bindType(rttr::type::get<Engine>());
    ed.expandAllExceptCollapsed(); // what the browser does
    check("the browser's way: a section closed by hand stays closed for the type",
          !isOpen(findHeader(proxy, "Performance")) && isOpen(findHeader(proxy, "State")));

    printf("\n-- sections: search --\n");
    std::vector<rpe::PropertyHit> hits;
    rpe::searchProperties(rttr::instance(e), rttr::type::get<Engine>(), "perform", hits);
    QStringList found;
    for (const auto& h : hits)
        found << h.path;
    same("\"search all\" agrees with the filter", found.join(","), "thrust,rpm,position");
}

static void testPins()
{
    printf("\n-- the pinned properties --\n");
    QTemporaryDir dir;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    rpe::TypeBridge::registerTypes<Engine>();
    flecs::world world;
    auto ent = world.entity("Unit_1").set<Engine>({});
    const auto id = static_cast<qulonglong>(ent.id());
    rpe::EcsMirror mirror;
    mirror.attach(&world);
    rpe::PinnedPropertiesWidget w;
    w.show();
    w.setMirror(&mirror);
    for (const char* path : { "thrust", "mode", "alerts", "position", "position.x", "temps.[1]", "readings.{inlet}.value", "label", "reserve" })
        w.pin(id, "Unit_1", "Engine", path);
    const auto pump = [&] {
        for (int i = 0; i < 3; ++i)
        {
            world.progress(0.016f);
            w.pollNow();
            QApplication::processEvents();
        }
    };
    auto* tree = w.findChild<QTreeWidget*>();
    const auto text = [&](const char* path) {
        QTreeWidgetItem* r = pintest::row(tree, QString::fromLatin1(path));
        return r ? r->text(1) : QStringLiteral("<no row>");
    };
    same("waiting: no lone unit", text("Engine.thrust"), QStringLiteral("\u2026"));
    pump();
    same("a unit", text("Engine.thrust"), "12.5 kN");
    same("a label", text("Engine.mode"), "Automatic landing");
    same("a struct as a whole", text("Engine.position"), "{1, 2, 3} m");
    same("...a field of it: the struct's unit", text("Engine.position.x"), "1 m");
    same("an element: the array's", text("Engine.temps.[1]"), "21 degC");
    same("a named element's value", text("Engine.readings.inlet"), "3.5 bar");
    same("text has none", text("Engine.label"), "left");
    same("an empty optional has none", text("Engine.reserve"), "(none)");

    const QModelIndex idx = pintest::index(tree, pintest::row(tree, "Engine.thrust"));
    auto* dlg = pintest::delegate(tree);
    QWidget* ed = dlg->createEditor(tree->viewport(), QStyleOptionViewItem(), idx);
    dlg->setEditorData(ed, idx);
    auto* sb = qobject_cast<QDoubleSpinBox*>(ed);
    same("its editor has the unit", sb ? sb->text() : QString(), "12.5000 kN");
    sb->setValue(30);
    dlg->setModelData(ed, tree->model(), idx);
    emit dlg->closeEditor(ed);
    same("the edit shows at once, with it", text("Engine.thrust"), "30 kN");
    pump();
    check("...and is written", ent.get<Engine>().thrust == 30.0);
    delete ed;
    mirror.detach();
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    RPE_REGISTER_OPTIONAL(double);
    RPE_REGISTER_FLAGS(Alert);

    testUnits();
    testSmallNumbers();
    testEnumLabels();
    testCategories();
    testPins();
    printf(g_fails ? "\n%d FAILED\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
