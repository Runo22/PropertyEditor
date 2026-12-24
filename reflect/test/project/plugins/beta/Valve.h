#pragma once
#include <reflect/Reflect.h>
#include <string>
namespace beta
{
    /// Lets a fluid through.
    struct REFLECT(component, all) Valve
    {
        PROP(min = 0, max = 1) double opening = 0;
        std::string label;
    };
}
