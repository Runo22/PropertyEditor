// Values the grid must not mangle: a number out of its field's range is refused (not
// wrapped), an integer editor stops at what the type can hold, a flags editor keeps
// the bits it has no box for, and a type that contains itself (a linked list, a tree
// node) gets a finite schema.
#include <rpe/core/EditorHints.h>
#include <rpe/core/PropertySearch.h>
#include <rpe/core/RttrBridge.h>
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/EntityComponentBrowser.h>
#include <rpe/gui/EditorWidgets.h>
#include <rpe/gui/PropertyEditor.h>
#include <rpe/gui/PropertyModel.h>
#include <rpe/gui/VariantEditorFactory.h>

#include <rttr/registration.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QMouseEvent>
#include <QLineEdit>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QThread>
#include <QTimer>
#include <QTreeView>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

static int g_fails = 0;
static void check(const char* name, bool ok)
{
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    std::fflush(stdout);
    if (!ok)
        ++g_fails;
}

struct Numbers
{
    uint8_t u8 = 7;
    int8_t i8 = 7;
    char ch = 7;
    int16_t i16 = 7;
    uint16_t u16 = 7;
    int32_t i32 = 7;
    uint32_t u32 = 7;
    int64_t i64 = 7;
    uint64_t u64 = 7;
    long long ll = 7;
    unsigned long long ull = 7;
    float f = 7.f;
};

struct Wheel
{
    double load = 1.5;
};
struct Slot // a named element with a field of its own besides the value
{
    std::string name;
    int count = 0;
    double weight = 0;
};
struct Cart
{
    std::shared_ptr<Wheel> spare = std::make_shared<Wheel>();
    std::map<std::string, int> stock { { "apple", 3 }, { "pear", 4 } };
    std::vector<Slot> bins { { "left", 1, 2.5 }, { "right", 2, 3.5 } };
};

struct ListNode // contains itself, through a raw and a smart pointer
{
    int value = 1;
    ListNode* next = nullptr;
    std::shared_ptr<ListNode> child;
};
struct Holder
{
    int tag = 5;
    ListNode first;
};

struct Part
{
    int load = 1;
};
struct Bag
{
    std::map<std::string, int> byName { { "front.left", 1 }, { "rear", 2 } };
    std::map<std::string, uint8_t> small { { "a", 1 } };
    std::vector<std::shared_ptr<Part>> parts { std::make_shared<Part>() };
    std::vector<ListNode*> nodes;
};

RTTR_REGISTRATION
{
    rttr::registration::class_<Wheel>("Wheel").property("load", &Wheel::load);
    rttr::registration::class_<Slot>("Slot").property("name", &Slot::name).property("count", &Slot::count).property("weight", &Slot::weight);
    rttr::registration::class_<Cart>("Cart").property("spare", &Cart::spare).property("stock", &Cart::stock).property("bins", &Cart::bins);
    using namespace rttr;
    registration::class_<Numbers>("Numbers")
        .property("u8", &Numbers::u8)
        .property("i8", &Numbers::i8)
        .property("ch", &Numbers::ch)
        .property("i16", &Numbers::i16)
        .property("u16", &Numbers::u16)
        .property("i32", &Numbers::i32)
        .property("u32", &Numbers::u32)
        .property("i64", &Numbers::i64)
        .property("u64", &Numbers::u64)
        .property("ll", &Numbers::ll)
        .property("ull", &Numbers::ull)
        .property("f", &Numbers::f);
    registration::class_<ListNode>("ListNode")
        .property("value", &ListNode::value)
        .property("next", &ListNode::next)
        .property("child", &ListNode::child);
    registration::class_<Holder>("Holder").property("tag", &Holder::tag).property("first", &Holder::first);
    registration::class_<Part>("Part").property("load", &Part::load);
    registration::class_<Bag>("Bag")
        .property("byName", &Bag::byName)
        .property("small", &Bag::small)
        .property("parts", &Bag::parts)
        .property("nodes", &Bag::nodes);
}

template <class T>
static bool refused(Numbers& n, const char* field, T& member, const rttr::variant& value)
{
    member = 7;
    const bool wrote = rpe::bridge::setValueByPath(rttr::instance(n), QString::fromLatin1(field), value);
    if (wrote || member != T(7))
        std::printf("    %s: wrote=%d, now %lld\n", field, int(wrote), static_cast<long long>(member));
    return !wrote && member == T(7);
}

template <class T>
static bool stored(Numbers& n, const char* field, T& member, const rttr::variant& value, T expected)
{
    member = 7;
    const bool wrote = rpe::bridge::setValueByPath(rttr::instance(n), QString::fromLatin1(field), value);
    if (!wrote || member != expected)
        std::printf("    %s: wrote=%d, now %lld\n", field, int(wrote), static_cast<long long>(member));
    return wrote && member == expected;
}

static void testRanges()
{
    Numbers n;
    using V = rttr::variant;
    check("300 into uint8 is refused", refused(n, "u8", n.u8, V(300)));
    check("-1 into uint8 is refused", refused(n, "u8", n.u8, V(-1)));
    check("200 into int8 is refused", refused(n, "i8", n.i8, V(200)));
    check("300 into char is refused", refused(n, "ch", n.ch, V(300)));
    check("70000 into int16 is refused", refused(n, "i16", n.i16, V(70000)));
    check("-70000 into int16 is refused", refused(n, "i16", n.i16, V(-70000)));
    check("70000 into uint16 is refused", refused(n, "u16", n.u16, V(70000)));
    check("2^40 into int32 is refused", refused(n, "i32", n.i32, V(int64_t(1) << 40)));
    check("5000000000 into uint32 is refused", refused(n, "u32", n.u32, V(uint64_t(5000000000ull))));
    check("-1 into uint32 is refused", refused(n, "u32", n.u32, V(-1)));
    check("-1 into uint64 is refused", refused(n, "u64", n.u64, V(-1)));
    check("-1 into unsigned long long is refused", refused(n, "ull", n.ull, V(-1)));
    check("2^63 (unsigned) into int64 is refused", refused(n, "i64", n.i64, V(uint64_t(1) << 63)));
    check("2^63 (unsigned) into long long is refused", refused(n, "ll", n.ll, V(uint64_t(1) << 63)));
    check("1e300 (double) into int32 is refused", refused(n, "i32", n.i32, V(1e300)));

    // What fits still goes in — the ends of each range, from the types editors make.
    check("255 into uint8", stored<uint8_t>(n, "u8", n.u8, V(255), 255));
    check("-128 into int8", stored<int8_t>(n, "i8", n.i8, V(-128), -128));
    check("32767 into int16", stored<int16_t>(n, "i16", n.i16, V(32767), 32767));
    check("65535 into uint16", stored<uint16_t>(n, "u16", n.u16, V(65535), 65535));
    check("int32 min", stored<int32_t>(n, "i32", n.i32, V(int64_t(std::numeric_limits<int32_t>::min())), std::numeric_limits<int32_t>::min()));
    check("uint32 max", stored<uint32_t>(n, "u32", n.u32, V(uint64_t(4294967295ull)), 4294967295u));
    check("int64 min", stored<int64_t>(n, "i64", n.i64, V(std::numeric_limits<int64_t>::min()), std::numeric_limits<int64_t>::min()));
    check("uint64 max", stored<uint64_t>(n, "u64", n.u64, V(std::numeric_limits<uint64_t>::max()), std::numeric_limits<uint64_t>::max()));
    check("long long from int64", stored<long long>(n, "ll", n.ll, V(int64_t(-9)), -9));
    check("unsigned long long max", stored<unsigned long long>(n, "ull", n.ull, V(std::numeric_limits<uint64_t>::max()), std::numeric_limits<unsigned long long>::max()));
    check("int into float", stored<float>(n, "f", n.f, V(3), 3.f));
    check("double into int32", stored<int32_t>(n, "i32", n.i32, V(12.0), 12));
}

static bool spinRange(rttr::type t, const rpe::varedit::EditorHints& hints, int lo, int hi)
{
    std::unique_ptr<QWidget> w(rpe::varedit::makeEditor(t, QString(), hints, nullptr));
    auto* sb = qobject_cast<QSpinBox*>(w.get());
    if (sb && (sb->minimum() != lo || sb->maximum() != hi || sb->singleStep() < 1))
        std::printf("    %s: %d \u2026 %d step %d\n", t.get_name().to_string().c_str(), sb->minimum(), sb->maximum(), sb->singleStep());
    return sb && sb->minimum() == lo && sb->maximum() == hi && sb->singleStep() >= 1;
}

static void testSpinBoxes()
{
    rpe::varedit::EditorHints none;
    check("uint8 spin box: 0 \u2026 255", spinRange(rttr::type::get<uint8_t>(), none, 0, 255));
    check("int8 spin box: -128 \u2026 127", spinRange(rttr::type::get<int8_t>(), none, -128, 127));
    check("int16 spin box", spinRange(rttr::type::get<int16_t>(), none, -32768, 32767));
    check("uint16 spin box", spinRange(rttr::type::get<uint16_t>(), none, 0, 65535));
    check("int spin box", spinRange(rttr::type::get<int>(), none, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));

    rpe::varedit::EditorHints wide;
    wide.min = -1e12;
    wide.max = 1e12;
    wide.step = 0.25;
    check("hints past the type: its own ends, step 1", spinRange(rttr::type::get<int>(), wide, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    check("... for uint8 too", spinRange(rttr::type::get<uint8_t>(), wide, 0, 255));

    rpe::varedit::EditorHints percent;
    percent.min = 0;
    percent.max = 100;
    percent.step = 5;
    check("hints inside the type are kept", spinRange(rttr::type::get<uint8_t>(), percent, 0, 100));
}

static void clickRow(rpe::FlagsEditor& ed, int row)
{
    const QRect r = ed.view()->visualRect(ed.model()->index(row, 0));
    QMouseEvent rel(QEvent::MouseButtonRelease, r.center(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(ed.view()->viewport(), &rel);
}

static void testFlags()
{
    rpe::FlagsEditor ed;
    ed.resize(200, 24);
    ed.setFlags({ { "None", 0 }, { "Fire", 1 }, { "Ice", 2 }, { "Poison", 4 }, { "All", 7 } });
    ed.show();
    ed.showPopup();
    QApplication::processEvents();

    ed.setBits(0x100 | 1);
    check("a bit with no name is kept", ed.bits() == (0x100 | 1));
    clickRow(ed, 1); // + Ice
    check("... when another flag is switched on", ed.bits() == (0x100 | 3));
    clickRow(ed, 0); // - Fire
    check("... and off", ed.bits() == (0x100 | 2));

    ed.setBits(7);
    clickRow(ed, 1); // - Ice, with the umbrella "All" checked too
    check("switching a member off takes the umbrella flag off", ed.bits() == 5);
    clickRow(ed, 3); // + All
    check("the umbrella flag switches its members on", ed.bits() == 7);
    clickRow(ed, 3); // - All
    check("... and off", ed.bits() == 0);
    ed.setBits(3);
    clickRow(ed, 2);
    check("the last member checks the umbrella", ed.bits() == 7
              && ed.model()->index(3, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked);
    ed.hidePopup();
}

static void testRecursiveTypes()
{
    Holder h;
    ListNode second;
    second.value = 2;
    h.first.next = &second;
    h.first.child = std::make_shared<ListNode>();
    h.first.child->value = 3;

    rpe::PropertyModel m;
    m.bindType(rttr::type::get<Holder>());
    m.refresh(rttr::instance(h));
    check("a self-referencing type builds a schema", m.rowCount() == 2);
    check("its first level is there", m.indexForPath("first.value").isValid());
    check("... and the next one", m.indexForPath("first.next.value").isValid()
              && m.indexForPath("first.next.value").siblingAtColumn(1).data().toString() == "2");
    check("... through a shared_ptr too", m.indexForPath("first.child.value").isValid()
              && m.indexForPath("first.child.value").siblingAtColumn(1).data().toString() == "3");
}

static void testPaths()
{
    using rpe::bridge::splitPath;
    check("plain path", splitPath("a.b.[0].c") == QStringList({ "a", "b", "[0]", "c" }));
    check("a key with a dot is one segment", splitPath("m.[front.left].x") == QStringList({ "m", "[front.left]", "x" }));
    check("a name with a dot too", splitPath("s.{front.left}.value") == QStringList({ "s", "{front.left}", "value" }));
    check("a key ending in brackets", splitPath("m.[a[1]].x") == QStringList({ "m", "[a[1]]", "x" }));
    check("an open bracket is an ordinary segment", splitPath("m.[a.b") == QStringList({ "m", "[a", "b" }));

    Bag b;
    const rttr::instance obj(b);
    check("read through a dotted key", rpe::bridge::getValueByPath(obj, "byName.[front.left]").to_int() == 1);
    check("write through a dotted key",
          rpe::bridge::setValueByPath(obj, "byName.[front.left]", rttr::variant(9)) && b.byName["front.left"] == 9);
    check("a map value out of range is refused, the key stays",
          !rpe::bridge::setValueByPath(obj, "small.[a]", rttr::variant(300)) && b.small.size() == 1 && b.small["a"] == 1);
    check("a field of an element held by shared_ptr is written",
          rpe::bridge::setValueByPath(obj, "parts.[0].load", rttr::variant(5)) && b.parts[0]->load == 5);
    b.parts[0].reset();
    check("... an empty one refuses", !rpe::bridge::setValueByPath(obj, "parts.[0].load", rttr::variant(5)));
    check("... and reads as no value", !rpe::bridge::getValueByPath(obj, "parts.[0].load").is_valid());

    // A cycle through an array of pointers: the rows end, whatever the data does.
    ListNode a;
    a.next = &a;
    b.nodes = { &a, nullptr };
    rpe::PropertyModel m;
    m.bindType(rttr::type::get<Bag>());
    m.refresh(rttr::instance(b));
    check("a cycle in the data ends", m.indexForPath("nodes.[0].next.value").isValid());
    std::vector<rpe::PropertyHit> hits;
    rpe::searchProperties(rttr::instance(a), rttr::type::get<ListNode>(), "value", hits);
    check("the search ends in a cycle too", !hits.empty() && hits.size() < 20);
}

static void testWideLineEdit()
{
    const auto typed = [](rttr::type t, const char* text) {
        std::unique_ptr<QWidget> w(rpe::varedit::makeEditor(t, QString(), {}, nullptr));
        qobject_cast<QLineEdit*>(w.get())->setText(QString::fromLatin1(text));
        return rpe::varedit::readEditorData(w.get(), t);
    };
    check("5000000000 typed for a uint32: no value", !typed(rttr::type::get<uint32_t>(), "5000000000").is_valid());
    check("4294967295 is fine", typed(rttr::type::get<uint32_t>(), "4294967295").to_uint64() == 4294967295ull);
    check("uint64 max is fine", typed(rttr::type::get<uint64_t>(), "18446744073709551615").to_uint64() == std::numeric_limits<uint64_t>::max());
    check("int64 min is fine", typed(rttr::type::get<int64_t>(), "-9223372036854775808").to_int64() == std::numeric_limits<int64_t>::min());
}

// A grid row's text by property path, "?" if there is no such row.
static QString shown(rpe::EntityComponentBrowser& b, const QString& path)
{
    auto* model = b.propertyEditor()->model();
    const QModelIndex i = model->indexForPath(path);
    return i.isValid() ? i.siblingAtColumn(1).data().toString() : QStringLiteral("?");
}

static void testMirrorValues()
{
    rpe::TypeBridge::registerType<Cart>();
    rpe::TypeBridge::setNamedElement<Slot>("name", "count");
    flecs::world world;
    auto e = world.entity("Cart").set<Cart>({});
    rpe::EcsMirror mirror;
    mirror.attach(&world, rpe::EcsMirror::PumpMode::Manual);
    rpe::EntityComponentBrowser browser;
    browser.setMirror(&mirror);
    browser.resize(700, 600);
    browser.show();
    const auto waitFor = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 300 && !done(); ++i)
        {
            mirror.pump();
            QApplication::processEvents();
            QThread::msleep(5);
        }
        return done();
    };
    auto* view = browser.propertyEditor()->findChild<QTreeView*>();
    check("the mirrored pointee is shown", waitFor([&] {
              view->expandAll();
              return shown(browser, "spare.load") == "1.5" && shown(browser, "stock.[pear]") == "4";
          }));

    auto kept = e.get<Cart>().spare;
    e.get_mut<Cart>().spare.reset();
    check("the pointer went null: its field goes blank, not stale",
          waitFor([&] { return shown(browser, "spare.load").isEmpty(); }));
    kept->load = 1.5; // the same value as before
    e.get_mut<Cart>().spare = kept;
    check("... and shows again when it's back", waitFor([&] { return shown(browser, "spare.load") == "1.5"; }));

    // While filtering, a named element's own fields are still followed.
    browser.propertyEditor()->setFilterText("weight");
    check("a field inside a named element is mirrored while filtering",
          waitFor([&] { return shown(browser, "bins.[1].weight") == "3.5"; }));
    bool settled = false; // the browser has told the mirror which rows it shows now
    QTimer::singleShot(400, [&] { settled = true; });
    waitFor([&] { return settled; });
    e.get_mut<Cart>().bins[1].weight = 9.25;
    check("... and keeps up with the simulation", waitFor([&] { return shown(browser, "bins.[1].weight") == "9.25"; }));
    mirror.detach();
}

// Filtering opens every row; clearing the filter puts each back as it was.
static void testFilterKeepsExpansion()
{
    rpe::TypeBridge::setNamedElement<Slot>("name", "count");
    Cart cart;
    rpe::PropertyEditor ed;
    ed.editObject(cart);
    ed.resize(400, 400);
    ed.show();
    auto* view = ed.view();
    const auto row = [&](const char* path) {
        return static_cast<QSortFilterProxyModel*>(view->model())->mapFromSource(ed.model()->indexForPath(path));
    };
    view->collapse(row("spare"));
    view->expand(row("bins.[1]"));
    ed.setFilterText("weight");
    check("filtering opens the rows with a match", view->isExpanded(row("bins.[0]")));
    ed.setFilterText("load");
    check("... a closed one too", view->isExpanded(row("spare")));
    ed.setFilterText(QString());
    check("filter cleared: a row closed before is closed again", !view->isExpanded(row("spare")));
    check("... one opened before is still open", view->isExpanded(row("bins")) && view->isExpanded(row("bins.[1]")));
    check("... one the filter opened is closed", !view->isExpanded(row("bins.[0]")));

    ed.setFilterText("weight");
    view->collapse(row("bins.[1]")); // the user's own click, while filtering
    ed.setFilterText(QString());
    check("closed by hand while filtering: stays closed", !view->isExpanded(row("bins.[1]")));

    ed.setFilterText("load");
    ed.editObject(cart); // bound anew under the filter: nothing noted for these rows
    ed.setFilterText(QString());
    check("bound while filtering: the top level is open afterwards", view->isExpanded(row("bins")) && view->isExpanded(row("spare")));
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    testRanges();
    testSpinBoxes();
    testFlags();
    testRecursiveTypes();
    testPaths();
    testWideLineEdit();
    testMirrorValues();
    testFilterKeepsExpansion();
    std::printf(g_fails == 0 ? "ALL PASS\n" : "%d FAILED\n", g_fails);
    return g_fails == 0 ? 0 : 1;
}
