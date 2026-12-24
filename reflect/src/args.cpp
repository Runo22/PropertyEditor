#include "args.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <initializer_list>

namespace reflectgen
{
    // ── compiler arguments ────────────────────────────────────────────────────────
    //
    // reflect_generate passes the target's include dirs, defines, COMPILE_OPTIONS
    // and CMAKE_CXX_FLAGS. Only what changes how a header PARSES is kept; the rest
    // (warnings, optimisation, code generation, GCC-only flags clang rejects) is
    // dropped so a foreign flag can never break the parse.

    static bool startsWithAny(const std::string& a, std::initializer_list<const char*> prefixes)
    {
        for (const char* p : prefixes)
            if (a.rfind(p, 0) == 0)
                return true;
        return false;
    }

    // Returns how many arguments starting at args[i] to keep (0 = drop args[i]).
    // Options that may take their value as the next argument count as 2.
    static size_t keepArg(const Args& args, size_t i, bool clMode)
    {
        const std::string& a = args[i];
        const bool hasNext = i + 1 < args.size();
        if (a == "--driver-mode=cl")
            return 1;
        if (clMode && (a[0] == '/' || a[0] == '-') && a.size() > 1)
        {
            const std::string o = a.substr(1); // cl accepts both /X and -X
            static const char* const pairable[] = { "FI", "I", "D", "U", "external:I", "imsvc" };
            for (const char* p : pairable)
                if (o == p)
                    return hasNext ? 2 : 0;
            if (startsWithAny(o, { "FI", "D", "U", "I", "external:I", "imsvc", "Zc:", "std:", "EH", "GR", "Zp",
                                   "vm", "source-charset:", "execution-charset:", "clang:" })
                || o == "J" || o == "utf-8" || o == "permissive" || o == "permissive-" || o == "TP"
                // runtime library: /MDd and /MTd define _DEBUG, which the headers see
                || o == "MD" || o == "MDd" || o == "MT" || o == "MTd" || o == "LD" || o == "LDd")
                return 1;
            if (o == "Xclang")
                return hasNext ? 2 : 0;
            return 0;
        }
        static const char* const pairable[] = { "-I", "-D", "-U", "-isystem", "-iquote", "-idirafter",
                                                "-include", "-imacros", "-x", "-Xclang" };
        for (const char* p : pairable)
            if (a == p)
                return hasNext ? 2 : 0;
        if (startsWithAny(a, { "-I", "-D", "-U", "-isystem", "-iquote", "-idirafter", "-std=", "--target=",
                               "-stdlib=", "-include", "-imacros" }))
            return 1;
        static const char* const flags[] = { "-fms-extensions", "-fms-compatibility", "-fdeclspec", "-fchar8_t",
                                             "-fno-char8_t", "-fsigned-char", "-funsigned-char", "-fshort-wchar",
                                             "-frtti", "-fno-rtti", "-fexceptions", "-fno-exceptions",
                                             "-m32", "-m64", "-nostdinc", "-nostdinc++", "-pthread" };
        for (const char* f : flags)
            if (a == f)
                return 1;
        return 0;
    }

    Args filterArgs(const Args& in, bool clMode, Args* dropped)
    {
        Args out;
        for (size_t i = 0; i < in.size();)
        {
            if (in[i].empty())
            {
                ++i; // an empty genex expansion
                continue;
            }
            const size_t n = keepArg(in, i, clMode);
            if (n == 0)
            {
                if (dropped)
                    dropped->push_back(in[i]);
                ++i;
                continue;
            }
            for (size_t k = 0; k < n; ++k)
                out.push_back(in[i + k]);
            i += n;
        }
        return out;
    }

    // Expand "@file" arguments: one argument per line (no quoting, so paths with
    // spaces need nothing special). reflect_generate writes such a file per target,
    // which also keeps long include lists clear of command-line length limits.
    bool expandResponseFiles(Args& args)
    {
        Args out;
        for (const auto& a : args)
        {
            if (a.size() < 2 || a[0] != '@')
            {
                out.push_back(a);
                continue;
            }
            std::ifstream in(a.substr(1), std::ios::binary);
            if (!in)
            {
                std::fprintf(stderr, "reflectgen: cannot read response file %s\n", a.c_str() + 1);
                return false;
            }
            std::string line;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (!line.empty())
                    out.push_back(line);
            }
        }
        args.swap(out);
        return true;
    }

    std::string unbracket(const std::string& h)
    {
        if (h.size() > 2 && h.front() == '<' && h.back() == '>')
            return h.substr(1, h.size() - 2);
        return h;
    }

    // "-includeX" / "/FIX" → ("-include" | "/FI", "X"), and "<vector>" → "vector",
    // so forced includes can be found (and swapped for a PCH) as plain pairs.
    void normalizeForcedIncludes(Args& args, bool clMode)
    {
        Args out;
        for (size_t i = 0; i < args.size(); ++i)
        {
            const std::string& a = args[i];
            const bool clFi = clMode && (a.rfind("/FI", 0) == 0 || a.rfind("-FI", 0) == 0);
            const bool gccInc = !clMode && a.rfind("-include", 0) == 0 && a.rfind("-include-pch", 0) != 0;
            if (!clFi && !gccInc)
            {
                out.push_back(a);
                continue;
            }
            const size_t flagLen = clFi ? 3 : 8;
            std::string value = a.size() > flagLen ? a.substr(flagLen) : (i + 1 < args.size() ? args[++i] : "");
            if (value.empty())
                continue;
            out.push_back(clFi ? "/FI" : "-include");
            out.push_back(unbracket(value));
        }
        args.swap(out);
    }

    static bool isForcedInclude(const std::string& a)
    {
        return a == "/FI" || a == "-include";
    }

    bool hasForcedIncludes(const Args& args)
    {
        return std::any_of(args.begin(), args.end(), isForcedInclude);
    }

    Args withPch(const Args& args, const std::string& pch, bool clMode)
    {
        Args out;
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (isForcedInclude(args[i]))
            {
                ++i; // and its value
                continue;
            }
            out.push_back(args[i]);
        }
        if (clMode)
            out.insert(out.end(), { "-Xclang", "-include-pch", "-Xclang", pch });
        else
            out.insert(out.end(), { "-include-pch", pch });
        out.insert(out.end(), { "-Xclang", "-fallow-pch-with-compiler-errors" }); // as it was built
        return out;
    }
} // namespace reflectgen
