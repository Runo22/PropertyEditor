cmake_minimum_required(VERSION 3.21) # DEPFILE with $<CONFIG>
project(reflect LANGUAGES CXX)

# ── reflectgen, the generator ────────────────────────────────────────────────
# Built here with the rest of the project; needs a libclang, which cmake/Libclang.cmake
# finds (LLVM_ROOT, REFLECT_DOWNLOAD_LIBCLANG).
#
# REFLECTGEN_EXECUTABLE: use a reflectgen that is built already instead.
set(REFLECTGEN_EXECUTABLE "" CACHE FILEPATH "A prebuilt reflectgen; empty: build it here")

if(NOT REFLECTGEN_EXECUTABLE)
    include(cmake/Libclang.cmake)
    reflect_find_libclang(_libclang _libclang_dll)

    add_executable(reflectgen
        src/analyze.cpp
        src/args.cpp
        src/attributes.cpp
        src/common.cpp
        src/emit_registration.cpp
        src/main.cpp
        src/model_json.cpp
        src/parse.cpp
        src/templates.cpp)
    target_compile_features(reflectgen PRIVATE cxx_std_20)
    target_include_directories(reflectgen SYSTEM PRIVATE third_party)
    target_link_libraries(reflectgen PRIVATE ${_libclang})
    # Whatever the project around it switches on is not meant for this tool.
    set_target_properties(reflectgen PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF UNITY_BUILD OFF FOLDER reflect)

    if(MSVC)
        # The DLL stays where it is (src/libclang_dll.cpp).
        file(TO_NATIVE_PATH "${_libclang_dll}" _libclang_dll)
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/gen/libclang_path.h" @ONLY
             CONTENT "#pragma once\n#define REFLECTGEN_LIBCLANG R\"(@_libclang_dll@)\"\n")
        target_include_directories(reflectgen PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
        target_sources(reflectgen PRIVATE src/libclang_dll.cpp src/reflectgen.manifest)
        # (C4702, unreachable code, in inja: a project may build with /W4 /WX.)
        target_compile_options(reflectgen PRIVATE /utf-8 /bigobj /wd4702)
        target_link_options(reflectgen PRIVATE /DELAYLOAD:libclang.dll)
        target_link_libraries(reflectgen PRIVATE delayimp)
    elseif(WIN32)
        add_custom_command(TARGET reflectgen POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_libclang_dll}" "$<TARGET_FILE_DIR:reflectgen>")
    else()
        get_filename_component(_libclang_dir "${_libclang}" DIRECTORY)
        set_target_properties(reflectgen PROPERTIES BUILD_RPATH "${_libclang_dir}")
    endif()
endif()

# ── the runtime ──────────────────────────────────────────────────────────────
# Header-only: reflect/Reflect.h (the macros) and reflect/Runtime.h (what generated
# code calls). A host that only calls reflect::register_std_types() links this.
add_library(reflect_runtime INTERFACE)
add_library(reflect::runtime ALIAS reflect_runtime)
target_include_directories(reflect_runtime INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Linking this makes a target reflect its own folder (cmake/Reflect.cmake).
add_library(reflect_module INTERFACE)
add_library(reflect::module ALIAS reflect_module)
target_link_libraries(reflect_module INTERFACE reflect_runtime)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Reflect.cmake)
