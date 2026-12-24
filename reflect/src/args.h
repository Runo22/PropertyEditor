#pragma once
// The target's compiler arguments, reduced to what decides how a header parses.

#include <string>
#include <vector>

namespace reflectgen
{
    using Args = std::vector<std::string>;

    // Expands "@file" arguments (one argument per line). False if one can't be read.
    bool expandResponseFiles(Args& args);

    // Drops what has no effect on parsing (listed in `dropped`).
    Args filterArgs(const Args& in, bool clMode, Args* dropped);

    // "<vector>" (a PRECOMPILE_HEADERS entry) → "vector"; a path stays as is.
    std::string unbracket(const std::string& h);

    // Forced includes as plain pairs: "-includeX" / "/FIX" → "-include" | "/FI", "X".
    void normalizeForcedIncludes(Args& args, bool clMode);
    bool hasForcedIncludes(const Args& args);

    // The forced includes removed and the PCH that contains them loaded instead.
    Args withPch(const Args& args, const std::string& pch, bool clMode);
} // namespace reflectgen
