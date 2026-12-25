#pragma once
#include <reflect/Reflect.h>
#include <string>

namespace recorder
{
    struct REFLECT(meta.group = "Output/Flight Recorder") Settings
    {
        PROP(label = "Address", meta.validator = "ip") std::string address;
        PROP(label = "Rate", min = 10, max = 100) int rate = 50;
    };
}
