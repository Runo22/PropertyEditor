#pragma once
// Turns a parsed header into the model: finds the REFLECT declarations of the
// main file, checks their keys and members and reports misuse at the source line.

#include "model.h"

namespace reflectgen
{
    // "::ns::T" style names without a leading ::; ok is false for a type another
    // file cannot name (local, unnamed, in an anonymous namespace).
    Scope scopeOf(CXCursor c);

    // REFLECT aliases of class template instantiations nothing has instantiated yet.
    std::vector<std::string> incompleteAliases(CXTranslationUnit tu);

    struct AnalyzeOptions
    {
        bool defaultAll = false; // fields of a type that says neither all nor explicit
        bool forRttr = true;     // also check what only a registration with RTTR needs
    };
    void analyze(CXTranslationUnit tu, const AnalyzeOptions& options, Module& out);
} // namespace reflectgen
