#pragma once

#include "rpe/core/EditorHints.h"
#include "rpe/core/rttr_prelude.h"

#include <QString>

#include <optional>

namespace rpe::hint
{

    // ─────────────────────────────────────────────────────────────────────────────
    //  Reading hint metadata (rpe/core/EditorHints.h) — one place for the RTTR
    //  details, shared by the property grid, the search and the pinned properties.
    //  `source` is anything with get_metadata(): a property, a type, an enumeration.
    // ─────────────────────────────────────────────────────────────────────────────

    // A metadata value as text; empty when unset (or not text).
    inline QString text(const rttr::variant& m)
    {
        if (!m.is_valid())
        {
            return {};
        }
        // A `const char*` VARIABLE — every rpe::editor::* constant — is stored as a
        // const char*, which RTTR's to_string() can't convert (a string LITERAL is
        // stored as std::string and converts fine). Read it directly, or
        // metadata(hint::Editor, rpe::editor::Color) silently means nothing.
        if (m.get_type() == rttr::type::get<const char*>())
        {
            const char* c = m.get_value<const char*>();
            return c ? QString::fromUtf8(c) : QString();
        }
        bool ok = false;
        const std::string s = m.to_string(&ok);
        return ok ? QString::fromStdString(s) : QString();
    }

    template <class Source>
    QString readString(const Source& source, Key key)
    {
        return source.is_valid() ? text(source.get_metadata(key)) : QString();
    }

    // Empty when unset or not a number, so the caller can apply its own default.
    template <class Source>
    std::optional<double> readNumber(const Source& source, Key key)
    {
        if (!source.is_valid())
        {
            return std::nullopt;
        }
        const rttr::variant m = source.get_metadata(key);
        bool ok = false;
        const double v = m.is_valid() ? m.to_double(&ok) : 0.0;
        return ok ? std::optional<double>(v) : std::nullopt;
    }

    template <class Source>
    bool readBool(const Source& source, Key key, bool def = false)
    {
        if (!source.is_valid())
        {
            return def;
        }
        const rttr::variant m = source.get_metadata(key);
        return m.is_valid() && m.can_convert<bool>() ? m.to_bool() : def;
    }

} // namespace rpe::hint
