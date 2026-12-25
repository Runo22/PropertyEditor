# ctest: reflectgen must reject every misuse in Bad.h, each with its own message.
execute_process(COMMAND ${REFLECTGEN} ${HEADER} -o ${OUT} -- ${ARGS}
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
if(rc EQUAL 0)
    message(FATAL_ERROR "reflectgen accepted Bad.h:\n${out}")
endif()
foreach(expected
        "unknown REFLECT key 'bogus'"
        "slider on field 'a' needs both min and max"
        "unknown PROP key 'colour'"
        "setter = is for PROP on a getter method, not on field 'c'"
        "field 'd' is not public; add REFLECT_FRIEND to A"
        "REFLECT on a class template is not supported"
        "field 'secret' is private to its class, so PDerived cannot register it"
        "setter 'set' is overloaded"
        "PROP on a method needs a non-static const getter"
        "FUNC on the template 'generic'"
        "has both PROP and FUNC"
        "CTOR on a constructor of Ctors that is not public"
        "policy = 'unique' is not one of shared|object|raw"
        "REFLECT on the method 'wrong': use FUNC"
        "add = is for a flecs component"
        "noregister contradicts component"
        "REFLECT on the function template 'freeTemplate'"
        "unknown PROP key 'lable' on enumerator 'A'; did you mean 'label'?"
        "add REFLECT_BASES(Listed)"
        "reference member 'ref' cannot be reflected"
        "PROP on the static member 'shared'"
        "field 'lock': RTTR cannot hold a 'std::mutex'"
        "'Keeper::Inner' is private in its class"
        "PROP key 'min' is given twice on field 'a'"
        "PROP has no effect: 'Unmarked' is not reflected; add REFLECT() to it"
        "FUNC has no effect: 'Unmarked2' is not reflected"
        "field 'names': RTTR cannot hold a 'const char*[4]', an array of C strings"
        "noregister contradicts component / meta / editable")
    string(FIND "${out}" "${expected}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR "missing diagnostic: ${expected}\n--- reflectgen said:\n${out}")
    endif()
endforeach()
message(STATUS "PASS: every misuse reported")
