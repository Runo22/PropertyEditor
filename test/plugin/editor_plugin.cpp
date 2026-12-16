// An "editor" plugin: rpe_gui linked into a module the host loads and unloads.
// It shows a PinnedPropertiesWidget that saves its settings to an INI file,
// then the host unloads the module before Qt itself shuts down.
#include <rpe/ecs/PinnedPropertiesWidget.h>

#if defined(_WIN32)
#define RPE_TEST_EXPORT extern "C" __declspec(dllexport)
#else
#define RPE_TEST_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// Creates the widget, changes what it saves, deletes it (it saves then).
RPE_TEST_EXPORT void rpe_test_editor_run(const char* iniPath, int sideBySide)
{
    auto* w = new rpe::PinnedPropertiesWidget;
    w->setSettingsFile(QString::fromUtf8(iniPath));
    w->setViewMode(sideBySide ? rpe::PinnedPropertiesWidget::ViewMode::SideBySide
                              : rpe::PinnedPropertiesWidget::ViewMode::ByEntity);
    delete w;
}
