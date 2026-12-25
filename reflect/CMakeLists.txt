cmake_minimum_required(VERSION 3.21) # DEPFILE with $<CONFIG>
project(reflect LANGUAGES CXX)

# ── reflectgen, the generator ────────────────────────────────────────────────
# Only needs the libclang C API. On Windows the official LLVM installer ships it:
# <LLVM>/include/clang-c, <LLVM>/lib/libclang.lib, <LLVM>/bin/libclang.dll.
# Point LLVM_ROOT at the install if it is not in the default location.
#
# REFLECTGEN_EXECUTABLE: use a reflectgen that is built already instead, so the
# machine needs no LLVM headers and libraries (it must sit next to its libclang).
set(REFLECTGEN_EXECUTABLE "" CACHE FILEPATH "A prebuilt reflectgen; empty: build it here")

if(NOT REFLECTGEN_EXECUTABLE)
    set(LLVM_ROOT "" CACHE PATH "LLVM install prefix (contains include/clang-c and lib/libclang)")

    file(GLOB _llvm_linux_roots /usr/lib/llvm-*)
    set(_llvm_hints ${LLVM_ROOT} "$ENV{LLVM_ROOT}" "C:/Program Files/LLVM" ${_llvm_linux_roots} /usr/local/opt/llvm)

    find_path(LIBCLANG_INCLUDE_DIR clang-c/Index.h HINTS ${_llvm_hints} PATH_SUFFIXES include)
    find_library(LIBCLANG_LIBRARY NAMES libclang clang HINTS ${_llvm_hints} PATH_SUFFIXES lib)
    if(NOT LIBCLANG_INCLUDE_DIR OR NOT LIBCLANG_LIBRARY)
        message(FATAL_ERROR
            "reflect needs libclang to parse headers. Install LLVM (Windows: the official LLVM installer; "
            "Debian/Ubuntu: libclang-dev) and set LLVM_ROOT if it is not found, or point REFLECTGEN_EXECUTABLE at a "
            "reflectgen that is built already.")
    endif()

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
    target_include_directories(reflectgen SYSTEM PRIVATE third_party ${LIBCLANG_INCLUDE_DIR})
    target_link_libraries(reflectgen PRIVATE ${LIBCLANG_LIBRARY})
    # Whatever the project around it switches on is not meant for this tool.
    set_target_properties(reflectgen PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF UNITY_BUILD OFF FOLDER reflect)

    if(WIN32)
        # libclang.dll must sit next to reflectgen.exe.
        get_filename_component(_llvm_prefix "${LIBCLANG_INCLUDE_DIR}" DIRECTORY)
        find_file(LIBCLANG_DLL libclang.dll HINTS "${_llvm_prefix}/bin" REQUIRED)
        add_custom_command(TARGET reflectgen POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LIBCLANG_DLL}" "$<TARGET_FILE_DIR:reflectgen>")
        if(MSVC)
            # utf-8 literals; and a header without REFLECT is answered without ever
            # loading the 100 MB DLL.
            target_compile_options(reflectgen PRIVATE /utf-8 /bigobj)
            target_sources(reflectgen PRIVATE src/reflectgen.manifest)
            target_link_options(reflectgen PRIVATE /DELAYLOAD:libclang.dll)
            target_link_libraries(reflectgen PRIVATE delayimp)
        endif()
    else()
        get_filename_component(_libclang_dir "${LIBCLANG_LIBRARY}" DIRECTORY)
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
