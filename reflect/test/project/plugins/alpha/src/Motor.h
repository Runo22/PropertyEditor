#pragma once
#include <reflect/Reflect.h>
#include <units.h> // written by the build

namespace alpha
{
    struct REFLECT(component) Motor // the module needs no other mention of it
    {
        PROP(min = 0, max = 100, units = UNIT_POWER) Real power = 1.f; // Real: shared/prelude.h
    };
}
