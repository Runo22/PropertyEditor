#pragma once
// REFLECT(...) / PROP(...) / METHOD(...) / CTOR(...) contents: parsing them, and
// knowing which keys are allowed. An unknown key is an error, so a typo never
// passes silently; a template says which keys of its own it reads (templates.cpp).

#include "model.h"

#include <initializer_list>
#include <set>

namespace reflectgen
{
    // `min = 0, max = f(1, 2), slider, label = "a, b"`
    Opts parseOpts(std::string_view s);

    bool hasOpt(const Opts& opts, std::string_view key);
    const Opt* findOpt(const Opts& opts, std::string_view key);

    // The text after `prefix` of the first [[clang::annotate]] on `c` carrying it.
    std::optional<std::string> annotation(CXCursor c, std::string_view prefix);

    enum class On
    {
        Type,       // struct, class, alias
        Enum,
        Field,      // and getter
        Method,
        Constructor,
        Function,
        Enumerator,
    };

    // Allow a key reflectgen itself doesn't know. `where` is a word of a template's
    // header or of --allow-key ("type", "enum", "field", "method", "constructor",
    // "function", "value"); false if it isn't one. The key "*" allows everything there.
    bool allowKey(std::string_view where, const std::string& key);

    // Reports every key of `opts` that nobody knows, and one of ours given twice ("on
    // field 'x'" is `what`).
    void checkKeys(On on, const Opts& opts, const Loc& loc, const std::string& what);
} // namespace reflectgen
