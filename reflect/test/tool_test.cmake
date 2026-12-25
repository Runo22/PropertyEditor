# ctest: reflectgen on its own — the model, keys, templates and their messages.
#   cmake -DREFLECTGEN=<exe> -DWORK=<dir> -DARGS=<compiler arguments> -P tool_test.cmake
cmake_minimum_required(VERSION 3.21)
file(REMOVE_RECURSE ${WORK})
file(MAKE_DIRECTORY ${WORK})
set(HERE ${CMAKE_CURRENT_LIST_DIR}/tool)

# run(<name> OK|FAIL <reflectgen arguments>...): output in `out`
function(run name expect)
    execute_process(COMMAND ${REFLECTGEN} ${ARGN} WORKING_DIRECTORY ${WORK}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE o)
    if(expect STREQUAL "OK" AND NOT rc EQUAL 0)
        message(FATAL_ERROR "${name}: failed\n${o}")
    elseif(expect STREQUAL "FAIL" AND rc EQUAL 0)
        message(FATAL_ERROR "${name}: should have failed\n${o}")
    endif()
    set(out "${o}" PARENT_SCOPE)
endfunction()
function(says name)
    foreach(text IN LISTS ARGN)
        string(FIND "${out}" "${text}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "${name}: the output lacks '${text}':\n${out}")
        endif()
    endforeach()
    message(STATUS "PASS: ${name}")
endfunction()
function(same name file expected)
    file(READ ${file} got)
    string(REPLACE "\r\n" "\n" got "${got}")
    string(REPLACE "\r\n" "\n" expected "${expected}")
    if(NOT got STREQUAL expected)
        file(WRITE ${file}.expected "${expected}")
        execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files --ignore-eol ${file} ${file}.expected)
        message(FATAL_ERROR "${name}: ${file} is not as expected\n--- got:\n${got}\n--- expected:\n${expected}")
    endif()
    message(STATUS "PASS: ${name}")
endfunction()

# ── the model ──
run("model" OK ${HERE}/Everything.h --template ${HERE}/dump.inja dump.txt --model m.json --target t -- ${ARGS})
file(READ ${HERE}/Everything.expected.txt expected)
same("the model of one of each" ${WORK}/dump.txt "${expected}")

run("merge" OK --merge m.json m.json --model twice.json --target both)
file(READ ${WORK}/twice.json twice)
string(JSON n LENGTH "${twice}" records)
string(JSON one LENGTH "${twice}" includes)
if(NOT n EQUAL 8 OR NOT one EQUAL 2)
    message(FATAL_ERROR "merging two models of 4 types gave ${n} types, ${one} includes")
endif()
message(STATUS "PASS: merging models")

# ── keys ──
file(WRITE ${WORK}/Keys.h [=[
#pragma once
#include <reflect/Reflect.h>
struct REFLECT(all, save = "x") Keys
{
    PROP(tooltop = "typo") int a = 0;
    PROP(net) int b = 0;
};
]=])
run("unknown keys" FAIL Keys.h -o k.cpp -- ${ARGS})
says("an unknown key is an error, with a guess" "unknown PROP key 'tooltop'" "did you mean 'tooltip'?"
     "unknown REFLECT key 'save'" "unknown PROP key 'net'")
if(EXISTS ${WORK}/k.cpp)
    message(FATAL_ERROR "an output was written in spite of errors")
endif()
file(WRITE ${WORK}/keys.inja "{# reflect\n  // what it is for\n  type-keys: save\n  field-keys: net, tooltop\n#}\n{{ attr_text(records.0, \"save\") }}")
run("a template's keys" OK Keys.h --template keys.inja k.txt -- ${ARGS})
same("a template allows the keys it lists" ${WORK}/k.txt "x")
run("--allow-key" OK Keys.h -o k.cpp --allow-key type:save --allow-key field:* -- ${ARGS})
message(STATUS "PASS: --allow-key")
file(WRITE ${WORK}/badkeys.inja "{# reflect\n   feild-keys: net\n#}\n")
run("bad header" FAIL Keys.h --template badkeys.inja k.txt -- ${ARGS})
says("a mistake in a template's header" "badkeys.inja" "'feild-keys' is not one of")

# ── templates ──
file(WRITE ${WORK}/T.h [=[
#pragma once
#include <reflect/Reflect.h>
struct REFLECT(all) T
{
    int one = 1;
    PROP(readonly) int two = 2;
    PROP() int getThree() const { return 3; }
};
]=])
file(WRITE ${WORK}/blanks.inja [=[
{% for f in records.0.fields %}
    {% if has(f, "readonly") %}const {% endif %}{{ f.type }} {% if f.accessor %}*{% endif %}{{ f.name }};{% if loop.is_last %} // last{% endif %}
  {% endfor %}  {# nothing of this line #}
## a heading, not a statement
end
]=])
run("blanks" OK T.h --template blanks.inja blanks.txt -- ${ARGS})
same("only lines of nothing but tags disappear" ${WORK}/blanks.txt [=[
    int one;
    const int two;
    int *three; // last
## a heading, not a statement
end
]=])

file(WRITE ${WORK}/lint.inja [=[
{% for f in records.0.fields %}
{% if has(f, "readonly") %}
{{ error(f, "'" + f.name + "' must not be read-only") }}
{% else %}
{{ warning(f, "'" + f.name + "' is fine") }}
{% endif %}
{% endfor %}
]=])
file(WRITE ${WORK}/lint.txt "old")
run("lint" FAIL T.h --template lint.inja lint.txt -- ${ARGS})
if(NOT out MATCHES "T\\.h[:(]6[:,][0-9]+\\)?: error[^\n]*'two' must not be read-only" OR NOT out MATCHES "T\\.h[:(]5[:,][0-9]+\\)?: warning")
    message(FATAL_ERROR "error() and warning() must point at the field:\n${out}")
endif()
same("a rule of the project's own is reported at the source line, and nothing is written" ${WORK}/lint.txt "old")

file(MAKE_DIRECTORY ${WORK}/parts)
file(WRITE ${WORK}/parts/inner.inja "a\n\n{% if x %}\n")
file(WRITE ${WORK}/outer.inja "{% include \"parts/inner.inja\" %}\n")
run("syntax" FAIL T.h --template outer.inja o.txt -- ${ARGS})
says("a syntax error names the file it is in" "parts/inner.inja" "unmatched if")
file(WRITE ${WORK}/missing.inja "one\ntwo {{ records.0.nothing }}\n")
run("missing" FAIL T.h --template missing.inja o.txt -- ${ARGS})
if(NOT out MATCHES "missing\\.inja[:(]2[:,]")
    message(FATAL_ERROR "a missing value must be reported at its line:\n${out}")
endif()
message(STATUS "PASS: a missing value is reported at its line")
file(WRITE ${WORK}/noattr.inja "{{ attr(records.0, \"group\") }}\n")
run("noattr" FAIL T.h --template noattr.inja o.txt -- ${ARGS})
says("a missing key says what to do" "'T' (T.h:3) has no 'group'" "test it with has()")
file(WRITE ${WORK}/self.inja "{% include \"self.inja\" %}\n")
run("self" FAIL T.h --template self.inja o.txt -- ${ARGS})
says("a template including itself" "includes itself")

# ── what a derived class hides ──
file(WRITE ${WORK}/Hides.h [=[
#pragma once
#include <reflect/Reflect.h>
struct REFLECT() B
{
    PROP(min = 0) int hp = 1;
    PROP() int kept = 1;
    METHOD() void hit(int);
    METHOD() void over(int);
    METHOD() virtual void tick();
};
struct REFLECT() D : B
{
    int hp = 2;
    void hit(double);
    void over(double);
    using B::over;
    void tick() override;
};
]=])
file(WRITE ${WORK}/members.inja [=[
{% for r in records %}
{{ r.name }}:{% for f in r.fields %} {{ f.name }}{% endfor %}{% for m in r.methods %} {{ m.name }}(){% endfor %}

{% endfor %}
]=])
run("hides" OK Hides.h --template members.inja hides.txt -o hides.cpp -- ${ARGS})
same("a member the derived class hides is not registered as its own" ${WORK}/hides.txt [=[
B: hp kept hit() over() tick()

D: kept over() tick()

]=])
says("and that is said" "field 'hp' is hidden by a member of the same name in D and not registered on it" "method 'hit' is hidden")

# ── names that are not ASCII ──
file(WRITE "${WORK}/ışık/Çizgi.h" "#pragma once\n#include <reflect/Reflect.h>\nstruct REFLECT(all) Line { int a = 0; };\n")
run("not ASCII" OK "ışık/Çizgi.h" -o "ışık/üretilen.cpp" --template members.inja "ışık/liste.txt" -- ${ARGS})
same("folders and files with names that are not ASCII" "${WORK}/ışık/liste.txt" "Line: a\n\n")
if(NOT EXISTS "${WORK}/ışık/üretilen.cpp")
    message(FATAL_ERROR "ışık/üretilen.cpp was not written")
endif()

# ── nameless members, and PROP without REFLECT ──
file(WRITE ${WORK}/Nameless.h [=[
#pragma once
#include <reflect/Reflect.h>
struct REFLECT() N
{
    union
    {
        PROP(editor = "color") int whole = 0;
        struct { PROP() short low, high; };
    };
};
]=])
run("nameless" OK Nameless.h --template members.inja nameless.txt -o nameless.cpp -- ${ARGS})
same("PROP inside a nameless union or struct belongs to the class around it" ${WORK}/nameless.txt "N: whole low high\n\n")
file(WRITE ${WORK}/Forgot.h "#pragma once\n#include <reflect/Reflect.h>\nstruct Forgot { PROP(min = 0) int a = 0; };\n")
run("forgot" FAIL Forgot.h -o forgot.cpp -- ${ARGS})
says("PROP in a header that has no REFLECT at all" "PROP has no effect: 'Forgot' is not reflected; add REFLECT() to it")

# ── headers with nothing to reflect ──
file(WRITE ${WORK}/None.h "#pragma once\n#include <does/not/exist.h>\n")
run("unmarked" OK None.h -o none.cpp --template blanks.inja none.txt -- ${ARGS})
file(READ ${WORK}/none.txt none)
if(NOT none STREQUAL "")
    message(FATAL_ERROR "a header without REFLECT must give an empty file, not: ${none}")
endif()
message(STATUS "PASS: a header without REFLECT is not even parsed")
file(WRITE ${WORK}/Missing.h "#pragma once\n#include <does/not/exist.h>\nstruct REFLECT() A {};\n")
run("missing include" FAIL Missing.h -o none.cpp -- ${ARGS})
says("a missing include is an error" "does/not/exist.h")
