#pragma once

#include "rpe/core/rttr_prelude.h"

#include <QString>

namespace rpe
{

    // ─────────────────────────────────────────────────────────────────────────────
    //  TypeRenderer — converts rttr values to display strings and answers structural
    //  questions about types. Stateless; reused by the model and delegate.
    // ─────────────────────────────────────────────────────────────────────────────
    class TypeRenderer
    {
    public:
        // Human-readable one-line representation of a value (an enum value: its
        // label, see enumLabel).
        static QString toDisplayString(const rttr::variant& v);

        // The value as it identifies something — a map key or an element's name in a
        // path: an enum value's own name, not its label, and a floating-point value
        // in full. Otherwise the same as toDisplayString.
        static QString keyString(const rttr::variant& v);

        // What an enumerator is shown as: the enumeration's "<name>.DisplayName"
        // metadata, else its name (see rpe/core/EditorHints.h). enumTooltip: its
        // "<name>.Tooltip", else empty.
        static QString enumLabel(const rttr::enumeration& e, const rttr::string_view& name);
        static QString enumTooltip(const rttr::enumeration& e, const rttr::string_view& name);

        // Units (rpe::hint::Units). unitSuffix: what follows the number — " kN", but
        // "°" directly (45°). unitsApplyTo: a number, or an array / struct of numbers
        // only. withUnits: `text`, the rendering of `v`, with its unit — unchanged
        // when `units` is empty or there is no number (an empty optional).
        static QString unitSuffix(const QString& units);
        static bool unitsApplyTo(rttr::type t);
        static QString withUnits(const QString& text, const rttr::variant& v, const QString& units);

        // One line showing a WHOLE value's content: an array's elements "[1, 2, 3]",
        // a struct's fields "{speed, 4}", a map's entries "{fire: 0.5}", nested the
        // same way — cut at about `maxChars` with how many elements are left
        // ("[1, 2, … +61]"). A plain value is just toDisplayString. Unlike the
        // "[3 items]" toDisplayString gives a container, it changes when an element
        // does (among the ones it shows).
        static QString summaryString(const rttr::variant& v, int maxChars = 80);

        // Bitmask display of an enumeration value: named bits joined with " | ",
        // plus "0xNN" for any leftover un-named bits ("Fire | Poison"). An exact
        // single-name match is shown as-is; zero shows its named value if the enum
        // defines one, else "0". Falls back to toDisplayString for non-enums.
        // (Used for properties carrying the hint::Flags metadata.)
        static QString flagsToDisplayString(const rttr::variant& enumValue);

        // The integer bits of an enumeration value (0 if it isn't one / can't convert).
        static qint64 enumBits(const rttr::variant& enumValue);

        // How many digits floats/doubles show after the decimal point (default 3).
        // Values are formatted fixed-point — never scientific notation — with
        // trailing zeros trimmed (0.5 → "0.5", 1.2345 → "1.234" at the default). A
        // value too small for that many digits shows up to kSmallValueDecimals, so
        // it doesn't read as zero (0.0002 → "0.0002", 2.5e-05 → "0.000025"); what is
        // below those too — float noise — is "0". setFloatDecimals(0) means whole
        // numbers: no extra digits then.
        static constexpr int kSmallValueDecimals = 6;
        static void setFloatDecimals(int decimals);
        static int floatDecimals();
        // A float/double with exactly `decimals` digits (0–15), zeros trimmed: no
        // extra digits for a small value.
        static QString floatingText(double v, int decimals);

        // True if the type should expand into child rows (struct or sequence).
        static bool isExpandable(rttr::type t);

        // True if the type is a sequential container (std::vector<T>, arrays, …).
        static bool isSequential(rttr::type t);

        // True if the type is an associative container (std::map / unordered_map).
        // Shown as one row per key ("[key]"), values editable like array elements.
        static bool isAssociative(rttr::type t);

        // std::chrono durations — the six standard aliases (nanoseconds …hours).
        // Displayed and edited as the tick count with a unit suffix ("250 ms").
        static bool isChronoDuration(rttr::type t);
        static QString chronoSuffix(rttr::type t);          // "ns"/"us"/"ms"/"s"/"min"/"h"
        static qint64 chronoCount(const rttr::variant& v);  // tick count (0 if not a duration)
        static rttr::variant makeChronoDuration(rttr::type t, qint64 count); // invalid if not one

        // True if the type maps to a built-in inline editor (number/bool/string/enum).
        static bool isInlineEditable(rttr::type t);

        // True if the (raw) type is std::filesystem::path — gets a path line-edit +
        // browse button automatically, no editor hint required.
        static bool isFilePath(rttr::type t);

        // A number as a double, of any arithmetic type — RTTR's own conversion lacks
        // some: of `long` and `long long` it knows only the one int64_t is (so `long`
        // fails on Windows, `long long` on Linux), and `long double` never.
        static double toDouble(const rttr::variant& v, bool* ok = nullptr);

        // Resolve a possibly-wrapped type to its underlying value type.
        static rttr::type rawType(rttr::type t);

        // Unwrap a possibly reference-wrapped variant to its value.
        static rttr::variant unwrap(const rttr::variant& v);

        // A null pointer (an unwrapped empty shared_ptr, a raw T* field): it has a
        // type but no object. Never make an rttr::instance of one.
        static bool isNullPointer(const rttr::variant& v);

        // Does a value of declared type `t` lead on to another object (T*, a smart
        // pointer, a reference_wrapper)? Only through one can a type contain itself.
        static bool isIndirect(rttr::type t);

        // How often one type may nest in itself through a pointer (a linked list, a
        // node with its parent) before the walk over it stops: the property grid
        // builds its rows from types, and without an end that never finishes.
        static constexpr int kMaxSelfNesting = 3;
    };

} // namespace rpe
