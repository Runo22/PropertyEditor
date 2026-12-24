cmake_minimum_required(VERSION 3.21)
project(rpe LANGUAGES CXX)

# ── Options ──────────────────────────────────────────────────────────────────
option(RPE_WITH_FLECS      "Build the flecs ECS integration layer" ON)
option(RPE_BUILD_DEMO      "Build the demo/test application"       ON)
option(RPE_USE_SYSTEM_DEPS "Resolve rttr/flecs via find_package instead of FetchContent" OFF)
# flecs MUST be one shared instance when the world crosses a DLL/plugin boundary
# (host owns the world, plugin inspects it). Default to shared; set OFF only for
# a single-binary build.
option(RPE_FLECS_SHARED    "Build/link flecs as a shared library (DLL)" ON)
# The same goes for RTTR: linked statically, every DLL and the executable get a
# type registry of their own on Windows — a type registered in one isn't known to
# rpe_core, and rttr::type::get<double>() in the executable isn't the library's
# "double" (values show as type names). OFF only for a single-binary build.
option(RPE_RTTR_SHARED     "Build the fetched RTTR as a shared library (DLL)" ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# A static RTTR/flecs would be linked into the SHARED rpe_core: everything is PIC.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ── Qt ───────────────────────────────────────────────────────────────────────
find_package(Qt5 5.12 REQUIRED COMPONENTS Core Widgets Gui)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# ── Dependencies ─────────────────────────────────────────────────────────────
# Resolution order (integration-friendly):
#   1. Targets already defined by the parent project (add_subdirectory embed).
#   2. find_package, when RPE_USE_SYSTEM_DEPS is ON.
#   3. FetchContent fallback (standalone build).
include(FetchContent)

# RTTR (reflection). NOTE: the static target RTTR::Core_Lib only exists when
# BUILD_STATIC is ON, the shared one (RTTR::Core) when BUILD_RTTR_DYNAMIC is.
if(NOT TARGET RTTR::Core_Lib AND NOT TARGET RTTR::Core)
    if(RPE_USE_SYSTEM_DEPS)
        find_package(rttr CONFIG REQUIRED)
    else()
        FetchContent_Declare(rttr
            GIT_REPOSITORY https://github.com/rttrorg/rttr.git
            GIT_TAG        v0.9.6
            GIT_SHALLOW    TRUE)
        if(RPE_RTTR_SHARED)
            set(BUILD_RTTR_DYNAMIC ON  CACHE BOOL "" FORCE)
            set(BUILD_STATIC       OFF CACHE BOOL "" FORCE)
        else()
            set(BUILD_RTTR_DYNAMIC OFF CACHE BOOL "" FORCE)
            set(BUILD_STATIC       ON  CACHE BOOL "" FORCE)
        endif()
        set(BUILD_UNIT_TESTS   OFF CACHE BOOL "" FORCE)
        set(BUILD_EXAMPLES     OFF CACHE BOOL "" FORCE)
        set(BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
        set(BUILD_INSTALLER    OFF CACHE BOOL "" FORCE)
        set(BUILD_PACKAGE      OFF CACHE BOOL "" FORCE)
        set(BUILD_WITH_STATIC_RUNTIME_LIBS OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(rttr)
        if(WIN32 AND TARGET rttr_core)
            # Windows looks for a DLL next to the executable: put it where
            # rpe_core's goes, not into RTTR's own bin directory.
            if(CMAKE_RUNTIME_OUTPUT_DIRECTORY)
                set(_rpe_dll_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
            else()
                set(_rpe_dll_dir "${CMAKE_CURRENT_BINARY_DIR}")
            endif()
            set_target_properties(rttr_core PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_rpe_dll_dir}")
        endif()
    endif()
endif()
if(TARGET RTTR::Core_Lib)
    set(RPE_RTTR_TARGET RTTR::Core_Lib)
else()
    set(RPE_RTTR_TARGET RTTR::Core)
endif()
if(WIN32 AND RPE_RTTR_TARGET STREQUAL "RTTR::Core_Lib")
    message(STATUS "rpe: RTTR is linked statically - on Windows the executable and "
                   "each DLL then have their own type registry (see docs/pitfalls.md)")
endif()

if(RPE_WITH_FLECS)
    if(NOT TARGET flecs::flecs AND NOT TARGET flecs::flecs_static)
        if(RPE_USE_SYSTEM_DEPS)
            find_package(flecs CONFIG REQUIRED)
        else()
            FetchContent_Declare(flecs
                GIT_REPOSITORY https://github.com/SanderMertens/flecs.git
                GIT_TAG        v4.2.0
                GIT_SHALLOW    TRUE)
            if(RPE_FLECS_SHARED)
                set(FLECS_SHARED ON  CACHE BOOL "" FORCE)
                set(FLECS_STATIC OFF CACHE BOOL "" FORCE)
            else()
                set(FLECS_SHARED OFF CACHE BOOL "" FORCE)
                set(FLECS_STATIC ON  CACHE BOOL "" FORCE)
            endif()
            FetchContent_MakeAvailable(flecs)
        endif()
    endif()
    # Prefer the shared target — a single flecs instance across DLL boundaries.
    if(TARGET flecs::flecs)
        set(RPE_FLECS_TARGET flecs::flecs)
    else()
        set(RPE_FLECS_TARGET flecs::flecs_static)
    endif()
endif()

# ── rpe_core ─────────────────────────────────────────────────────────────────
# SHARED so the host and every plugin link ONE TypeBridge (and one RTTR) — the
# single-registry guarantee a plugin architecture needs. Depends only on QtCore/
# QtGui + RTTR, so a plugin can link this alone (no Widgets/flecs) just to
# register its component types.
set(RPE_CORE_SOURCES
    src/core/PropertyNode.cpp
    src/core/TypeRenderer.cpp
    src/core/RttrBridge.cpp
    src/core/RttrVariantWrapper.cpp
    src/core/TypeBridge.cpp
    src/core/TypeRelease.cpp
    src/core/PropertySearch.cpp
    src/core/ReadOnly.cpp
    src/core/OptionalSupport.cpp
    src/core/FlagsSupport.cpp
    src/core/NamedElement.cpp
    src/core/Log.cpp)

add_library(rpe_core SHARED ${RPE_CORE_SOURCES})
add_library(rpe::core ALIAS rpe_core)
target_include_directories(rpe_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(rpe_core PUBLIC Qt5::Core Qt5::Gui ${RPE_RTTR_TARGET})
set_target_properties(rpe_core PROPERTIES
    WINDOWS_EXPORT_ALL_SYMBOLS ON   # export everything on MSVC without annotations
    CXX_VISIBILITY_PRESET default)

# ── rpe_gui ──────────────────────────────────────────────────────────────────
# The widgets (Qt) + optional flecs ECS layer. Host links this.
set(RPE_GUI_SOURCES
    src/gui/PropertyModel.cpp
    src/gui/PropertyDelegate.cpp
    src/gui/VariantEditorFactory.cpp
    src/gui/EditorWidgets.cpp
    src/gui/PropertyEditor.cpp
    src/gui/VariantEditor.cpp
    src/gui/DarkStyle.cpp
    # Q_OBJECT headers listed so AUTOMOC processes them (separate include/ tree).
    include/rpe/gui/PropertyModel.h
    include/rpe/gui/PropertyDelegate.h
    include/rpe/gui/EditorWidgets.h
    include/rpe/gui/PropertyEditor.h
    include/rpe/gui/VariantEditor.h)

if(RPE_WITH_FLECS)
    list(APPEND RPE_GUI_SOURCES
        src/ecs/EntityListWidget.cpp
        src/ecs/ComponentListWidget.cpp
        src/ecs/EntityComponentBrowser.cpp
        src/ecs/PinnedPropertiesWidget.cpp
        src/ecs/EcsMirror.cpp
        src/ecs/MirrorChannel.cpp
        src/ecs/ComponentScan.cpp
        src/ecs/HealthCheck.cpp
        src/ecs/RowActions.cpp
        resources/rpe_resources.qrc
        include/rpe/ecs/EntityListWidget.h
        include/rpe/ecs/ComponentListWidget.h
        include/rpe/ecs/ComponentRegistry.h
        include/rpe/ecs/EntityComponentBrowser.h
        include/rpe/ecs/PinnedPropertiesWidget.h)
endif()

add_library(rpe_gui STATIC ${RPE_GUI_SOURCES})
add_library(rpe::gui ALIAS rpe_gui)
add_library(rpe::rpe ALIAS rpe_gui)   # backward-compatible umbrella name
target_link_libraries(rpe_gui PUBLIC rpe_core Qt5::Widgets)

if(RPE_WITH_FLECS)
    target_link_libraries(rpe_gui PUBLIC ${RPE_FLECS_TARGET})
    target_compile_definitions(rpe_gui PUBLIC RPE_WITH_FLECS)
endif()

foreach(_t rpe_core rpe_gui)
    if(MSVC)
        # /utf-8: source files are UTF-8; without this MSVC decodes them with the
        # local ANSI codepage and non-ASCII string literals ("…", "›") turn into
        # mojibake ("â€¦", "â€º") in the UI.
        target_compile_options(${_t} PRIVATE /W4 /MP /permissive- /utf-8)
        target_compile_definitions(${_t} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    else()
        target_compile_options(${_t} PRIVATE -Wall -Wextra)
    endif()
endforeach()

# ── Demo / test app ──────────────────────────────────────────────────────────
if(RPE_BUILD_DEMO)
    add_executable(rpe_demo test/main.cpp)
    target_link_libraries(rpe_demo PRIVATE rpe_gui)
endif()

if(RPE_WITH_FLECS AND RPE_BUILD_DEMO)
    add_executable(rpe_fs_path_test test/fs_path_test.cpp)
    target_link_libraries(rpe_fs_path_test PRIVATE rpe_gui)

    add_executable(rpe_array_mirror_test test/array_mirror_test.cpp)
    target_link_libraries(rpe_array_mirror_test PRIVATE rpe_gui)

    add_executable(rpe_list_sort_test test/list_sort_test.cpp)
    target_link_libraries(rpe_list_sort_test PRIVATE rpe_gui)

    add_executable(rpe_filter_test test/filter_test.cpp)
    target_link_libraries(rpe_filter_test PRIVATE rpe_gui)

    add_executable(rpe_select_entity_test test/select_entity_test.cpp)
    target_link_libraries(rpe_select_entity_test PRIVATE rpe_gui)

    add_executable(rpe_writeback_test test/writeback_test.cpp)
    target_link_libraries(rpe_writeback_test PRIVATE rpe_gui)

    add_executable(rpe_variant_editor_test test/variant_editor_test.cpp)
    target_link_libraries(rpe_variant_editor_test PRIVATE rpe_gui)

    add_executable(rpe_scan_budget_test test/scan_budget_test.cpp)
    target_link_libraries(rpe_scan_budget_test PRIVATE rpe_gui)

    add_executable(rpe_tags_pairs_test test/tags_pairs_test.cpp)
    target_link_libraries(rpe_tags_pairs_test PRIVATE rpe_gui)

    add_executable(rpe_pinned_test test/pinned_test.cpp)
    target_link_libraries(rpe_pinned_test PRIVATE rpe_gui)

    add_executable(rpe_pin_pair_test test/pin_pair_test.cpp)
    target_link_libraries(rpe_pin_pair_test PRIVATE rpe_gui)

    add_executable(rpe_pair_add_test test/pair_add_test.cpp)
    target_link_libraries(rpe_pair_add_test PRIVATE rpe_gui)

    add_executable(rpe_search_arrays_test test/search_arrays_test.cpp)
    target_link_libraries(rpe_search_arrays_test PRIVATE rpe_gui)

    add_executable(rpe_hidden_pins_test test/hidden_pins_test.cpp)
    target_link_libraries(rpe_hidden_pins_test PRIVATE rpe_gui)

    add_executable(rpe_array_pin_test test/array_pin_test.cpp)
    target_link_libraries(rpe_array_pin_test PRIVATE rpe_gui)

    add_executable(rpe_auto_pin_test test/auto_pin_test.cpp)
    target_link_libraries(rpe_auto_pin_test PRIVATE rpe_gui)
    # Reads tools/toml2pins/test/sample_expected.txt: the converter's output parses.
    target_compile_definitions(rpe_auto_pin_test PRIVATE RPE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

    add_executable(rpe_array_ops_test test/array_ops_test.cpp)
    target_link_libraries(rpe_array_ops_test PRIVATE rpe_gui)

    add_executable(rpe_named_element_test test/named_element_test.cpp)
    target_link_libraries(rpe_named_element_test PRIVATE rpe_gui)

    add_executable(rpe_decimal_input_test test/decimal_input_test.cpp)
    target_link_libraries(rpe_decimal_input_test PRIVATE rpe_gui)

    add_executable(rpe_plugin_unload_test test/plugin_unload_test.cpp)
    target_link_libraries(rpe_plugin_unload_test PRIVATE rpe_gui)

    # A REAL DLL/.so unload (plugin_unload_test only unregisters). SharedHealth is
    # owned by a never-unloaded common module; the plugin is loaded/unloaded at run
    # time. Hidden visibility gives every module its own RTTR statics on Linux too,
    # as every DLL has on Windows — otherwise the unload hazard can't show up here.
    add_library(rpe_test_shared_components SHARED test/plugin_module_unload_common.cpp)
    target_link_libraries(rpe_test_shared_components PRIVATE rpe_core)
    add_library(rpe_test_unload_plugin MODULE test/plugin_module_unload_plugin.cpp)
    target_link_libraries(rpe_test_unload_plugin PRIVATE rpe_core)
    set_target_properties(rpe_test_shared_components rpe_test_unload_plugin PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    add_executable(rpe_plugin_module_unload_test test/plugin_module_unload_test.cpp)
    target_link_libraries(rpe_plugin_module_unload_test PRIVATE
        rpe_core rpe_test_shared_components ${CMAKE_DL_LIBS})
    target_compile_definitions(rpe_plugin_module_unload_test PRIVATE
        RPE_TEST_PLUGIN_PATH="$<TARGET_FILE:rpe_test_unload_plugin>")
    add_dependencies(rpe_plugin_module_unload_test rpe_test_unload_plugin)

    add_executable(rpe_remove_flow_test test/remove_flow_test.cpp)
    target_link_libraries(rpe_remove_flow_test PRIVATE rpe_gui)

    add_executable(rpe_entity_delete_test test/entity_delete_test.cpp)
    target_link_libraries(rpe_entity_delete_test PRIVATE rpe_gui)

    add_executable(rpe_context_actions_test test/context_actions_test.cpp)
    target_link_libraries(rpe_context_actions_test PRIVATE rpe_gui)

    add_executable(rpe_spawn_prefab_test test/spawn_prefab_test.cpp)
    target_link_libraries(rpe_spawn_prefab_test PRIVATE rpe_gui)

    add_executable(rpe_entity_add_gui_test test/entity_add_gui_test.cpp)
    target_link_libraries(rpe_entity_add_gui_test PRIVATE rpe_gui)

    add_executable(rpe_pair_live_gui_test test/pair_live_gui_test.cpp)
    target_link_libraries(rpe_pair_live_gui_test PRIVATE rpe_gui)

    add_executable(rpe_entity_selection_stability_test test/entity_selection_stability_test.cpp)
    target_link_libraries(rpe_entity_selection_stability_test PRIVATE rpe_gui)

    add_executable(rpe_pinned_view_test test/pinned_view_test.cpp)
    target_link_libraries(rpe_pinned_view_test PRIVATE rpe_gui)

    add_executable(rpe_pin_cleanup_test test/pin_cleanup_test.cpp)
    target_link_libraries(rpe_pin_cleanup_test PRIVATE rpe_gui)

    add_executable(rpe_entity_filter_clear_test test/entity_filter_clear_test.cpp)
    target_link_libraries(rpe_entity_filter_clear_test PRIVATE rpe_gui)

    add_executable(rpe_entity_selection_mirror_test test/entity_selection_mirror_test.cpp)
    target_link_libraries(rpe_entity_selection_mirror_test PRIVATE rpe_gui)

    add_executable(rpe_entity_delete_refresh_test test/entity_delete_refresh_test.cpp)
    target_link_libraries(rpe_entity_delete_refresh_test PRIVATE rpe_gui)

    add_executable(rpe_reset_live_test test/reset_live_test.cpp)
    target_link_libraries(rpe_reset_live_test PRIVATE rpe_gui)

    add_executable(rpe_dark_style_shot test/dark_style_shot.cpp)
    target_link_libraries(rpe_dark_style_shot PRIVATE rpe_gui)

    add_executable(rpe_pinned_shot test/pinned_shot.cpp)
    target_link_libraries(rpe_pinned_shot PRIVATE rpe_gui)

    add_executable(rpe_optional_test test/optional_test.cpp)
    target_link_libraries(rpe_optional_test PRIVATE rpe_gui)

    add_executable(rpe_display_format_test test/display_format_test.cpp)
    target_link_libraries(rpe_display_format_test PRIVATE rpe_core)

    add_executable(rpe_display_hints_test test/display_hints_test.cpp)
    target_link_libraries(rpe_display_hints_test PRIVATE rpe_gui)

    add_executable(rpe_nested_array_update_test test/nested_array_update_test.cpp)
    target_link_libraries(rpe_nested_array_update_test PRIVATE rpe_gui)

    add_executable(rpe_struct_summary_test test/struct_summary_test.cpp)
    target_link_libraries(rpe_struct_summary_test PRIVATE rpe_gui)

    add_executable(rpe_property_copy_test test/property_copy_test.cpp)
    target_link_libraries(rpe_property_copy_test PRIVATE rpe_gui)

    add_executable(rpe_property_copy_shot test/property_copy_shot.cpp)
    target_link_libraries(rpe_property_copy_shot PRIVATE rpe_gui)

    add_executable(rpe_type_support_test test/type_support_test.cpp)
    target_link_libraries(rpe_type_support_test PRIVATE rpe_gui)

    add_executable(rpe_flags_test test/flags_test.cpp)
    target_link_libraries(rpe_flags_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_test test/mirror_test.cpp)
    target_link_libraries(rpe_mirror_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_runtime_attach_test test/mirror_runtime_attach_test.cpp)
    target_link_libraries(rpe_mirror_runtime_attach_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_lifetime_test test/mirror_lifetime_test.cpp)
    target_link_libraries(rpe_mirror_lifetime_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_teardown_test test/mirror_teardown_test.cpp)
    target_link_libraries(rpe_mirror_teardown_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_reattach_test test/mirror_reattach_test.cpp)
    target_link_libraries(rpe_mirror_reattach_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_threaded_test test/mirror_threaded_test.cpp)
    target_link_libraries(rpe_mirror_threaded_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_manual_test test/mirror_manual_test.cpp)
    target_link_libraries(rpe_mirror_manual_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_concurrent_destroy_test test/mirror_concurrent_destroy_test.cpp)
    target_link_libraries(rpe_mirror_concurrent_destroy_test PRIVATE rpe_gui)

    add_executable(rpe_browser_mirror_gui_test test/browser_mirror_gui_test.cpp)
    target_link_libraries(rpe_browser_mirror_gui_test PRIVATE rpe_gui)

    add_executable(rpe_typebridge_test test/typebridge_test.cpp)
    target_link_libraries(rpe_typebridge_test PRIVATE rpe_gui)

    add_executable(rpe_component_edit_test test/component_edit_test.cpp)
    target_link_libraries(rpe_component_edit_test PRIVATE rpe_gui)

    add_executable(rpe_screenshot test/screenshot_tool.cpp)
    target_link_libraries(rpe_screenshot PRIVATE rpe_gui)

    add_executable(rpe_feature_shot test/feature_shot.cpp)
    target_link_libraries(rpe_feature_shot PRIVATE rpe_gui)

    add_executable(rpe_context_menu_shot test/context_menu_shot.cpp)
    target_link_libraries(rpe_context_menu_shot PRIVATE rpe_gui)

    add_executable(rpe_add_button_shot test/add_button_shot.cpp)
    target_link_libraries(rpe_add_button_shot PRIVATE rpe_gui)

    # Dev-only: regenerates resources/icons/*.png (the committed icons the GUI uses).
    add_executable(rpe_makeicons tools/make_icons.cpp)
    target_link_libraries(rpe_makeicons PRIVATE Qt5::Gui)

    add_executable(rpe_rttr_order_test test/rttr_order_test.cpp)
    target_link_libraries(rpe_rttr_order_test PRIVATE rpe_core)

    add_executable(rpe_mirror_bench test/mirror_bench.cpp)
    target_link_libraries(rpe_mirror_bench PRIVATE rpe_gui)

    add_executable(rpe_flecs_naming_test test/flecs_naming_test.cpp)
    target_link_libraries(rpe_flecs_naming_test PRIVATE rpe_gui)

    add_executable(rpe_flecs_rttr_namespace_mismatch_test test/flecs_rttr_namespace_mismatch_test.cpp)
    target_link_libraries(rpe_flecs_rttr_namespace_mismatch_test PRIVATE rpe_gui)

    add_executable(rpe_picker_keys_test test/picker_keys_test.cpp)
    target_link_libraries(rpe_picker_keys_test PRIVATE rpe_gui)

    add_executable(rpe_prefab_group_order_test test/prefab_group_order_test.cpp)
    target_link_libraries(rpe_prefab_group_order_test PRIVATE rpe_gui)

    add_executable(rpe_component_add_tree_test test/component_add_tree_test.cpp)
    target_link_libraries(rpe_component_add_tree_test PRIVATE rpe_gui)

    add_executable(rpe_scan_cost_test test/scan_cost_test.cpp)
    target_link_libraries(rpe_scan_cost_test PRIVATE rpe_gui)

    add_executable(rpe_edit_target_test test/edit_target_test.cpp)
    target_link_libraries(rpe_edit_target_test PRIVATE rpe_gui)

    add_executable(rpe_entity_list_structural_test test/entity_list_structural_test.cpp)
    target_link_libraries(rpe_entity_list_structural_test PRIVATE rpe_gui)

    add_executable(rpe_required_component_match_test test/required_component_match_test.cpp)
    target_link_libraries(rpe_required_component_match_test PRIVATE rpe_gui)

    add_executable(rpe_expansion_memory_test test/expansion_memory_test.cpp)
    target_link_libraries(rpe_expansion_memory_test PRIVATE rpe_gui)

    add_executable(rpe_component_discovery_test test/component_discovery_test.cpp)
    target_link_libraries(rpe_component_discovery_test PRIVATE rpe_gui)

    add_executable(rpe_read_only_test test/read_only_test.cpp)
    target_link_libraries(rpe_read_only_test PRIVATE rpe_gui)

    add_executable(rpe_health_check_test test/health_check_test.cpp)
    target_link_libraries(rpe_health_check_test PRIVATE rpe_gui)

    add_executable(rpe_editor_commit_test test/editor_commit_test.cpp)
    target_link_libraries(rpe_editor_commit_test PRIVATE rpe_gui)

    add_executable(rpe_visual_editors_test test/visual_editors_test.cpp)
    target_link_libraries(rpe_visual_editors_test PRIVATE rpe_gui)

    # A stand-in plugin: a SEPARATE shared library registering hinted types, so the
    # cross-module metadata lookup is exercised for real.
    add_library(rpe_test_hint_plugin SHARED test/plugin/hint_plugin.cpp)
    target_link_libraries(rpe_test_hint_plugin PRIVATE rpe_core)
    add_executable(rpe_plugin_hints_test test/plugin_hints_test.cpp)
    target_link_libraries(rpe_plugin_hints_test PRIVATE rpe_gui rpe_test_hint_plugin)

    # A plugin UNLOADED and reloaded while its component is on screen (dlopen /
    # LoadLibrary at run time — never linked). Built to unload like a Windows DLL:
    # no GCC "unique" symbols (they pin it in memory), hidden visibility (its RTTR
    # registration manager stays its own instead of being interposed by the host's).
    add_library(rpe_test_reload_plugin MODULE test/plugin/reload_plugin.cpp)
    target_link_libraries(rpe_test_reload_plugin PRIVATE rpe_core ${RPE_FLECS_TARGET})
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(rpe_test_reload_plugin PRIVATE -fno-gnu-unique)
    endif()
    set_target_properties(rpe_test_reload_plugin PROPERTIES
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    add_executable(rpe_plugin_reload_test test/plugin_reload_test.cpp)
    target_link_libraries(rpe_plugin_reload_test PRIVATE rpe_gui ${CMAKE_DL_LIBS})
    add_dependencies(rpe_plugin_reload_test rpe_test_reload_plugin)
    target_compile_definitions(rpe_plugin_reload_test PRIVATE
        RPE_RELOAD_PLUGIN_PATH="$<TARGET_FILE:rpe_test_reload_plugin>")

    # rpe::log: the handler, its default, threads, a plugin sharing it, and what
    # the mirror and the pin list report.
    add_library(rpe_test_log_plugin MODULE test/plugin/log_plugin.cpp)
    target_link_libraries(rpe_test_log_plugin PRIVATE rpe_core)
    set_target_properties(rpe_test_log_plugin PROPERTIES
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(rpe_test_log_plugin PRIVATE -fno-gnu-unique) # really unloads
    endif()
    add_executable(rpe_log_unload_test test/log_unload_test.cpp)
    target_link_libraries(rpe_log_unload_test PRIVATE rpe_core)
    add_dependencies(rpe_log_unload_test rpe_test_log_plugin)
    target_compile_definitions(rpe_log_unload_test PRIVATE
        RPE_LOG_PLUGIN_PATH="$<TARGET_FILE:rpe_test_log_plugin>")
    add_executable(rpe_log_test test/log_test.cpp)
    target_link_libraries(rpe_log_test PRIVATE rpe_gui)
    add_dependencies(rpe_log_test rpe_test_log_plugin)
    target_compile_definitions(rpe_log_test PRIVATE
        RPE_LOG_PLUGIN_PATH="$<TARGET_FILE:rpe_test_log_plugin>")

    # rpe_gui inside an "editor" plugin that saves the pinned properties' settings
    # to an INI file and is unloaded before Qt shuts down: Qt's settings cache
    # must not point into the unloaded module at exit.
    # rpe_gui's sources built into the module (not the static library): on Linux
    # they need -fno-gnu-unique, or dlclose keeps the module loaded and the test
    # can't see what Windows' FreeLibrary does.
    add_library(rpe_test_editor_plugin MODULE test/plugin/editor_plugin.cpp ${RPE_GUI_SOURCES})
    target_link_libraries(rpe_test_editor_plugin PRIVATE rpe_core Qt5::Widgets)
    if(RPE_WITH_FLECS)
        target_link_libraries(rpe_test_editor_plugin PRIVATE ${RPE_FLECS_TARGET})
        target_compile_definitions(rpe_test_editor_plugin PRIVATE RPE_WITH_FLECS)
    endif()
    set_target_properties(rpe_test_editor_plugin PROPERTIES
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(rpe_test_editor_plugin PRIVATE -fno-gnu-unique) # really unloads
        # Export only the test's functions: a library symbol it also exported
        # (std's typeinfo) could bind rpe_core to it and keep it loaded.
        target_link_options(rpe_test_editor_plugin PRIVATE
            "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/test/plugin/export_only_rpe_test.map")
    endif()
    add_executable(rpe_editor_unload_test test/editor_unload_test.cpp)
    target_link_libraries(rpe_editor_unload_test PRIVATE Qt5::Widgets)
    add_dependencies(rpe_editor_unload_test rpe_test_editor_plugin)
    target_compile_definitions(rpe_editor_unload_test PRIVATE
        RPE_EDITOR_PLUGIN_PATH="$<TARGET_FILE:rpe_test_editor_plugin>")

    # A pin list the size of a real one (an "@" block of 400 fields, 150 other
    # component types): resolves fully, and prints what it costs.
    add_executable(rpe_pin_scale_test test/pin_scale_test.cpp)
    target_link_libraries(rpe_pin_scale_test PRIVATE rpe_gui)

    add_executable(rpe_preferred_component_test test/preferred_component_test.cpp)
    target_link_libraries(rpe_preferred_component_test PRIVATE rpe_gui)

    add_executable(rpe_review_fixes_test test/review_fixes_test.cpp)
    target_link_libraries(rpe_review_fixes_test PRIVATE rpe_gui)

    add_executable(rpe_value_safety_test test/value_safety_test.cpp)
    target_link_libraries(rpe_value_safety_test PRIVATE rpe_gui)

    add_executable(rpe_component_identity_test test/component_identity_test.cpp)
    target_link_libraries(rpe_component_identity_test PRIVATE rpe_gui)

    add_executable(rpe_mirror_handover_test test/mirror_handover_test.cpp)
    target_link_libraries(rpe_mirror_handover_test PRIVATE rpe_gui)

    add_executable(rpe_search_all_test test/search_all_test.cpp)
    target_link_libraries(rpe_search_all_test PRIVATE rpe_gui)

    add_executable(rpe_type_release_test test/type_release_test.cpp)
    target_link_libraries(rpe_type_release_test PRIVATE rpe_core)

    add_executable(rpe_same_rttr_name_test test/same_rttr_name_test.cpp)
    target_link_libraries(rpe_same_rttr_name_test PRIVATE rpe_gui)

    add_executable(rpe_component_list_view_test test/component_list_view_test.cpp)
    target_link_libraries(rpe_component_list_view_test PRIVATE rpe_gui)

    add_executable(rpe_missing_rttr_props_test test/missing_rttr_props_test.cpp)
    target_link_libraries(rpe_missing_rttr_props_test PRIVATE rpe_gui)

    add_executable(rpe_namespace_carryover_test test/namespace_carryover_test.cpp)
    target_link_libraries(rpe_namespace_carryover_test PRIVATE rpe_gui)

    add_executable(rpe_namespaced_components_gui_test test/namespaced_components_gui_test.cpp)
    target_link_libraries(rpe_namespaced_components_gui_test PRIVATE rpe_gui)
endif()

# ── IDE target organisation ──────────────────────────────────────────────────
# Group every target this project defines under an "rpe" folder in IDEs that
# show a target tree (Visual Studio, Xcode, some Qt Creator/CLion views), so the
# ~30 tests/tools/libs don't clutter the top level. Only targets declared in
# THIS directory are swept — FetchContent's rttr/flecs live in their own
# subdirectories and are left as-is.
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
get_property(_rpe_targets DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
foreach(_t IN LISTS _rpe_targets)
    get_target_property(_ttype ${_t} TYPE)
    if((_ttype STREQUAL "EXECUTABLE" AND NOT _t STREQUAL "rpe_demo") OR _t MATCHES "^rpe_test_")
        # tests, shots, benches and dev tools
        set_target_properties(${_t} PROPERTIES FOLDER "rpe/tests")
    else()
        # rpe_core, rpe_gui, rpe_demo
        set_target_properties(${_t} PROPERTIES FOLDER "rpe")
    endif()
endforeach()
