# Reflect.cmake — runs reflectgen on the headers of your targets and compiles what
# it writes into them. Full documentation: reflect/docs/cmake.md.
#
#   add_subdirectory(reflect)                       # reflectgen, reflect::runtime, this file
#
#   add_library(my_plugin MODULE src/plugin.cpp)
#   target_link_libraries(my_plugin PRIVATE reflect::module)       # that's all: the folder of
#                                                   # this CMakeLists.txt is scanned for REFLECT
#
# or, to say more about one target (instead of linking reflect::module):
#
#   reflect_generate(my_plugin DIRS include src RULES settings)
#
# reflect_generate(<target>
#     [DIRS dir...]          folders to scan, with subfolders (default: the target's own folder)
#     [HEADERS header...]    exactly these headers instead of a scan. Patterns are fine, for
#                            headers that live elsewhere: ../../include/plugins/**/radar*.hpp
#     [EXCLUDE regex...]     headers to leave out; matched against the full path
#     [RULES rule...]        your own generators, see reflect_add_rule
#     [BACKENDS name...]     what to register with: rttr flecs rpe (default: all), or NONE
#     [DEFAULT_FIELDS explicit|all]   fields of a REFLECT type that doesn't say (explicit)
#     [PREINCLUDE header...] headers the target's sources always see first; also precompiled
#                            for parsing, so list heavy ones (<QtWidgets/QtWidgets>)
#     [DEPENDS target|file...]        what must be built before headers can be parsed
#     [SCAN BUILD|CONFIGURE] BUILD (default): every header gets a build step, so the first
#                            REFLECT in a header is picked up by the next build. CONFIGURE:
#                            only headers with REFLECT when CMake runs.
#     [BATCH_SIZE n]         generated files per translation unit (16)
#     [PARSE_PCH ON|OFF]     precompile the forced includes for parsing (ON)
#     [MARKER text])         the REFLECT macro's name, if you renamed it
#
# reflect_set_defaults(<the same options>)          for every target
#
# Relative paths: in reflect_generate from the target's own folder, in the others from
# where they are called.
#
# reflect_add_rule(<name>
#     TEMPLATE file | COMMAND program arg...   a script gets <model.json> <output> appended
#     OUTPUT suffix-or-name  ".settings.cpp" or "_settings.cpp": one file per header; with
#                            PER_TARGET a file name
#     [PER_TARGET]           run once per target, over all its headers (COMMAND always does)
#     [VARS name=value...]   vars.<name> in the template
#     [DEPENDS file...]      more files the output depends on
#     [NO_BATCH])            compile each generated .cpp on its own
#
# A type belongs to ONE module (the exe or a plugin DLL), which registers it and
# takes it back before it is unloaded. So every header has one owner: two targets
# claiming the same header by scanning is an error, and so is a header with REFLECT
# that no target owns (set REFLECT_CHECK_OWNERS to WARNING or OFF to relax that).

include_guard(GLOBAL)
cmake_policy(PUSH)
cmake_policy(VERSION 3.21...3.31) # functions keep the policies they are defined with

set(REFLECT_CHECK_OWNERS ERROR CACHE STRING
    "What to do about a header with REFLECT that no target generates code for: ERROR, WARNING or OFF")
set_property(CACHE REFLECT_CHECK_OWNERS PROPERTY STRINGS ERROR WARNING OFF)

set_property(GLOBAL PROPERTY REFLECT_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}/..")

set(_REFLECT_ONE DEFAULT_FIELDS SCAN BATCH_SIZE PARSE_PCH MARKER)
set(_REFLECT_MULTI DIRS HEADERS EXCLUDE RULES BACKENDS PREINCLUDE DEPENDS)
set_property(GLOBAL PROPERTY REFLECT_ONE_OPTIONS "${_REFLECT_ONE}")
set_property(GLOBAL PROPERTY REFLECT_MULTI_OPTIONS "${_REFLECT_MULTI}")

# ── the commands ─────────────────────────────────────────────────────────────

function(reflect_generate target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "reflect_generate(${target}): there is no such target")
    endif()
    get_target_property(_done ${target} REFLECT_REQUESTED)
    if(_done)
        message(FATAL_ERROR "reflect_generate(${target}): called twice for this target")
    endif()
    set_target_properties(${target} PROPERTIES REFLECT_REQUESTED TRUE)
    _reflect_parse_options("reflect_generate(${target})" RG ${ARGN})
    # The generated code needs the runtime header. Harmless if it is linked already.
    if(NOT RG_BACKENDS STREQUAL "NONE")
        target_link_libraries(${target} PRIVATE reflect::runtime)
    endif()
    # At the end of this directory: by then its subdirectories and every source are known.
    set_property(GLOBAL PROPERTY REFLECT_ARGS_${target} "${ARGN}")
    cmake_language(EVAL CODE "cmake_language(DEFER CALL _reflect_process [[${target}]])")
endfunction()

function(reflect_set_defaults)
    _reflect_parse_options("reflect_set_defaults" RG ${ARGN})
    if(RG_DIRS OR RG_HEADERS)
        message(FATAL_ERROR "reflect_set_defaults: DIRS and HEADERS belong to one target: use reflect_generate")
    endif()
    # Files are meant relative to here, not to the folder of each target.
    set(_args)
    foreach(_a IN LISTS ARGN)
        set(_file "${CMAKE_CURRENT_SOURCE_DIR}/${_a}")
        if(NOT IS_ABSOLUTE "${_a}" AND NOT TARGET "${_a}" AND EXISTS "${_file}" AND NOT IS_DIRECTORY "${_file}")
            set(_a "${_file}")
        endif()
        list(APPEND _args "${_a}")
    endforeach()
    set_property(GLOBAL PROPERTY REFLECT_DEFAULTS "${_args}")
endfunction()

function(reflect_add_rule name)
    cmake_parse_arguments(R "PER_TARGET;NO_BATCH" "TEMPLATE;OUTPUT" "COMMAND;VARS;DEPENDS" ${ARGN})
    set(_where "reflect_add_rule(${name})")
    if(R_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "${_where}: unknown argument(s) ${R_UNPARSED_ARGUMENTS}")
    endif()
    if((R_TEMPLATE AND R_COMMAND) OR NOT (R_TEMPLATE OR R_COMMAND))
        message(FATAL_ERROR "${_where}: give either TEMPLATE or COMMAND")
    endif()
    if(NOT R_OUTPUT)
        message(FATAL_ERROR "${_where}: OUTPUT is missing")
    endif()
    if(R_COMMAND)
        set(R_PER_TARGET TRUE) # a script per header would start hundreds of processes
    endif()
    if(NOT R_PER_TARGET AND NOT R_OUTPUT MATCHES "^[._-]")
        message(FATAL_ERROR "${_where}: OUTPUT of a rule that runs per header is a suffix such as .settings.cpp, not "
                            "'${R_OUTPUT}' (or add PER_TARGET)")
    endif()
    get_property(_known GLOBAL PROPERTY REFLECT_RULE_${name}_OUTPUT)
    if(_known)
        message(FATAL_ERROR "${_where}: a rule of that name exists already")
    endif()
    if(R_TEMPLATE)
        get_filename_component(R_TEMPLATE "${R_TEMPLATE}" ABSOLUTE BASE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
        if(NOT EXISTS "${R_TEMPLATE}")
            message(FATAL_ERROR "${_where}: there is no ${R_TEMPLATE}")
        endif()
    endif()
    set(_deps)
    foreach(_d IN LISTS R_DEPENDS)
        if(NOT TARGET ${_d})
            get_filename_component(_d "${_d}" ABSOLUTE BASE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
        endif()
        list(APPEND _deps "${_d}")
    endforeach()
    # Files named in the command are found from any directory, and rerun it when edited.
    set(_command)
    foreach(_a IN LISTS R_COMMAND)
        if(NOT IS_ABSOLUTE "${_a}" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_a}")
            set(_a "${CMAKE_CURRENT_SOURCE_DIR}/${_a}")
            list(APPEND _deps "${_a}")
        endif()
        list(APPEND _command "${_a}")
    endforeach()
    set(R_COMMAND "${_command}")
    set(R_DEPENDS ${_deps})
    foreach(_p TEMPLATE COMMAND OUTPUT PER_TARGET NO_BATCH VARS DEPENDS)
        set_property(GLOBAL PROPERTY REFLECT_RULE_${name}_${_p} "${R_${_p}}")
    endforeach()
endfunction()

# ── options ──────────────────────────────────────────────────────────────────

# <prefix>_<OPTION> in the caller: the given options over the project's defaults.
macro(_reflect_parse_options where prefix)
    get_property(_one GLOBAL PROPERTY REFLECT_ONE_OPTIONS)
    get_property(_multi GLOBAL PROPERTY REFLECT_MULTI_OPTIONS)
    get_property(_defaults GLOBAL PROPERTY REFLECT_DEFAULTS)
    cmake_parse_arguments(_D "" "${_one}" "${_multi}" ${_defaults})
    cmake_parse_arguments(${prefix} "" "${_one}" "${_multi}" ${ARGN})
    if(${prefix}_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "${where}: unknown argument(s) ${${prefix}_UNPARSED_ARGUMENTS}")
    endif()
    foreach(_o IN LISTS _one)
        if(NOT DEFINED ${prefix}_${_o} AND DEFINED _D_${_o})
            set(${prefix}_${_o} "${_D_${_o}}")
        endif()
    endforeach()
    foreach(_o IN ITEMS EXCLUDE RULES PREINCLUDE DEPENDS) # these add up
        set(${prefix}_${_o} ${_D_${_o}} ${${prefix}_${_o}})
        list(REMOVE_DUPLICATES ${prefix}_${_o})
    endforeach()
    if(NOT ${prefix}_BACKENDS)
        set(${prefix}_BACKENDS ${_D_BACKENDS})
    endif()
    if(NOT ${prefix}_BACKENDS)
        set(${prefix}_BACKENDS rttr flecs rpe)
    endif()
    foreach(_o IN LISTS ${prefix}_BACKENDS)
        if(NOT _o MATCHES "^(rttr|flecs|rpe|NONE)$")
            message(FATAL_ERROR "${where}: BACKENDS are rttr, flecs, rpe, or NONE; not '${_o}'")
        endif()
    endforeach()
    if(NOT DEFINED ${prefix}_SCAN)
        set(${prefix}_SCAN BUILD)
    endif()
    if(NOT ${prefix}_SCAN MATCHES "^(CONFIGURE|BUILD)$")
        message(FATAL_ERROR "${where}: SCAN must be BUILD or CONFIGURE, not '${${prefix}_SCAN}'")
    endif()
    if(NOT DEFINED ${prefix}_BATCH_SIZE)
        set(${prefix}_BATCH_SIZE 16)
    endif()
    if(NOT ${prefix}_BATCH_SIZE MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "${where}: BATCH_SIZE must be a positive number, not '${${prefix}_BATCH_SIZE}'")
    endif()
    if(NOT DEFINED ${prefix}_PARSE_PCH)
        set(${prefix}_PARSE_PCH ON)
    endif()
    if(NOT ${prefix}_MARKER)
        set(${prefix}_MARKER REFLECT)
    endif()
    if(${prefix}_DEFAULT_FIELDS AND NOT ${prefix}_DEFAULT_FIELDS MATCHES "^(all|explicit)$")
        message(FATAL_ERROR "${where}: DEFAULT_FIELDS must be all or explicit, not '${${prefix}_DEFAULT_FIELDS}'")
    endif()
endmacro()

# ── finding the headers ──────────────────────────────────────────────────────

# Does CMake directory `dir`, or one below it, define a library or executable
# other than `target`? Its folder then belongs to that one.
function(_reflect_has_other_target dir target out_var)
    set(${out_var} FALSE PARENT_SCOPE)
    get_property(_targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _targets)
        get_target_property(_type ${_t} TYPE)
        if(NOT _t STREQUAL target AND NOT _type STREQUAL "UTILITY")
            set(${out_var} TRUE PARENT_SCOPE)
            return()
        endif()
    endforeach()
    get_property(_subs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(_s IN LISTS _subs)
        _reflect_has_other_target(${_s} ${target} _other)
        if(_other)
            set(${out_var} TRUE PARENT_SCOPE)
            return()
        endif()
    endforeach()
endfunction()

# Every directory CMake has processed or is processing.
function(_reflect_known_dirs dir out_var)
    set(_known "${dir}")
    get_property(_subs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(_s IN LISTS _subs)
        _reflect_known_dirs("${_s}" _more)
        list(APPEND _known ${_more})
    endforeach()
    set(${out_var} ${_known} PARENT_SCOPE)
endfunction()

# Folders inside `dir` that are not this target's: other targets' CMake folders,
# folders with a CMakeLists.txt that is not part of the build, and the build tree.
function(_reflect_foreign_dirs dir target out_var)
    set(_foreign "${CMAKE_BINARY_DIR}")
    _reflect_known_dirs("${CMAKE_SOURCE_DIR}" _known)
    file(GLOB_RECURSE _lists "${dir}/CMakeLists.txt")
    foreach(_l IN LISTS _lists)
        get_filename_component(_d "${_l}" DIRECTORY)
        if(_d STREQUAL dir)
            continue()
        endif()
        set(_other TRUE)
        if(_d IN_LIST _known)
            _reflect_has_other_target("${_d}" ${target} _other)
        endif()
        if(_other)
            list(APPEND _foreign "${_d}")
        endif()
    endforeach()
    set(${out_var} ${_foreign} PARENT_SCOPE)
endfunction()

function(_reflect_scan dir target out_var)
    _reflect_foreign_dirs("${dir}" ${target} _foreign)
    set(_patterns "*.h" "*.hh" "*.hpp" "*.hxx")
    string(FIND "${CMAKE_BINARY_DIR}/" "${dir}/" _build_inside)
    if(_build_inside EQUAL 0)
        # The build tree is in here (a target of the top-level CMakeLists.txt). Go folder
        # by folder: CONFIGURE_DEPENDS would walk through it again on every build.
        list(TRANSFORM _patterns PREPEND "${dir}/" OUTPUT_VARIABLE _globs)
        file(GLOB _found CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE ${_globs})
        file(GLOB _entries LIST_DIRECTORIES TRUE "${dir}/*")
        foreach(_e IN LISTS _entries)
            if(IS_DIRECTORY "${_e}" AND NOT _e IN_LIST _foreign AND NOT _e MATCHES "/\\.[^/]*$")
                list(TRANSFORM _patterns PREPEND "${_e}/" OUTPUT_VARIABLE _globs)
                file(GLOB_RECURSE _more CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE ${_globs})
                list(APPEND _found ${_more})
            endif()
        endforeach()
    else()
        list(TRANSFORM _patterns PREPEND "${dir}/" OUTPUT_VARIABLE _globs)
        file(GLOB_RECURSE _found CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE ${_globs})
    endif()
    set(_keep)
    foreach(_h IN LISTS _found)
        set(_mine TRUE)
        foreach(_f IN LISTS _foreign)
            string(FIND "${_h}" "${_f}/" _at)
            if(_at EQUAL 0)
                set(_mine FALSE)
                break()
            endif()
        endforeach()
        file(RELATIVE_PATH _rel "${dir}" "${_h}")
        if(_mine AND NOT _rel MATCHES "(^|/)\\.") # .git and the like
            list(APPEND _keep "${_h}")
        endif()
    endforeach()
    set(${out_var} ${_keep} PARENT_SCOPE)
endfunction()

# The headers `target` owns: absolute paths, each once, sorted.
macro(_reflect_find_headers target out_var)
    get_target_property(_srcdir ${target} SOURCE_DIR)
    set(_headers)
    set(_expected TRUE)
    if(RG_HEADERS)
        foreach(_h IN LISTS RG_HEADERS)
            get_filename_component(_h "${_h}" ABSOLUTE BASE_DIR "${_srcdir}")
            if(_h MATCHES "[*?]")
                # A pattern may match nothing: the same line can serve every plugin.
                set(_expected FALSE)
                if(_h MATCHES "/\\*\\*/")
                    string(REPLACE "/**/" "/" _h "${_h}")
                    file(GLOB_RECURSE _found CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE "${_h}")
                else()
                    file(GLOB _found CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE "${_h}")
                endif()
                list(FILTER _found INCLUDE REGEX "\\.(h|hh|hpp|hxx)$")
                list(APPEND _headers ${_found})
                continue()
            endif()
            if(NOT EXISTS "${_h}")
                get_source_file_property(_generated "${_h}" TARGET_DIRECTORY ${target} GENERATED)
                if(NOT _generated)
                    message(FATAL_ERROR "reflect_generate(${target}): there is no header ${_h}")
                endif()
            endif()
            list(APPEND _headers "${_h}")
        endforeach()
        set(_how "listed")
    else()
        set(_how "scanned")
        if(NOT RG_DIRS)
            set(RG_DIRS "${_srcdir}")
        endif()
        foreach(_d IN LISTS RG_DIRS)
            get_filename_component(_d "${_d}" ABSOLUTE BASE_DIR "${_srcdir}")
            if(NOT IS_DIRECTORY "${_d}")
                message(FATAL_ERROR "reflect_generate(${target}): there is no folder ${_d}")
            endif()
            _reflect_scan("${_d}" ${target} _found)
            list(APPEND _headers ${_found})
        endforeach()
        # Headers among the target's sources, wherever they are (also generated ones).
        get_target_property(_sources ${target} SOURCES)
        foreach(_s IN LISTS _sources)
            if(_s MATCHES "\\.(h|hh|hpp|hxx)$" AND NOT _s MATCHES "\\$<")
                get_filename_component(_s "${_s}" ABSOLUTE BASE_DIR "${_srcdir}")
                list(APPEND _headers "${_s}")
            endif()
        endforeach()
        list(SORT _headers)
    endif()
    list(REMOVE_DUPLICATES _headers)
    foreach(_e IN LISTS RG_EXCLUDE)
        list(FILTER _headers EXCLUDE REGEX "${_e}")
    endforeach()
    set(${out_var} ${_headers})
endmacro()

# This may go through every header of a large project: READ and FIND are many times
# faster than file(STRINGS ... REGEX), and if() evaluates both sides of an AND, so the
# regular expression has an if() of its own.
function(_reflect_has_marker header marker out_var)
    set(${out_var} FALSE PARENT_SCOPE)
    if(EXISTS "${header}")
        file(READ "${header}" _text)
        string(FIND "${_text}" "${marker}" _at)
        if(NOT _at EQUAL -1)
            if(_text MATCHES "(^|[^A-Za-z0-9_])${marker}[ \t]*\\(")
                set(${out_var} TRUE PARENT_SCOPE)
            endif()
        endif()
    endif()
endfunction()

# Every header has one owner. Only targets that both LIST a header may share it
# (say, the same plugin built twice).
function(_reflect_claim target header how)
    get_property(_owner GLOBAL PROPERTY "REFLECT_OWNER_${header}")
    if(_owner)
        list(GET _owner 0 _other)
        list(GET _owner 1 _other_how)
        if(NOT (how STREQUAL "listed" AND _other_how STREQUAL "listed"))
            message(FATAL_ERROR
                "reflect: ${header}\n  is claimed by both ${_other} and ${target}. A type is registered by one module, so "
                "give the header one owner: reflect_generate(<target> DIRS <its folder>), HEADERS, or EXCLUDE.")
        endif()
    else()
        set_property(GLOBAL PROPERTY "REFLECT_OWNER_${header}" "${target};${how}")
    endif()
endfunction()

# ── one target ───────────────────────────────────────────────────────────────

function(_reflect_process target)
    get_property(_args GLOBAL PROPERTY REFLECT_ARGS_${target})
    _reflect_parse_options("reflect_generate(${target})" RG ${_args})
    get_target_property(_type ${target} TYPE)
    if(NOT RG_BACKENDS STREQUAL "NONE" AND NOT _type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
        message(FATAL_ERROR
            "reflect: ${target} is a ${_type}. Types are registered by the module that owns them, and code in a static "
            "library is dropped by the linker, or duplicated in every DLL that links it. Generate for the exe or the DLL "
            "instead and let it scan this folder too: reflect_generate(<exe or DLL> DIRS . <this folder>). "
            "(BACKENDS NONE runs only your own RULES and is fine here.)")
    endif()

    _reflect_find_headers(${target} _headers)
    get_target_property(_srcdir ${target} SOURCE_DIR)
    get_target_property(_bindir ${target} BINARY_DIR)
    set(_outdir ${_bindir}/reflect_gen/${target})

    set(_depends)
    foreach(_d IN LISTS RG_DEPENDS)
        if(NOT TARGET ${_d})
            get_filename_component(_d "${_d}" ABSOLUTE BASE_DIR "${_srcdir}")
        endif()
        list(APPEND _depends "${_d}")
    endforeach()

    # The tool, and what applies to every header of the target.
    if(TARGET reflectgen)
        set(_tool $<TARGET_FILE:reflectgen>)
        set(_tool_dep reflectgen)
    else()
        find_program(REFLECTGEN_EXECUTABLE reflectgen REQUIRED)
        set(_tool ${REFLECTGEN_EXECUTABLE})
        set(_tool_dep ${REFLECTGEN_EXECUTABLE})
    endif()
    _reflect_write_args(${target} "${_srcdir}" "${_outdir}" "${RG_PREINCLUDE}" _rsp)
    set(_common --target ${target} --marker ${RG_MARKER})
    if(RG_DEFAULT_FIELDS)
        list(APPEND _common --default-fields ${RG_DEFAULT_FIELDS})
    endif()
    set(_register TRUE)
    if(RG_BACKENDS STREQUAL "NONE")
        set(_register FALSE)
    else()
        string(REPLACE ";" "," _be "${RG_BACKENDS}")
        list(APPEND _common --backends ${_be})
    endif()

    # Rules that run with each header, and what the others need: the models.
    set(_with_models FALSE)
    set(_rule_deps)
    set(_target_rules)
    set(_template_rules)
    foreach(_r IN LISTS RG_RULES)
        get_property(_output GLOBAL PROPERTY REFLECT_RULE_${_r}_OUTPUT)
        if(NOT _output)
            message(FATAL_ERROR "reflect_generate(${target}): there is no rule '${_r}' (reflect_add_rule)")
        endif()
        foreach(_p TEMPLATE COMMAND PER_TARGET NO_BATCH VARS DEPENDS)
            get_property(_${_r}_${_p} GLOBAL PROPERTY REFLECT_RULE_${_r}_${_p})
        endforeach()
        set(_${_r}_OUTPUT "${_output}")
        set(_${_r}_FILES)
        if(_${_r}_PER_TARGET)
            list(APPEND _target_rules ${_r})
            set(_with_models TRUE)
        else()
            list(APPEND _template_rules ${_r})
            list(APPEND _rule_deps ${_${_r}_TEMPLATE} ${_${_r}_DEPENDS})
        endif()
        if(_${_r}_TEMPLATE AND _${_r}_PER_TARGET)
            # Its header may list keys, which the parsing steps must know as well.
            list(APPEND _common --keys-from ${_${_r}_TEMPLATE})
            list(APPEND _rule_deps ${_${_r}_TEMPLATE})
        endif()
    endforeach()

    # One parse PCH per target (and configuration) from its forced includes; an
    # empty file when there are none, which the header steps then ignore.
    set(_pch_args)
    set(_pch_dep)
    if(RG_PARSE_PCH)
        set(_pch ${_outdir}/reflectgen_parse_$<CONFIG>.pch)
        add_custom_command(
            OUTPUT ${_pch}
            COMMAND ${_tool} --emit-pch ${_pch} --depfile ${_pch}.d -- @${_rsp}
            DEPENDS ${_tool_dep} ${_rsp} ${_depends}
            DEPFILE ${_pch}.d
            COMMENT "reflect: precompiling ${target}'s forced includes"
            VERBATIM)
        set(_pch_args --pch ${_pch})
        set(_pch_dep ${_pch})
    endif()

    # ── a step per header ──
    # The outputs are byproducts and keep their time stamp when nothing changed; the
    # stamp says the step ran. So an edit recompiles only what really differs, with
    # every generator.
    set(_stamps)
    set(_models)
    set(_gen)
    set(_count 0)
    foreach(_abs IN LISTS _headers)
        _reflect_claim(${target} "${_abs}" ${_how})
        if(RG_SCAN STREQUAL "CONFIGURE")
            _reflect_has_marker("${_abs}" ${RG_MARKER} _marked)
            if(NOT _marked)
                continue()
            endif()
        endif()
        math(EXPR _count "${_count} + 1")
        _reflect_out_name("${_abs}" "${_srcdir}" "${_bindir}" _rel)
        set(_base ${_outdir}/${_rel})
        string(REGEX REPLACE "\\.[^./]*$" "" _noext "${_base}")
        set(_outputs)
        set(_products)
        if(_register)
            list(APPEND _outputs -o ${_base}.gen.cpp)
            list(APPEND _products ${_base}.gen.cpp)
            list(APPEND _gen ${_base}.gen.cpp)
        endif()
        if(_with_models)
            list(APPEND _outputs --model ${_base}.json)
            list(APPEND _products ${_base}.json)
            list(APPEND _models ${_base}.json)
        endif()
        foreach(_r IN LISTS _template_rules)
            set(_f ${_noext}${_${_r}_OUTPUT})
            list(APPEND _outputs --template ${_${_r}_TEMPLATE} ${_f})
            foreach(_v IN LISTS _${_r}_VARS)
                list(APPEND _outputs --set ${_v})
            endforeach()
            list(APPEND _products ${_f})
            list(APPEND _${_r}_FILES ${_f})
        endforeach()
        if(NOT _outputs) # BACKENDS NONE without a rule: still check the annotations
            set(_outputs --model ${_base}.json)
            set(_products ${_base}.json)
        endif()
        add_custom_command(
            OUTPUT ${_base}.stamp
            BYPRODUCTS ${_products}
            COMMAND ${_tool} ${_abs} ${_outputs} --stamp ${_base}.stamp --depfile ${_base}.d ${_common} ${_pch_args}
                    -- @${_rsp}
            DEPENDS ${_abs} ${_tool_dep} ${_rsp} ${_pch_dep} ${_rule_deps} ${_depends}
            DEPFILE ${_base}.d
            COMMENT "reflect ${target}: ${_rel}"
            VERBATIM)
        list(APPEND _stamps ${_base}.stamp)
    endforeach()

    # ── a step per target ──
    set(_joined)
    if(_target_rules AND _models)
        string(JOIN "\n" _list ${_models})
        file(GENERATE OUTPUT ${_outdir}/models.rsp CONTENT "${_list}\n")
        set(_model_stamps ${_stamps})
        foreach(_r IN LISTS _target_rules)
            set(_f ${_outdir}/${_${_r}_OUTPUT})
            if(_${_r}_TEMPLATE)
                set(_vars)
                foreach(_v IN LISTS _${_r}_VARS)
                    list(APPEND _vars --set ${_v})
                endforeach()
                add_custom_command(
                    OUTPUT ${_f}.stamp
                    BYPRODUCTS ${_f}
                    COMMAND ${_tool} --merge @${_outdir}/models.rsp --template ${_${_r}_TEMPLATE} ${_f} --target ${target}
                            ${_vars} --stamp ${_f}.stamp --depfile ${_f}.d
                    DEPENDS ${_model_stamps} ${_outdir}/models.rsp ${_tool_dep} ${_${_r}_TEMPLATE} ${_${_r}_DEPENDS}
                    DEPFILE ${_f}.d
                    COMMENT "reflect ${target}: ${_r}"
                    VERBATIM)
                list(APPEND _stamps ${_f}.stamp)
            else()
                if(NOT _joined)
                    set(_joined ${_outdir}/${target}.json)
                    add_custom_command(
                        OUTPUT ${_joined}
                        COMMAND ${_tool} --merge @${_outdir}/models.rsp --model ${_joined} --target ${target}
                        DEPENDS ${_model_stamps} ${_outdir}/models.rsp ${_tool_dep}
                        COMMENT "reflect ${target}: joining the models"
                        VERBATIM)
                endif()
                add_custom_command(
                    OUTPUT ${_f}
                    COMMAND ${_${_r}_COMMAND} ${_joined} ${_f}
                    DEPENDS ${_joined} ${_${_r}_DEPENDS}
                    COMMENT "reflect ${target}: ${_r}"
                    VERBATIM)
                list(APPEND _stamps ${_f})
            endif()
            list(APPEND _${_r}_FILES ${_f})
        endforeach()
    endif()

    # ── into the target ──
    # The steps hang on a target of their own, so this also works from another
    # directory than the target's (the deferred calls run where they were scheduled).
    if(_stamps OR _pch_dep)
        add_custom_target(${target}_reflect DEPENDS ${_stamps} ${_pch_dep})
        set_target_properties(${target}_reflect PROPERTIES FOLDER reflect)
        add_dependencies(${target} ${target}_reflect)
    endif()
    _reflect_compile(${target} ${_outdir}/reflect_batch ${RG_BATCH_SIZE} "${_gen}")
    foreach(_r IN LISTS RG_RULES)
        set(_sources ${_${_r}_FILES})
        list(FILTER _sources INCLUDE REGEX "\\.(c|cc|cpp|cxx)$")
        set(_n ${RG_BATCH_SIZE})
        if(_${_r}_NO_BATCH OR _${_r}_PER_TARGET)
            set(_n 1)
        endif()
        _reflect_compile(${target} ${_outdir}/${_r}_batch ${_n} "${_sources}")
        if(_${_r}_OUTPUT MATCHES "\\.(h|hh|hpp|hxx|inl|inc|ipp)$")
            target_include_directories(${target} PRIVATE ${_outdir})
        endif()
    endforeach()
    if(_headers OR NOT _expected)
        message(STATUS "reflect: ${target}: ${_count} header(s) ${_how}")
    else()
        message(WARNING "reflect: ${target}: no header found; reflect_generate(${target} DIRS <folder>) says where they are")
    endif()
endfunction()

# Compiles generated files in `target`, `batch` per translation unit.
function(_reflect_compile target batch_base batch files)
    if(NOT files)
        return()
    endif()
    # Known to be generated also where the target lives, and nothing for moc.
    set_source_files_properties(${files} TARGET_DIRECTORY ${target} PROPERTIES GENERATED TRUE SKIP_AUTOGEN ON)
    if(batch EQUAL 1)
        target_sources(${target} PRIVATE ${files})
        return()
    endif()
    set(_k 0)
    list(LENGTH files _count)
    set(_i 0)
    while(_i LESS _count)
        list(SUBLIST files ${_i} ${batch} _part)
        set(_content "// Generated by reflect_generate - DO NOT EDIT.\n")
        foreach(_f IN LISTS _part)
            string(APPEND _content "#include \"${_f}\"\n")
        endforeach()
        # Written right away, not with file(GENERATE): to Ninja Multi-Config that would be a
        # source nobody makes, because this may run in another directory than the target's.
        set(_batch ${batch_base}_${_k}.cpp)
        set(_old)
        if(EXISTS "${_batch}")
            file(READ "${_batch}" _old)
        endif()
        if(NOT _old STREQUAL _content)
            file(WRITE "${_batch}" "${_content}")
        endif()
        set_source_files_properties(${_batch} TARGET_DIRECTORY ${target} PROPERTIES SKIP_AUTOGEN ON
            SKIP_UNITY_BUILD_INCLUSION ON)
        target_sources(${target} PRIVATE ${_batch})
        math(EXPR _i "${_i} + ${batch}")
        math(EXPR _k "${_k} + 1")
    endwhile()
endfunction()

# Path of a header's generated files below the target's reflect_gen folder, safe for
# headers outside the source tree and on another drive.
function(_reflect_out_name abs srcdir bindir rel_var)
    string(FIND "${abs}" "${bindir}/" _in_bin)
    if(_in_bin EQUAL 0) # a header generated into the build tree
        file(RELATIVE_PATH _rel "${bindir}" "${abs}")
        set(_rel "_build/${_rel}")
    else()
        file(RELATIVE_PATH _rel "${srcdir}" "${abs}")
    endif()
    string(REPLACE ".." "__" _rel "${_rel}")
    string(REPLACE ":" "_" _rel "${_rel}")
    set(${rel_var} ${_rel} PARENT_SCOPE)
endfunction()

# Writes the target's parse arguments (one per line) and returns the file's path
# for the current configuration.
#
# Headers are parsed with the target's own include dirs, defines, compile options,
# C++ standard, CMAKE_CXX_FLAGS and PRECOMPILE_HEADERS (as forced includes), so a
# header that is only complete inside the target's build still parses. They reach
# reflectgen through a file written with file(GENERATE ... TARGET), which evaluates
# $<COMPILE_LANGUAGE> conditions as CXX (a custom command would silently drop them)
# and keeps long include lists clear of command-line length limits.
function(_reflect_write_args target srcdir outdir preincludes out_var)
    set(_t ${target})
    set(_inc "$<TARGET_PROPERTY:${_t},INCLUDE_DIRECTORIES>")
    set(_def "$<TARGET_PROPERTY:${_t},COMPILE_DEFINITIONS>")
    set(_opt "$<TARGET_PROPERTY:${_t},COMPILE_OPTIONS>")
    set(_pch "$<TARGET_PROPERTY:${_t},PRECOMPILE_HEADERS>")
    # The standard: CXX_STANDARD, or what a cxx_std_NN feature asks for if that is more.
    set(_std "$<TARGET_PROPERTY:${_t},CXX_STANDARD>")
    set(_features "$<TARGET_PROPERTY:${_t},COMPILE_FEATURES>")
    set(_std "$<IF:$<IN_LIST:cxx_std_26,${_features}>,26,$<IF:$<AND:$<IN_LIST:cxx_std_23,${_features}>,$<NOT:$<STREQUAL:${_std},26>>>,23,${_std}>>")

    if(MSVC)
        set(_I /I)
        set(_D /D)
        set(_FI /FI)
        # clang-cl knows /std:c++14 /std:c++17 /std:c++20 /std:c++latest
        set(_lines "--driver-mode=cl" "/EHsc"
            "/std:c++$<IF:$<OR:$<STREQUAL:${_std},>,$<VERSION_GREATER_EQUAL:${_std},23>>,latest,${_std}>")
    else()
        set(_I -I)
        set(_D -D)
        set(_FI -include)
        set(_lines "-std=c++$<IF:$<STREQUAL:${_std},>,20,${_std}>")
    endif()

    # CMAKE_CXX_FLAGS and the configuration's are not target properties, but variables
    # of the target's directory.
    get_directory_property(_flags DIRECTORY "${srcdir}" DEFINITION CMAKE_CXX_FLAGS)
    separate_arguments(_flags NATIVE_COMMAND "${_flags}")
    list(APPEND _lines ${_flags})
    get_property(_multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(_multi)
        get_directory_property(_configs DIRECTORY "${srcdir}" DEFINITION CMAKE_CONFIGURATION_TYPES)
    else()
        get_directory_property(_configs DIRECTORY "${srcdir}" DEFINITION CMAKE_BUILD_TYPE)
    endif()
    set(_per_config)
    foreach(_c IN LISTS _configs)
        string(TOUPPER "${_c}" _upper)
        get_directory_property(_flags DIRECTORY "${srcdir}" DEFINITION CMAKE_CXX_FLAGS_${_upper})
        separate_arguments(_flags NATIVE_COMMAND "${_flags}")
        list(FILTER _flags EXCLUDE REGEX "[,>]") # they would end the generator expression
        if(_flags)
            string(JOIN "\n" _flags ${_flags})
            string(APPEND _per_config "$<$<CONFIG:${_c}>:${_flags}>\n")
        endif()
    endforeach()
    if(MSVC)
        # The debug runtime defines _DEBUG, and since CMake 3.15 it is a target property
        # instead of a flag (by default: debug in the Debug configuration).
        set(_rt "$<TARGET_GENEX_EVAL:${_t},$<TARGET_PROPERTY:${_t},MSVC_RUNTIME_LIBRARY>>")
        string(APPEND _per_config
            "$<$<OR:$<STREQUAL:${_rt},MultiThreadedDebug>,$<STREQUAL:${_rt},MultiThreadedDebugDLL>,"
            "$<AND:$<STREQUAL:${_rt},>,$<CONFIG:Debug>>>:/D_DEBUG>\n")
    endif()

    set(_pre)
    foreach(_p IN LISTS preincludes)
        if(NOT _p MATCHES "^<") # <header>: found through the include dirs
            get_filename_component(_p "${_p}" ABSOLUTE BASE_DIR "${srcdir}")
        endif()
        list(APPEND _pre ${_FI} ${_p})
    endforeach()

    string(JOIN "\n" _content ${_lines} ${_pre})
    string(APPEND _content "\n" "${_per_config}"
        "$<$<BOOL:${_inc}>:${_I}$<JOIN:${_inc},\n${_I}>>\n"
        "$<$<BOOL:${_def}>:${_D}$<JOIN:${_def},\n${_D}>>\n"
        "$<JOIN:${_opt},\n>\n"
        "$<$<BOOL:${_pch}>:${_FI}\n$<JOIN:${_pch},\n${_FI}\n>>\n")

    # Per configuration AND language: evaluated with COMPILE_LANGUAGE=CXX in the
    # _CXX file (the _C file, if the project enables C, is simply unused).
    set(_base ${outdir}/reflectgen_args_$<CONFIG>)
    file(GENERATE OUTPUT ${_base}_$<COMPILE_LANGUAGE>.rsp CONTENT "${_content}" TARGET ${_t})
    set(${out_var} ${_base}_CXX.rsp PARENT_SCOPE)
endfunction()

# ── the whole project ────────────────────────────────────────────────────────

function(_reflect_all_targets dir out_var)
    get_property(_targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    get_property(_subs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(_s IN LISTS _subs)
        _reflect_all_targets(${_s} _more)
        list(APPEND _targets ${_more})
    endforeach()
    set(${out_var} ${_targets} PARENT_SCOPE)
endfunction()

# At the end of the top-level CMakeLists.txt: every target that links reflect::module
# and has no reflect_generate() of its own.
function(_reflect_process_linked)
    _reflect_all_targets("${CMAKE_SOURCE_DIR}" _targets)
    foreach(_t IN LISTS _targets)
        get_target_property(_libs ${_t} LINK_LIBRARIES)
        get_target_property(_requested ${_t} REFLECT_REQUESTED)
        if(("reflect::module" IN_LIST _libs OR "reflect_module" IN_LIST _libs) AND NOT _requested)
            set_target_properties(${_t} PROPERTIES REFLECT_REQUESTED TRUE)
            _reflect_process(${_t})
        endif()
    endforeach()
    # After the reflect_generate() calls of the top-level CMakeLists.txt itself, which
    # are scheduled for the same moment.
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _reflect_check_owners)
endfunction()

# Is a header's folder part of this build? Not if the nearest CMakeLists.txt above it
# was never added: a plugin that is switched off, the tests of a library.
function(_reflect_in_build header known out_var)
    get_filename_component(_d "${header}" DIRECTORY)
    while(NOT EXISTS "${_d}/CMakeLists.txt" AND NOT _d STREQUAL CMAKE_SOURCE_DIR)
        get_filename_component(_d "${_d}" DIRECTORY)
    endwhile()
    if(_d IN_LIST known)
        set(${out_var} TRUE PARENT_SCOPE)
    else()
        set(${out_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

# A header with REFLECT that no target owns would silently register nothing.
function(_reflect_check_owners)
    if(REFLECT_CHECK_OWNERS STREQUAL "OFF" OR NOT REFLECT_CHECK_OWNERS)
        return()
    endif()
    get_property(_defaults GLOBAL PROPERTY REFLECT_DEFAULTS)
    _reflect_parse_options("reflect_set_defaults" RG ${_defaults})
    get_property(_module GLOBAL PROPERTY REFLECT_MODULE_DIR)
    get_filename_component(_module "${_module}" ABSOLUTE)
    file(GLOB_RECURSE _all LIST_DIRECTORIES FALSE
        "${CMAKE_SOURCE_DIR}/*.h" "${CMAKE_SOURCE_DIR}/*.hh" "${CMAKE_SOURCE_DIR}/*.hpp" "${CMAKE_SOURCE_DIR}/*.hxx")
    _reflect_known_dirs("${CMAKE_SOURCE_DIR}" _known)
    set(_sure)
    set(_maybe)
    foreach(_h IN LISTS _all)
        get_property(_owner GLOBAL PROPERTY "REFLECT_OWNER_${_h}")
        string(FIND "${_h}" "${CMAKE_BINARY_DIR}/" _in_build)
        string(FIND "${_h}" "${_module}/" _in_module)
        if(_owner OR _in_build EQUAL 0 OR _in_module EQUAL 0)
            continue()
        endif()
        set(_skip FALSE)
        foreach(_e IN LISTS RG_EXCLUDE)
            if(_h MATCHES "${_e}")
                set(_skip TRUE)
            endif()
        endforeach()
        if(_skip)
            continue()
        endif()
        _reflect_has_marker("${_h}" ${RG_MARKER} _marked)
        if(_marked)
            _reflect_in_build("${_h}" "${_known}" _marked)
        endif()
        if(_marked)
            # Including our header itself, it is certainly our REFLECT. Otherwise it may
            # be another library's macro of the same name.
            file(READ "${_h}" _text)
            if(_text MATCHES "#[ \t]*include[ \t]*[<\"]reflect/Reflect\\.h")
                list(APPEND _sure "${_h}")
            else()
                list(APPEND _maybe "${_h}")
            endif()
        endif()
    endforeach()
    set(_fix "Link reflect::module to the exe or DLL they belong to, or name their folder: reflect_generate(<target> DIRS ...), "
             "or the headers themselves: reflect_generate(<target> HEADERS <pattern>...). "
             "To leave them out: reflect_set_defaults(EXCLUDE <regex>).")
    string(CONCAT _fix ${_fix})
    if(_sure)
        string(REPLACE ";" "\n  " _list "${_sure}")
        set(_mode ${REFLECT_CHECK_OWNERS})
        if(_mode STREQUAL "ERROR")
            set(_mode FATAL_ERROR)
        endif()
        message(${_mode} "reflect: these headers have REFLECT, but no target generates code for them:\n  ${_list}\n${_fix}")
    endif()
    if(_maybe)
        string(REPLACE ";" "\n  " _list "${_maybe}")
        message(WARNING "reflect: these headers mention ${RG_MARKER}(, but no target generates code for them:\n  ${_list}\n${_fix}")
    endif()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _reflect_process_linked)

cmake_policy(POP)
