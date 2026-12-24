#pragma once
#include <reflect/Reflect.h>

namespace alpha
{
    struct REFLECT(component) Motor // the module needs no other mention of it
    {
        PROP(min = 0, max = 100) float power = 1.f;
    };
}
