#pragma once
// A header that includes RTTR itself. Clang rejects RTTR's type.h in C++20 and
// later (an incomplete type), MSVC and GCC accept it: reflectgen must not mind.
#include <reflect/RttrCompat.h>
#include <reflect/Reflect.h>
#include <rttr/type>

namespace game
{
    struct REFLECT(component) UsesRttr
    {
        PROP(min = 0) int count = 3;
        rttr::type typeOfTarget = rttr::type::get<int>(); // not a PROP
    };
}
