# Libclang.cmake — finds the libclang that reflectgen parses headers with.
#
# Only the library itself is needed: the headers of its C API, which has been stable for
# many years, are in third_party/clang-c. On Windows the libclang.dll of Visual Studio
# will do ("C++ Clang tools for Windows" in its installer) and so will that of an LLVM
# install; if there is neither, it is downloaded.
#
# reflect_find_libclang(<library> <dll>): the library to link with and, on Windows, the
# DLL behind it.

set(LLVM_ROOT "" CACHE PATH "The LLVM to take libclang from; empty: look for one")
set(REFLECT_DOWNLOAD_LIBCLANG AUTO CACHE STRING
    "Windows: download libclang (30 MB, from nuget.org)? AUTO: if no LLVM is found; ON: always; OFF: never")
set_property(CACHE REFLECT_DOWNLOAD_LIBCLANG PROPERTY STRINGS AUTO ON OFF)

set(_REFLECT_LLVM_NEEDED 16)

# libclang.dll in one of the folders, from an LLVM that is new enough; "" if there is none.
function(_reflect_pick_libclang out)
    foreach(_bin IN LISTS ARGN)
        if(EXISTS "${_bin}/libclang.dll")
            file(GLOB _version LIST_DIRECTORIES TRUE RELATIVE "${_bin}/../lib/clang" "${_bin}/../lib/clang/[0-9]*")
            list(SORT _version COMPARE NATURAL ORDER DESCENDING)
            if("${_version}" MATCHES "^([0-9]+)")
                if(CMAKE_MATCH_1 LESS _REFLECT_LLVM_NEEDED)
                    message(STATUS "reflect: not using ${_bin}: it is LLVM ${CMAKE_MATCH_1}, and ${_REFLECT_LLVM_NEEDED} is needed")
                    continue()
                endif()
            endif()
            set(${out} "${_bin}/libclang.dll" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out} "" PARENT_SCOPE)
endfunction()

# Why it failed in <error>; "" if <out> is there.
function(_reflect_download_libclang arch out error)
    set(_version 22.1.8)
    set(_sha256_x64 676b4aa346bc793af2fa05d80a9933825202ba65f71230417d5f0bb191dc3662)
    set(_sha256_arm64 510d3cd3c9801895776766a3b5dd768e9058859aca78c7c4cf7920337d81e710)
    string(TOLOWER "${arch}" _arch)
    set(${out} "" PARENT_SCOPE)
    set(${error} "" PARENT_SCOPE)
    if(NOT DEFINED _sha256_${_arch})
        set(${error} "there is no libclang ${_version} for ${arch}" PARENT_SCOPE)
        return()
    endif()
    set(_base "${FETCHCONTENT_BASE_DIR}")
    if(NOT _base)
        set(_base "${CMAKE_BINARY_DIR}/_deps")
    endif()
    set(_dir "${_base}/libclang-${_version}-${_arch}")
    set(_dll "runtimes/win-${_arch}/native/libclang.dll")
    if(NOT EXISTS "${_dir}/${_dll}")
        set(_name libclang.runtime.win-${_arch})
        set(_url "https://api.nuget.org/v3-flatcontainer/${_name}/${_version}/${_name}.${_version}.nupkg")
        message(STATUS "reflect: no LLVM found, downloading libclang ${_version}: ${_url}")
        file(REMOVE_RECURSE "${_dir}.part")
        file(DOWNLOAD "${_url}" "${_dir}.part/package.zip" STATUS _status TLS_VERIFY ON)
        list(GET _status 0 _code)
        if(_code)
            file(REMOVE_RECURSE "${_dir}.part")
            list(GET _status 1 _status)
            set(${error} "downloading ${_url} failed: ${_status}" PARENT_SCOPE)
            return()
        endif()
        file(SHA256 "${_dir}.part/package.zip" _sha256)
        if(NOT _sha256 STREQUAL _sha256_${_arch})
            file(REMOVE_RECURSE "${_dir}.part")
            set(${error} "${_url} is not the file it should be (SHA256 ${_sha256})" PARENT_SCOPE)
            return()
        endif()
        file(ARCHIVE_EXTRACT INPUT "${_dir}.part/package.zip" DESTINATION "${_dir}.part" PATTERNS ${_dll} LICENSE.TXT)
        file(REMOVE "${_dir}.part/package.zip")
        file(REMOVE_RECURSE "${_dir}")
        file(RENAME "${_dir}.part" "${_dir}") # whole or not at all
    endif()
    set(${out} "${_dir}/${_dll}" PARENT_SCOPE)
endfunction()

function(_reflect_find_libclang_windows library dll)
    set(_arch "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}") # reflectgen's own: x64, ARM64, X86
    if(NOT _arch)
        set(_arch x64)
    endif()
    set(_root "${LLVM_ROOT}")
    if(NOT _root)
        set(_root "$ENV{LLVM_ROOT}")
    endif()
    set(_error "")
    if(_root)
        file(TO_CMAKE_PATH "${_root}" _root)
        _reflect_pick_libclang(_dll "${_root}/bin" "${_root}")
        if(NOT _dll)
            message(FATAL_ERROR "reflect: LLVM_ROOT is ${_root}, but there is no bin/libclang.dll of LLVM "
                                "${_REFLECT_LLVM_NEEDED} or newer in it")
        endif()
    elseif(NOT REFLECT_DOWNLOAD_LIBCLANG STREQUAL "ON")
        # Visual Studio's first: it is made for the standard library that comes with it.
        set(_vs "Llvm/${_arch}/bin")
        if(_arch STREQUAL "X86")
            set(_vs "Llvm/bin")
        endif()
        file(TO_CMAKE_PATH "$ENV{ProgramFiles}" _programs)
        file(TO_CMAKE_PATH "$ENV{VCINSTALLDIR}" _vc)
        set(_places)
        if(CMAKE_CXX_COMPILER MATCHES "^(.*/VC/Tools)/(MSVC|Llvm)/")
            list(APPEND _places "${CMAKE_MATCH_1}/${_vs}")
        endif()
        if(_vc)
            list(APPEND _places "${_vc}/Tools/${_vs}")
        endif()
        list(APPEND _places "${_programs}/LLVM/bin")
        file(GLOB _others LIST_DIRECTORIES TRUE "${_programs}/Microsoft Visual Studio/*/*/VC/Tools/${_vs}")
        list(SORT _others COMPARE NATURAL ORDER DESCENDING)
        _reflect_pick_libclang(_dll ${_places} ${_others})
    endif()
    if(NOT _dll AND NOT REFLECT_DOWNLOAD_LIBCLANG STREQUAL "OFF")
        _reflect_download_libclang("${_arch}" _dll _error)
    endif()
    if(NOT _dll)
        message(FATAL_ERROR
            "reflect needs a libclang.dll (LLVM ${_REFLECT_LLVM_NEEDED} or newer, ${_arch}) to parse headers. ${_error}\n"
            "Any one of these will do:\n"
            "  - Visual Studio Installer > Modify > Individual components > C++ Clang Compiler for Windows\n"
            "  - winget install LLVM.LLVM\n"
            "  - -DLLVM_ROOT=<an LLVM, or the folder of a libclang.dll>\n"
            "  - -DREFLECTGEN_EXECUTABLE=<a reflectgen.exe that is built already>")
    endif()
    get_filename_component(_dll "${_dll}" ABSOLUTE)
    message(STATUS "reflect: using ${_dll}")
    set(${dll} "${_dll}" PARENT_SCOPE)

    if(NOT MSVC)
        set(${library} "${_dll}" PARENT_SCOPE) # MinGW links with the DLL itself
        return()
    endif()
    # The import library, from the list of what reflectgen calls.
    set(_def "${CMAKE_CURRENT_SOURCE_DIR}/third_party/clang-c/libclang.def")
    set(_lib "${CMAKE_CURRENT_BINARY_DIR}/libclang.lib")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_def}")
    if("${_def}" IS_NEWER_THAN "${_lib}")
        execute_process(COMMAND "${CMAKE_AR}" /nologo "/def:${_def}" /machine:${_arch} "/out:${_lib}"
                        RESULT_VARIABLE _failed OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
        if(_failed)
            message(FATAL_ERROR "reflect: ${CMAKE_AR} could not make ${_lib}:\n${_output}")
        endif()
    endif()
    set(${library} "${_lib}" PARENT_SCOPE)
endfunction()

function(reflect_find_libclang library dll)
    if(WIN32)
        _reflect_find_libclang_windows(_library _dll)
        set(${library} "${_library}" PARENT_SCOPE)
        set(${dll} "${_dll}" PARENT_SCOPE)
        return()
    endif()
    file(GLOB _installed LIST_DIRECTORIES TRUE /usr/lib/llvm-* /usr/lib64/llvm* /opt/homebrew/opt/llvm /usr/local/opt/llvm)
    list(SORT _installed COMPARE NATURAL ORDER DESCENDING) # the newest one first
    find_library(LIBCLANG_LIBRARY NAMES clang HINTS ${LLVM_ROOT} "$ENV{LLVM_ROOT}" ${_installed} PATH_SUFFIXES lib)
    if(NOT LIBCLANG_LIBRARY)
        message(FATAL_ERROR
            "reflect needs libclang (LLVM ${_REFLECT_LLVM_NEEDED} or newer) to parse headers. Install it (Debian/Ubuntu: "
            "libclang-dev) and set LLVM_ROOT if it is not found, or point REFLECTGEN_EXECUTABLE at a reflectgen that is "
            "built already.")
    endif()
    set(${library} "${LIBCLANG_LIBRARY}" PARENT_SCOPE)
    set(${dll} "" PARENT_SCOPE)
endfunction()
