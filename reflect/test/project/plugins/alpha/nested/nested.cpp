#include "Nested.h"
#include <reflect/Runtime.h>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C" __attribute__((visibility("default")))
#endif

// The names of the types this module registers, comma separated.
API const char* plugin_types()
{
    static std::string names;
    names.clear();
    for (auto* e = reflect::detail::head(); e; e = e->next)
        names += std::string(names.empty() ? "" : ",") + e->name;
    return names.c_str();
}
