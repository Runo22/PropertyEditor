#pragma once
// libclang: parsing one header, and the target's precompiled forced includes.

#include "args.h"

#include <clang-c/Index.h>

#include <string>
#include <vector>

namespace reflectgen
{
    struct Parsed
    {
        CXTranslationUnit tu = nullptr;
        int errors = 0; // that stop the generation: see parse()
        bool usedFallback = false; // parsed without the PCH after it failed
        std::vector<std::string> messages; // formatted error diagnostics
        std::vector<std::string> tolerated; // errors inside OTHER headers
    };

    // Parse `file` (with its contents replaced by `replaceText`, if given).
    Parsed parse(CXIndex index, const std::string& file, const Args& args, unsigned flags,
                 const std::string* replaceText = nullptr);
    void reportTolerated(const Parsed& p, bool verbose);
    void release(Parsed& p);

    // Every file the translation unit read, for a depfile.
    std::vector<std::string> inclusions(CXTranslationUnit tu);
} // namespace reflectgen
