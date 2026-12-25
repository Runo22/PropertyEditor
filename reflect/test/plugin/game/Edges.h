#pragma once
// Declarations that need care.
#include <reflect/Reflect.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace game
{
    struct REFLECT(component, all) Packed
    {
        union // nameless: its members are Packed's; of a union, `all` takes the struct's
        {
            struct
            {
                float x, y, z;
            };
            float v[3];
        };
        std::unique_ptr<int> owned;             // cannot be copied: left out
        std::vector<std::unique_ptr<int>> many; // the same, though it claims it could
        static int instances;                   // not part of an object

        Packed() : x(1), y(2), z(3) {}
    };

    struct REFLECT(all) Versioned
    {
        const int version = 2; // read-only
        int value = 3;
    };

    enum class REFLECT() Wide : std::uint64_t
    {
        Zero = 0,
        All = 0xFFFFFFFFFFFFFFFFull
    };
}
