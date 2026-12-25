#pragma once
#include <reflect/Reflect.h>
#include "external/ModelA_types.h"

// Types of a header that nobody may edit, reflected from outside.
namespace game
{
    using Pos REFLECT(meta, all) = ::Bus_Pos;
    using Mode REFLECT() = ::Mode_T;
    using Inputs REFLECT(component, all) = ::ExtU_ModelA_T;

    // One with an RTTR_REGISTRATION of its own (plugin.cpp), which somebody forgot.
    struct REFLECT() ByHand
    {
        PROP(label = "Generated") int a = 0;
    };
}
