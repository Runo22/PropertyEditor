# A project the way a user would write one: plugins that join with one line, rules of
# its own. Needs nothing but a compiler (no RTTR, flecs or Qt), so project_test.cmake
# can configure and build it many times. CASE adds a mistake that must be reported.
cmake_minimum_required(VERSION 3.21)
project(reflect_project_test CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CASE "" CACHE STRING "which mistake to make")
set(REFLECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "the reflect folder")

add_subdirectory(${REFLECT_DIR} reflect)

# A generator of the project's own, for every header of the targets that ask for it ...
reflect_add_rule(settings TEMPLATE codegen/settings.inja OUTPUT .settings.cpp VARS "store=Store")
# ... with a suffix of any kind ...
reflect_add_rule(fields TEMPLATE codegen/fields.inja OUTPUT _fields.cpp)
# ... one that writes a header, included as "<path>/<Name>.names.h" ...
reflect_add_rule(names TEMPLATE codegen/names.inja OUTPUT .names.h)
# ... one that runs once per target ...
reflect_add_rule(inventory TEMPLATE codegen/inventory.inja OUTPUT inventory.cpp PER_TARGET)
# ... and a script over the JSON model.
reflect_add_rule(report COMMAND ${CMAKE_COMMAND} -P codegen/report.cmake OUTPUT report.txt)

# A header every source sees first, and one that another target writes before anything parses.
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/generated/units.h
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/codegen/units.h.in ${CMAKE_BINARY_DIR}/generated/units.h
    DEPENDS codegen/units.h.in VERBATIM)
add_custom_target(units DEPENDS ${CMAKE_BINARY_DIR}/generated/units.h)
include_directories(${CMAKE_BINARY_DIR}/generated)

reflect_set_defaults(EXCLUDE "/ignored_[^/]*$" PREINCLUDE shared/prelude.h DEPENDS units)

add_subdirectory(plugins/alpha)
add_subdirectory(plugins/beta)
add_subdirectory(plugins/recorder)
add_subdirectory(app)

foreach(_t alpha beta nested recorder app)
    if(MSVC)
        target_compile_options(${_t} PRIVATE /FI${CMAKE_CURRENT_SOURCE_DIR}/shared/prelude.h)
    else()
        target_compile_options(${_t} PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/shared/prelude.h)
    endif()
    add_dependencies(${_t} units)
endforeach()

if(CASE STREQUAL "two_owners") # the same folder claimed twice
    add_library(twin MODULE plugins/beta/beta.cpp)
    reflect_generate(twin DIRS plugins/beta)
elseif(CASE STREQUAL "no_owner") # REFLECT in a folder nobody scans
    include_directories(shared)
elseif(CASE STREQUAL "static_library")
    add_subdirectory(cases/static)
elseif(CASE STREQUAL "unknown_rule")
    add_library(gamma MODULE plugins/beta/beta.cpp)
    reflect_generate(gamma DIRS app RULES nosuchrule)
elseif(CASE STREQUAL "unknown_option")
    add_library(gamma MODULE plugins/beta/beta.cpp)
    reflect_generate(gamma FOLDERS app)
endif()

# For project_test.cmake, whatever folder the generator puts it in.
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/app_$<CONFIG>.txt CONTENT "$<TARGET_FILE:app>")
