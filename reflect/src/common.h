#pragma once
// Small helpers shared by every part of reflectgen: libclang strings and
// locations, diagnostics, text, and files.

#include <clang-c/Index.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace reflectgen
{
    namespace fs = std::filesystem;

    struct Loc
    {
        std::string file;
        unsigned line = 0, col = 0;
    };

    std::string take(CXString s); // copies and disposes
    Loc locOf(CXCursor c);

    // Diagnostics in the compiler's own format, so an IDE can jump to them.
    extern int g_errors; // errors reported so far; the run fails if there are any
    void error(const Loc& l, const std::string& m);
    void warning(const Loc& l, const std::string& m);

    std::string trim(std::string_view s);
    std::string cppString(const std::string& s);  // text → C++ string literal
    std::string unquote(const std::string& v);    // "\"x\"" → "x"; anything else unchanged

    bool readFile(const fs::path& p, std::string& out);
    // Leaves a file whose content would not change alone, so nothing downstream rebuilds.
    bool writeIfChanged(const fs::path& p, const std::string& content);
    void writeDepfile(const std::string& depfile, const std::string& out, const std::vector<std::string>& deps);
} // namespace reflectgen
