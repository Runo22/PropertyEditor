#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  Hints.h — the RTTR metadata keys PROP(...) and REFLECT(...) write.
//
//      property.get_metadata(reflect::hint::Min).to_double()
//
//  A key is a compile-time hash of its name, not a string: RTTR compares
//  `const char*` keys by address, and every module has its own copy of a literal.
//  They are the same values as rpe::hint::*, so the property editor finds them,
//  and code that has nothing to do with the editor needs only this header.
//
//  A key of your own, PROP(meta.network = "tcp"), is registered under its name:
//      property.get_metadata(std::string("network"))
//
//  reflect::metadata(property, "label") in Runtime.h takes either kind by its name.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <string_view>

namespace reflect
{
    namespace hint
    {
        using Key = std::uint64_t;

        constexpr Key makeKey(const char* name) // FNV-1a, as rpe::hint::makeKey
        {
            Key h = 1469598103934665603ull;
            while (*name)
            {
                h ^= static_cast<unsigned char>(*name++);
                h *= 1099511628211ull;
            }
            return h;
        }

        inline constexpr Key Min = makeKey("rpe.min");
        inline constexpr Key Max = makeKey("rpe.max");
        inline constexpr Key Step = makeKey("rpe.step");
        inline constexpr Key Decimals = makeKey("rpe.decimals");
        inline constexpr Key Editor = makeKey("rpe.editor"); // "file" "savefile" "dir" "color" "text" "slider" "default"
        inline constexpr Key Label = makeKey("rpe.label");
        inline constexpr Key Tooltip = makeKey("rpe.tooltip");
        inline constexpr Key Units = makeKey("rpe.units");
        inline constexpr Key Category = makeKey("rpe.category");
        inline constexpr Key ReadOnly = makeKey("rpe.readOnly"); // of a property or a class
        inline constexpr Key Flags = makeKey("rpe.flags");
        inline constexpr Key ElementLabel = makeKey("rpe.elementLabel"); // of a class
        inline constexpr Key ElementValue = makeKey("rpe.elementValue"); // of a class

        // The key of an annotation by its name: "label" → Label. 0 for one of your own,
        // which is stored under its name.
        constexpr Key find(std::string_view name)
        {
            struct Known
            {
                std::string_view name;
                Key key;
            };
            constexpr Known known[] = {
                { "min", Min },
                { "max", Max },
                { "step", Step },
                { "decimals", Decimals },
                { "editor", Editor },
                { "label", Label },
                { "tooltip", Tooltip },
                { "units", Units },
                { "category", Category },
                { "readonly", ReadOnly },
                { "flags", Flags },
                { "element_label", ElementLabel },
                { "element_value", ElementValue },
            };
            for (const Known& k : known)
                if (k.name == name)
                    return k.key;
            return 0;
        }
    } // namespace hint
} // namespace reflect
