#include "parse.h"
#include "common.h"

#include <cstdio>
#include <filesystem>

namespace reflectgen
{
    // RTTR's own headers are not valid C++20 for clang (type.h uses
    // std::vector<argument> before `argument` is complete; GCC and MSVC accept it).
    static bool inRttr(const std::string& path)
    {
        return path.find("/rttr/") != std::string::npos || path.find("\\rttr\\") != std::string::npos;
    }

    // Only errors in `file` itself and fatal ones (a header that is not found)
    // count. An error inside an included header usually is the difference between
    // clang and the compiler the project really uses, and that compiler has the
    // last word on it: the generated code is compiled by it. Those are kept in
    // `tolerated` and shown as warnings, RTTR's known one only with --verbose.
    Parsed parse(CXIndex index, const std::string& file, const Args& args, unsigned flags, const std::string* replaceText)
    {
        Parsed p;
        std::vector<const char*> argp;
        for (const auto& a : args)
            argp.push_back(a.c_str());
        CXUnsavedFile unsaved{};
        if (replaceText)
        {
            unsaved.Filename = file.c_str();
            unsaved.Contents = replaceText->c_str();
            unsaved.Length = static_cast<unsigned long>(replaceText->size());
        }
        const CXErrorCode ec = clang_parseTranslationUnit2(index, file.c_str(), argp.data(), static_cast<int>(argp.size()),
                                                           replaceText ? &unsaved : nullptr, replaceText ? 1 : 0, flags,
                                                           &p.tu);
        if (ec != CXError_Success || !p.tu)
        {
            p.tu = nullptr;
            p.errors = 1;
            p.messages.push_back("libclang could not parse " + file + " (error " + std::to_string(int(ec)) + ")");
            return p;
        }
        for (unsigned i = 0, n = clang_getNumDiagnostics(p.tu); i < n; ++i)
        {
            CXDiagnostic d = clang_getDiagnostic(p.tu, i);
            const CXDiagnosticSeverity sev = clang_getDiagnosticSeverity(d);
            if (sev >= CXDiagnostic_Error)
            {
                std::string text = take(clang_formatDiagnostic(d, clang_defaultDiagnosticDisplayOptions()));
                CXFile where = nullptr;
                clang_getSpellingLocation(clang_getDiagnosticLocation(d), &where, nullptr, nullptr, nullptr);
                const CXFile mainFile = clang_getFile(p.tu, file.c_str());
                const bool elsewhere = where && mainFile && !clang_File_isEqual(where, mainFile);
                if (sev == CXDiagnostic_Error && elsewhere)
                {
                    // The error may be reported in <vector>: what included or
                    // instantiated it is in the attached notes.
                    bool rttr = inRttr(take(clang_getFileName(where)));
                    CXDiagnosticSet notes = clang_getChildDiagnostics(d);
                    for (unsigned k = 0; !rttr && k < clang_getNumDiagnosticsInSet(notes); ++k)
                    {
                        CXDiagnostic nd = clang_getDiagnosticInSet(notes, k);
                        CXFile nf = nullptr;
                        clang_getSpellingLocation(clang_getDiagnosticLocation(nd), &nf, nullptr, nullptr, nullptr);
                        rttr = nf && inRttr(take(clang_getFileName(nf)));
                        clang_disposeDiagnostic(nd);
                    }
                    p.tolerated.push_back((rttr ? "R" : "W") + text);
                }
                else
                {
                    ++p.errors;
                    p.messages.push_back(std::move(text));
                }
            }
            clang_disposeDiagnostic(d);
        }
        return p;
    }

    void reportTolerated(const Parsed& p, bool verbose)
    {
        for (const std::string& m : p.tolerated)
            if (verbose || m[0] == 'W')
                std::fprintf(stderr, "reflectgen: warning: in an included header (generating anyway): %s\n", m.c_str() + 1);
    }

    void release(Parsed& p)
    {
        if (p.tu)
            clang_disposeTranslationUnit(p.tu);
        p.tu = nullptr;
    }

    // Every file the TU read, for a Ninja depfile. libclang may report
    // "/../lib/gcc/..."-style paths; Ninja would normalise those lexically into
    // files that don't exist and rerun us forever, so resolve them for real.
    std::vector<std::string> inclusions(CXTranslationUnit tu)
    {
        std::vector<std::string> deps;
        clang_getInclusions(
            tu,
            [](CXFile f, CXSourceLocation*, unsigned, CXClientData d) {
                std::error_code ec;
                const fs::path p = fs::weakly_canonical(fs::path(take(clang_getFileName(f))), ec);
                if (!ec && fs::exists(p, ec))
                    static_cast<std::vector<std::string>*>(d)->push_back(p.generic_string());
            },
            &deps);
        return deps;
    }
} // namespace reflectgen
