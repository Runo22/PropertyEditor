#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  EditorHints — RTTR metadata keys understood by the property editor.
//
//  Register them on properties to drive richer, constrained editors (UE5-style):
//
//      registration::class_<Light>("Light")
//          .property("intensity", &Light::intensity)
//          (
//              metadata(rpe::hint::Min,      0.0),
//              metadata(rpe::hint::Max,      100.0),
//              metadata(rpe::hint::Step,     0.5),
//              metadata(rpe::hint::Decimals, 2)
//          )
//          .property("iconPath", &Light::iconPath)
//          (
//              metadata(rpe::hint::Editor, rpe::editor::FilePath)
//          )
//          .property("tint", &Light::tint)
//          (
//              metadata(rpe::hint::Editor, rpe::editor::Color)
//          );
//
//  KEYS are 64-bit values (a compile-time hash of the key's name), not string
//  literals. RTTR compares a `const char*` metadata key by ADDRESS, and every
//  module — the executable, each plugin DLL, rpe itself — has its own copy of a
//  literal, so a hint registered in a plugin was never found by rpe: plugin-side
//  Min/Max/Editor/ReadOnly/… hints were silently ignored. A value compares equal
//  across modules. Nothing changes at the registration site.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>

namespace rpe::hint
{

    using Key = std::uint64_t;

    // FNV-1a over the key's name; constexpr, so a key is a compile-time constant
    // in every module (no static-initialisation-order concerns inside
    // RTTR_REGISTRATION blocks).
    constexpr Key makeKey(const char* name)
    {
        Key h = 1469598103934665603ull;
        while (*name)
        {
            h ^= static_cast<unsigned char>(*name++);
            h *= 1099511628211ull;
        }
        return h;
    }

    // Numeric constraints (value: double / int).
    inline constexpr Key Min = makeKey("rpe.min");
    inline constexpr Key Max = makeKey("rpe.max");
    inline constexpr Key Step = makeKey("rpe.step");
    inline constexpr Key Decimals = makeKey("rpe.decimals");

    // Explicit editor selection (value: one of rpe::editor::*).
    inline constexpr Key Editor = makeKey("rpe.editor");

    // Human-friendly display label (value: const char*). Falls back to property name.
    inline constexpr Key Label = makeKey("rpe.label");

    // Tooltip / description (value: const char*).
    inline constexpr Key Tooltip = makeKey("rpe.tooltip");

    // Unit of a number (value: text, UTF-8): metadata(rpe::hint::Units, "kN") shows
    // "12.5 kN" and keeps the unit in the editor while typing. On a struct or an
    // array it covers the numbers inside ("position" in "m" → x / y / z in "m"); a
    // field with its own Units keeps that. Display only: the value isn't converted.
    inline constexpr Key Units = makeKey("rpe.units");

    // Section of a property (value: text): the properties of a struct sharing one
    // are shown under a bold, collapsible header row with this text; the ones
    // without come first, as before. Display only — paths, pins and pin list lines
    // don't change.
    inline constexpr Key Category = makeKey("rpe.category");

    // Mark a property read-only even in an editable view (value: bool). Also valid
    // as CLASS metadata — class_<T>("T")(metadata(rpe::hint::ReadOnly, true)) —
    // which locks the type wherever it appears (see rpe/core/ReadOnly.h).
    inline constexpr Key ReadOnly = makeKey("rpe.readOnly");

    // Treat an enumeration property as a BITMASK (value: bool). The value is shown
    // decomposed ("Fire | Poison", plus "0xNN" for any un-named leftover bits) and
    // edited through a multi-check editor instead of a single-choice combo. Enums
    // are NOT auto-detected as flags (a plain enum whose values happen to be powers
    // of two would be misread) — this opt-in is the signal. Editing combined values
    // additionally needs RPE_REGISTER_FLAGS(T) (see rpe/core/FlagsSupport.h): RTTR
    // 0.9.6 cannot build an enum from an integer without the compile-time type.
    inline constexpr Key Flags = makeKey("rpe.flags");

    // NAMED ELEMENTS — CLASS metadata on a struct used as an array element whose
    // fields are a name and a value (value: the field's name, const char* or
    // std::string):
    //     class_<Stat>("Stat")(metadata(rpe::hint::ElementLabel, "name"),
    //                          metadata(rpe::hint::ElementValue, "value"))
    // An array of them then shows one row per element, labelled by its name, with
    // the value edited on that row; search and pins find an element by its name.
    // ElementValue is optional (without it the row expands to the fields). The
    // runtime equivalent, also for a whole template: TypeBridge::setNamedElement /
    // setNamedElementTemplate. See rpe/core/NamedElement.h.
    inline constexpr Key ElementLabel = makeKey("rpe.elementLabel");
    inline constexpr Key ElementValue = makeKey("rpe.elementValue");

    // ENUMERATOR LABELS — metadata of the ENUMERATION. RTTR has no per-enumerator
    // slot, so the key is text, made of the enumerator's name:
    //     registration::enumeration<Mode>("Mode")(
    //         value("AutoLand", Mode::AutoLand),
    //         metadata("AutoLand.DisplayName", "Automatic landing"),
    //         metadata("AutoLand.Tooltip", "Follows the glide path down"))
    // The grid, the pinned properties and the editors' lists show the label; the
    // value, and a map key of the enum in a path, keep the enumerator's name. Write
    // the key in place (or as a std::string): a `const char*` constant is compared
    // by address and not found (see KEYS above). See TypeRenderer::enumLabel.

} // namespace rpe::hint

namespace rpe::editor
{

    // Values for the hint::Editor metadata key.
    inline constexpr const char* Default = "default";   // pick automatically by type
    inline constexpr const char* FilePath = "file";     // line edit + "Browse…" (open file)
    inline constexpr const char* SaveFile = "savefile"; // line edit + "Browse…" (save file)
    inline constexpr const char* Directory = "dir";     // line edit + "Browse…" (pick folder)
    inline constexpr const char* Color = "color";       // color swatch + picker
    inline constexpr const char* Multiline = "text";    // multi-line plain text
    inline constexpr const char* Slider = "slider";     // slider + spin (needs Min/Max)

} // namespace rpe::editor
