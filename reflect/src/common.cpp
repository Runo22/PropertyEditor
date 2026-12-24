#include "common.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace reflectgen
{
    std::string take(CXString s)
    {
        const char* c = clang_getCString(s);
        std::string r = c ? c : "";
        clang_disposeString(s);
        return r;
    }

    Loc locOf(CXCursor c)
    {
        CXFile f = nullptr;
        unsigned line = 0, col = 0, off = 0;
        clang_getSpellingLocation(clang_getCursorLocation(c), &f, &line, &col, &off);
        return { f ? take(clang_getFileName(f)) : std::string("<unknown>"), line, col };
    }

    int g_errors = 0;

    static void report(const Loc& l, const char* severity, const std::string& msg)
    {
#ifdef _WIN32 // MSVC format, so Visual Studio's error list can jump to it
        std::fprintf(stderr, "%s(%u,%u): %s RG0001: %s\n", l.file.c_str(), l.line, l.col, severity, msg.c_str());
#else
        std::fprintf(stderr, "%s:%u:%u: %s: %s\n", l.file.c_str(), l.line, l.col, severity, msg.c_str());
#endif
    }
    void error(const Loc& l, const std::string& m)
    {
        ++g_errors;
        report(l, "error", m);
    }
    void warning(const Loc& l, const std::string& m)
    {
        report(l, "warning", m);
    }

    std::string trim(std::string_view s)
    {
        size_t b = 0, e = s.size();
        while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
            ++b;
        while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
            --e;
        return std::string(s.substr(b, e - b));
    }

    std::string cppString(const std::string& s)
    {
        std::string r = "\"";
        for (char c : s)
        {
            if (c == '"' || c == '\\')
                r += '\\';
            r += c;
        }
        return r + "\"";
    }

    std::string unquote(const std::string& v)
    {
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            return v.substr(1, v.size() - 2);
        return v;
    }

    bool readFile(const fs::path& p, std::string& out)
    {
        std::ifstream in(p, std::ios::binary);
        if (!in)
            return false;
        std::stringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    bool writeIfChanged(const fs::path& p, const std::string& content)
    {
        std::string old;
        if (readFile(p, old) && old == content)
            return true;
        if (p.has_parent_path())
            fs::create_directories(p.parent_path());
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << content;
        return static_cast<bool>(out);
    }

    static std::string depEscape(std::string s)
    {
        std::string r;
        for (char c : s)
        {
            if (c == ' ' || c == '#')
                r += '\\';
            if (c == '$')
                r += '$';
            r += c;
        }
        return r;
    }

    void writeDepfile(const std::string& depfile, const std::string& out, const std::vector<std::string>& deps)
    {
        if (depfile.empty())
            return;
        std::string dep = depEscape(fs::path(out).generic_string()) + ":";
        for (const auto& p : deps)
            dep += " \\\n  " + depEscape(p);
        dep += "\n";
        writeIfChanged(depfile, dep);
    }
} // namespace reflectgen
