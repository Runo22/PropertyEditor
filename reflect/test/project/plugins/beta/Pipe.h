#pragma once
#include <reflect/Reflect.h>
namespace beta
{
    struct REFLECT(all) Pipe
    {
        double length = 1;
#ifdef _DEBUG // of MSVC's debug runtime: parsed as it is compiled
        int leaks = 0;
#endif
    };
}
