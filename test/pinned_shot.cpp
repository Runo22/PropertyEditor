// Renders the watch list (PinnedPropertiesWidget) under rpe::darkStyleSheet() to
// PNGs for review, fed live through the mirror:
//   <prefix>_by_entity.png        — By entity, two entities, auto-pins + a pin
//   <prefix>_by_entity_narrow.png — the same in a narrow dock
//   <prefix>_one_entity.png       — the usual case: one entity
//   <prefix>_side_by_side.png     — Side by side (a value column per entity)
//   <prefix>_rules.png            — the Auto-pins… dialog
//   <prefix>_grid_menu.png        — the property grid's menu on a value
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>
#include <rpe/ecs/EntityComponentBrowser.h>
#include <rpe/ecs/PinnedPropertiesWidget.h>
#include <rpe/gui/DarkStyle.h>
#include <rpe/gui/PropertyEditor.h>
#include <rpe/gui/PropertyModel.h>

#include <rttr/registration.h>

#include <QApplication>
#include <QDialog>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QTemporaryDir>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QTreeView>

#include <functional>

struct FlightData
{
    double calibrated_airspeed = 0.0;
    double altitude = 0.0;
    double mach = 0.0;
};
struct ExtU_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T
{
    double dFlaperonR_deg = 0.0;
    double dFlaperonL_deg = 0.0;
};
struct ExtY_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T
{
    double nz_g = 1.0;
};

RTTR_REGISTRATION
{
    rttr::registration::class_<FlightData>("FlightData")
        .property("calibrated_airspeed", &FlightData::calibrated_airspeed)
        .property("altitude", &FlightData::altitude)
        .property("mach", &FlightData::mach);
    using U = ExtU_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T;
    rttr::registration::class_<U>("ExtU_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T")
        .property("dFlaperonR_deg", &U::dFlaperonR_deg)
        .property("dFlaperonL_deg", &U::dFlaperonL_deg);
    using Y = ExtY_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T;
    rttr::registration::class_<Y>("ExtY_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T").property("nz_g", &Y::nz_g);
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    const QString prefix = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("pinned");
    QTemporaryDir dir; // never touch the user's settings
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

    using U = ExtU_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T;
    using Y = ExtY_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T;
    rpe::TypeBridge::registerTypes<FlightData, U, Y>();
    flecs::world world;
    auto jet1 = world.entity("Hurjet B0_R_11_3_V_1_12_FCS_16_1").set<FlightData>({ 312.47, 4520.0, 0.512 }).set<U>({ -2.31, -2.28 }).set<Y>({ 1.02 });
    auto jet2 = world.entity("Hurjet B0_R_11_3_V_1_12_FCS_16_2").set<FlightData>({ 298.10, 4610.5, 0.498 }).set<U>({ -1.95, -1.97 }).set<Y>({ 0.98 });

    rpe::EcsMirror mirror;
    mirror.attach(&world);
    const QString style = rpe::darkStyleSheet();

    rpe::PinnedPropertiesWidget w;
    w.setStyleSheet(style + QStringLiteral(" rpe--PinnedPropertiesWidget { background: #1b1e22; }"));
    w.setAttribute(Qt::WA_StyledBackground);
    w.setTitleVisible(false);
    w.setMirror(&mirror);
    w.setAutoPins({ { "FlightData", "calibrated_airspeed", "" },
                    { "FlightData", "altitude", "" },
                    { "FlightData", "mach", "" },
                    { "ExtU_HURJET_*_T", "dFlaperonR_deg", "" },
                    { "ExtU_HURJET_*_T", "dFlaperonL_deg", "" } });
    w.pin(jet1.id(), "Hurjet B0_R_11_3_V_1_12_FCS_16_1", "ExtY_HURJET_B0_R_11_3_V_1_12_FCS_16_1_T", "nz_g");
    const auto settle = [&] {
        for (int i = 0; i < 30; ++i)
        {
            world.progress(0.016f);
            w.pollNow();
            QCoreApplication::processEvents();
            QThread::msleep(15);
        }
    };
    const auto shot = [&](QWidget* widget, int width, int height, const char* name) {
        widget->resize(width, height);
        widget->show();
        settle();
        widget->grab().save(prefix + QStringLiteral("_") + QString::fromLatin1(name) + QStringLiteral(".png"));
    };
    settle();
    shot(&w, 560, 560, "by_entity");
    shot(&w, 340, 560, "by_entity_narrow");
    w.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
    shot(&w, 640, 330, "side_by_side");
    w.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::ByEntity);
    jet2.destruct();
    shot(&w, 560, 330, "one_entity");

    // The rules dialog (modal: grab it from inside its event loop).
    QTimer::singleShot(300, [&] {
        if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
        {
            d->grab().save(prefix + QStringLiteral("_rules.png"));
            d->reject();
        }
    });
    w.editAutoPins();

    // The property grid's menu on a value row.
    rpe::EntityComponentBrowser browser;
    browser.setStyleSheet(style);
    browser.setMirror(&mirror);
    browser.setPinnedPropertiesWidget(&w);
    browser.resize(900, 600);
    browser.show();
    browser.selectEntity(jet1);
    settle();
    if (auto* comps = browser.componentList()->findChild<QListWidget*>())
    {
        for (int i = 0; i < comps->count(); ++i)
            if (comps->item(i)->text().startsWith(QStringLiteral("FlightData")))
                comps->setCurrentRow(i);
    }
    settle();
    auto* view = browser.propertyEditor()->view();
    QModelIndex idx;
    std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
        for (int r = 0; r < view->model()->rowCount(parent) && !idx.isValid(); ++r)
        {
            const QModelIndex i = view->model()->index(r, 0, parent);
            if (i.data(rpe::PropertyPathRole).toString() == QStringLiteral("mach"))
                idx = i;
            walk(i);
        }
    };
    walk({});
    if (idx.isValid())
    {
        const QRect rowRect = view->visualRect(idx).united(view->visualRect(idx.siblingAtColumn(1)));
        const QPoint pos = view->visualRect(idx).center();
        QTimer::singleShot(0, [&] {
            if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
            {
                const QPixmap menuPix = m->grab();
                QPixmap area = view->viewport()->grab(rowRect.adjusted(0, -4, 0, 4));
                QPixmap out(std::max(area.width(), 140 + menuPix.width()), area.height() + menuPix.height() + 8);
                out.setDevicePixelRatio(menuPix.devicePixelRatio());
                out.fill(QColor(0x1b, 0x1e, 0x22));
                QPainter p(&out);
                p.drawPixmap(0, 0, area);
                p.drawPixmap(140, area.height() / area.devicePixelRatio() + 4, menuPix);
                p.end();
                out.save(prefix + QStringLiteral("_grid_menu.png"));
                m->close();
            }
        });
        QMetaObject::invokeMethod(browser.propertyEditor(), "_onContextMenu", Qt::DirectConnection, Q_ARG(QPoint, pos));
    }
    mirror.detach();
    return 0;
}
