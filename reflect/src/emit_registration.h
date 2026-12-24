#pragma once
// The registration code: a .cpp that registers a header's types with RTTR, flecs
// and the rpe property editor through reflect/Runtime.h.

#include "model.h"

namespace reflectgen
{
    struct Backends
    {
        bool rttr = true, flecs = true, rpe = true;
    };

    // "rttr,flecs" → out; false (and the bad word in `bad`) if a name is unknown.
    bool parseBackends(const std::string& list, Backends& out, std::string& bad);

    std::string emitRegistration(const Module& m, const Backends& backends);
} // namespace reflectgen
