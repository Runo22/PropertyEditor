// ─────────────────────────────────────────────────────────────────────────────
//  rpe demo — exercises all three features:
//    1. ECS browser   : Entities (filtered to Transform) → Components → Properties
//    2. PropertyEditor : standalone, write-back data editing (incl. arrays/enum/
//                        color/file path)
//    3. VariantEditor  : the separate "edit any rttr::variant struct" feature
// ─────────────────────────────────────────────────────────────────────────────
#include <rpe/rpe.h>

#include <QApplication>
#include <QLabel>
#include <QMainWindow>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <rttr/registration.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

// ── Demo types ────────────────────────────────────────────────────────────────
enum class Shape
{
    Circle,
    Square,
    Triangle
};

struct Vec3
{
    double x = 0.0, y = 0.0, z = 0.0;
};

struct Transform
{
    Vec3 position;
    Vec3 rotation;
    double scale = 1.0;
};

struct Material
{
    QColor tint = QColor(200, 120, 60);
    double roughness = 0.5;
    std::string texturePath = "textures/wood.png";
    Shape shape = Shape::Square;
    std::vector<double> weights = { 1.0, 0.5, 0.25 }; // array inside the view
};

struct Physics
{
    Vec3 velocity;
    double mass = 1.0;
    bool isStatic = false;
    std::string tag = "default";
    std::vector<double> forces = { 0.0, -9.8, 0.0 }; // array inside the view
};

// ── RTTR registration (with editor hints) ─────────────────────────────────────
RTTR_REGISTRATION
{
    using namespace rttr;

    registration::enumeration<Shape>("Shape")(
        value("Circle", Shape::Circle),
        value("Square", Shape::Square),
        value("Triangle", Shape::Triangle),
        metadata("Square.DisplayName", "Square (4 sides)"),
        metadata("Triangle.DisplayName", "Triangle (3 sides)"));

    registration::class_<Vec3>("Vec3")
        .property("x", &Vec3::x)
        .property("y", &Vec3::y)
        .property("z", &Vec3::z);

    registration::class_<Transform>("Transform")
        .property("position", &Transform::position)(metadata(rpe::hint::Units, "m"))
        .property("rotation", &Transform::rotation)(metadata(rpe::hint::Units, "\xC2\xB0")) // the degree sign, UTF-8
        .property("scale", &Transform::scale)(
            metadata(rpe::hint::Min, 0.0), metadata(rpe::hint::Max, 100.0), metadata(rpe::hint::Step, 0.1), metadata(rpe::hint::Decimals, 3));

    registration::class_<Material>("Material")
        .property("tint", &Material::tint)(
            metadata(rpe::hint::Editor, rpe::editor::Color), metadata(rpe::hint::Category, "Surface"))
        .property("roughness", &Material::roughness)(
            metadata(rpe::hint::Min, 0.0), metadata(rpe::hint::Max, 1.0), metadata(rpe::hint::Step, 0.05), metadata(rpe::hint::Decimals, 3), metadata(rpe::hint::Category, "Surface"))
        .property("texturePath", &Material::texturePath)(
            metadata(rpe::hint::Editor, rpe::editor::FilePath),
            metadata(rpe::hint::Label, "Texture"), metadata(rpe::hint::Category, "Surface"))
        .property("shape", &Material::shape)
        .property("weights", &Material::weights);

    registration::class_<Physics>("Physics")
        .property("velocity", &Physics::velocity)(metadata(rpe::hint::Units, "m/s"), metadata(rpe::hint::Category, "Motion"))
        .property("mass", &Physics::mass)(metadata(rpe::hint::Min, 0.0), metadata(rpe::hint::Units, "kg"))
        .property("isStatic", &Physics::isStatic)
        .property("tag", &Physics::tag)
        .property("forces", &Physics::forces)(metadata(rpe::hint::Units, "N"), metadata(rpe::hint::Category, "Motion"));
}

// ── Tab 1: ECS browser (only when the flecs layer is built) ───────────────────
// Mirror mode: the world runs on a real simulation THREAD with NO lock in its
// loop. EcsMirror registers a per-frame system that snapshots watched values and
// applies edits on the sim thread; the GUI only reads those snapshots.
#if defined(RPE_WITH_FLECS)
static QWidget* makeEcsTab(QWidget* parent)
{
    static flecs::world world;
    static rpe::EcsMirror mirror;
    static std::atomic<bool> simRunning { true };

    // Register the bridges (void* -> typed instance + value clone). In a plugin
    // build this lives next to each plugin's RTTR registration.
    rpe::TypeBridge::registerTypes<Transform, Physics, Material>();

    static auto player = world.entity("Player");
    static auto enemy = world.entity("Enemy");
    static auto noXform = world.entity("AudioBus"); // no Transform → filtered out

    player.set<Transform>({ { 1, 2, 0 }, {}, 1.0 });
    player.set<Physics>({ { 0.5, 0, 0 }, 70.0, false, "player", { 0, -9.8, 0 } });
    player.set<Material>({});

    enemy.set<Transform>({ { -5, 0, 0 }, { 0, 45, 0 }, 1.5 });
    enemy.set<Physics>({ { -1, 0, 0 }, 90.0, false, "enemy", { 0, -9.8, 0 } });

    noXform.set<Physics>({});

    // Default (System) mode: zero integration — the mirror registers a per-frame
    // task that defers the snapshot to frame-end, so the multi-threaded pipeline
    // never stalls for it. The GUI only needs ~60 Hz, so cap the pump rate; on an
    // uncapped sim the snapshot then runs 60x/sec no matter how fast progress() is.
    mirror.attach(&world);
    mirror.setMaxPumpRateHz(60.0);

    auto* browser = new rpe::EntityComponentBrowser(parent);
    browser->setMirror(&mirror); // instead of setWorld — GUI never touches world

    // All options live in one Settings struct (filter, layout, editing, …).
    rpe::EntityComponentBrowser::Settings st = browser->settings();
    st.layout = rpe::EntityComponentBrowser::Layout::Vertical; // UE-style sidebar
    st.requiredComponent = QStringLiteral("Transform");        // entity-list filter
    st.requiredComponentEnabled = true;
    st.allowComponentEditing = true; // show the "+"/"×" component controls
    browser->setSettings(st);

    // Simulation thread: NO mutex around the loop.
    static std::thread simThread([] {
        double t = 0.0;
        while (simRunning.load(std::memory_order_relaxed))
        {
            if (auto* tc = player.try_get_mut<Transform>())
            {
                t += 0.02;
                tc->position.x = std::sin(t) * 5.0;
                tc->position.y = std::cos(t) * 2.0;
            }
            if (auto* pc = enemy.try_get_mut<Physics>())
            {
                pc->velocity.x = std::cos(t) * 3.0;
                pc->mass = 90.0 + std::sin(t);
            }
            world.progress(0.016f); // mirror snapshots at frame-end, on this thread
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, [] {
        simRunning.store(false, std::memory_order_relaxed);
        if (simThread.joinable())
        {
            simThread.join();
        }
        mirror.detach();
    });

    return browser;
}
#endif // RPE_WITH_FLECS

// ── Tab 2: standalone write-back editor ────────────────────────────────────────
static QWidget* makePropertyEditorTab(QWidget* parent)
{
    auto* container = new QWidget(parent);
    auto* layout = new QVBoxLayout(container);

    auto* label = new QLabel(
        QObject::tr("Write-back editor for a Material (edits modify the object; "
                    "arrays, enum, color and file-path editors included)."),
        container);
    label->setWordWrap(true);
    layout->addWidget(label);

    static Material material;
    auto* editor = new rpe::PropertyEditor(container);
    editor->editObject(material); // bind + WriteBack + provider in one call
    editor->expandAll();
    layout->addWidget(editor, 1);
    return container;
}

// ── Tab 3: VariantEditor (separate feature) ────────────────────────────────────
static QWidget* makeVariantTab(QWidget* parent)
{
    auto* container = new QWidget(parent);
    auto* layout = new QVBoxLayout(container);

    auto* label = new QLabel(QObject::tr("Independent feature: edit an arbitrary "
                                         "rttr::variant struct."),
                             container);
    label->setWordWrap(true);
    layout->addWidget(label);

    auto* ve = new rpe::VariantEditor(container);
    ve->setVariant(rttr::variant(Transform { { 3, 4, 5 }, { 10, 20, 30 }, 2.0 }));
    layout->addWidget(ve, 1);

    auto* echo = new QLabel(container);
    layout->addWidget(echo);
    QObject::connect(ve, &rpe::VariantEditor::valueChanged, [echo](const QString& path, const rttr::variant&) {
        echo->setText(QObject::tr("Edited: %1").arg(path));
    });
    return container;
}

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("rpe demo"));

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("RTTR Property Editor \u2014 Demo"));
    window.resize(1080, 680);

    auto* tabs = new QTabWidget(&window);
#if defined(RPE_WITH_FLECS)
    tabs->addTab(makeEcsTab(tabs), QStringLiteral("ECS Browser"));
#endif
    tabs->addTab(makePropertyEditorTab(tabs), QStringLiteral("Property Editor"));
    tabs->addTab(makeVariantTab(tabs), QStringLiteral("Variant Editor"));
    window.setCentralWidget(tabs);
    window.show();
    return app.exec();
}
