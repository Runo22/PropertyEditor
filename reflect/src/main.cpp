// reflectgen — reads the REFLECT / PROP / METHOD annotations (reflect/Reflect.h) of
// one header and writes code from them:
//   * a .cpp registering the types with RTTR, flecs and the rpe property editor,
//   * whatever your own templates make of the model (docs/templates.md),
//   * the model itself, as JSON (docs/model.md).
// Uses only the libclang C API, which ships with the official LLVM installers.
//
//   analyze.cpp            libclang → model.h, with every check of the annotations
//   emit_registration.cpp  model → registration code
//   model_json.cpp         model → JSON
//   templates.cpp          JSON + template → anything
//   parse.cpp, args.cpp    running libclang with the target's compiler arguments

#include "analyze.h"
#include "args.h"
#include "attributes.h"
#include "common.h"
#include "emit_registration.h"
#include "model_json.h"
#include "parse.h"
#include "templates.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

using namespace reflectgen;

namespace
{
    struct TemplateJob
    {
        std::string file, out;
        Json vars = Json::object(); // --set after this --template
    };

    struct Options
    {
        std::string header;
        std::string out;       // registration code
        std::string modelOut;  // the JSON model
        std::vector<TemplateJob> templates;
        std::vector<std::string> keysFrom; // templates that run later, for the keys they allow
        std::vector<std::string> merge; // models to run the templates over instead of a header
        std::string emitPch;

        std::string depfile, stamp, include, target, marker = "REFLECT", pch;
        Backends backends;
        std::vector<std::string> preincludes;
        Json vars = Json::object(); // --set before any --template
        bool defaultAll = false, allowErrors = false, verbose = false;
        Args cargs;
    };

    int usage()
    {
        std::fprintf(stderr,
                     "usage: reflectgen <header> <outputs> [options] -- <compiler args>\n"
                     "  outputs, any of:\n"
                     "    -o <file.cpp>                 registration code (RTTR, flecs, rpe)\n"
                     "    --template <template> <file>  what a template makes of the model; may repeat\n"
                     "    --model <file.json>           the model itself\n"
                     "  options:\n"
                     "    --backends rttr,flecs,rpe     what -o registers with (default: all three)\n"
                     "    --default-fields explicit|all field selection of a REFLECT type that doesn't say\n"
                     "    --allow-key <where>:<key>     a key of yours; where: type enum field method constructor\n"
                     "                                  function value (a template can list its keys itself)\n"
                     "    --keys-from <template>        allow the keys of a template that runs later (--merge)\n"
                     "    --set <name>=<value>          vars.<name> in the --template before it (first: in all)\n"
                     "    --target <name>               the build target, for templates\n"
                     "    --include <spelling>          how generated code includes the header\n"
                     "    --marker <text>               name of the REFLECT macro, if renamed\n"
                     "    --preinclude <header>         a header the compiler always sees first; may repeat\n"
                     "    --pch <file>                  made by --emit-pch from the same arguments\n"
                     "    --depfile <file>  --stamp <file>  --allow-errors  --verbose\n"
                     "\n"
                     "       reflectgen --merge <model.json>... [--template <template> <file>]... [--model <file.json>]\n"
                     "           runs templates over the models of many headers at once, or joins the models\n"
                     "       reflectgen --emit-pch <out.pch> [--depfile <file>] [--preinclude <header>]... -- <compiler args>\n"
                     "\n"
                     "Any argument may be @file: one argument per line.\n");
        return 2;
    }

    bool parseCommandLine(Args args, Options& o)
    {
        if (!expandResponseFiles(args))
            return false;
        for (size_t i = 0; i < args.size(); ++i)
        {
            const std::string& a = args[i];
            const auto next = [&]() -> std::string { return i + 1 < args.size() ? args[++i] : std::string(); };
            if (a == "--")
            {
                o.cargs.assign(args.begin() + static_cast<long>(i) + 1, args.end());
                break;
            }
            if (a == "-o")
                o.out = next();
            else if (a == "--template")
            {
                TemplateJob t;
                t.file = next();
                t.out = next();
                if (t.out.empty() || t.out[0] == '-')
                {
                    std::fprintf(stderr, "reflectgen: --template needs a template and an output file\n");
                    return false;
                }
                o.templates.push_back(std::move(t));
            }
            else if (a == "--keys-from")
                o.keysFrom.push_back(next());
            else if (a == "--model")
                o.modelOut = next();
            else if (a == "--merge")
                while (i + 1 < args.size() && args[i + 1][0] != '-')
                    o.merge.push_back(next());
            else if (a == "--emit-pch")
                o.emitPch = next();
            else if (a == "--depfile")
                o.depfile = next();
            else if (a == "--stamp")
                o.stamp = next();
            else if (a == "--include")
                o.include = next();
            else if (a == "--target")
                o.target = next();
            else if (a == "--marker")
                o.marker = next();
            else if (a == "--pch")
                o.pch = next();
            else if (a == "--default-fields")
                o.defaultAll = next() == "all";
            else if (a == "--backends")
            {
                std::string bad;
                if (!parseBackends(next(), o.backends, bad))
                {
                    std::fprintf(stderr, "reflectgen: unknown backend '%s' (rttr, flecs, rpe)\n", bad.c_str());
                    return false;
                }
            }
            else if (a == "--allow-key")
            {
                const std::string v = next();
                const size_t colon = v.find(':');
                if (colon == std::string::npos || !allowKey(v.substr(0, colon), v.substr(colon + 1)))
                {
                    std::fprintf(stderr, "reflectgen: --allow-key %s: expected <where>:<key>\n", v.c_str());
                    return false;
                }
            }
            else if (a == "--set")
            {
                const std::string v = next();
                const size_t eq = v.find('=');
                (o.templates.empty() ? o.vars : o.templates.back().vars)[v.substr(0, eq)] =
                    eq == std::string::npos ? std::string("true") : v.substr(eq + 1);
            }
            else if (a == "--preinclude")
            {
                const std::string h = unbracket(next());
                if (!h.empty())
                    o.preincludes.push_back(h);
            }
            else if (a == "--allow-errors")
                o.allowErrors = true;
            else if (a == "--verbose")
                o.verbose = true;
            else if (!a.empty() && a[0] == '-')
            {
                std::fprintf(stderr, "reflectgen: unknown option %s\n", a.c_str());
                return false;
            }
            else if (o.header.empty())
                o.header = a;
            else
            {
                std::fprintf(stderr, "reflectgen: one header at a time, but got %s and %s\n", o.header.c_str(), a.c_str());
                return false;
            }
        }
        if (!o.emitPch.empty())
            return o.header.empty();
        if (!o.merge.empty())
            return o.header.empty() && (!o.templates.empty() || !o.modelOut.empty());
        return !o.header.empty() && (!o.out.empty() || !o.modelOut.empty() || !o.templates.empty());
    }

    bool write(const std::string& file, const std::string& content)
    {
        if (writeIfChanged(file, content))
            return true;
        std::fprintf(stderr, "reflectgen: cannot write %s\n", file.c_str());
        return false;
    }

    // Marks the run as done for the build system. Outputs keep their time stamp when
    // their content is the same, so something else has to say "up to date".
    bool finish(const Options& o, const std::string& firstOutput, const std::vector<std::string>& deps)
    {
        if (!o.stamp.empty())
        {
            std::error_code ec;
            fs::create_directories(fs::absolute(o.stamp).parent_path(), ec);
            std::ofstream s(o.stamp, std::ios::trunc);
            s << "reflectgen\n";
            if (!s)
            {
                std::fprintf(stderr, "reflectgen: cannot write %s\n", o.stamp.c_str());
                return false;
            }
        }
        writeDepfile(o.depfile, o.stamp.empty() ? firstOutput : o.stamp, deps);
        return true;
    }

    std::string firstOutput(const Options& o)
    {
        return !o.out.empty() ? o.out : !o.modelOut.empty() ? o.modelOut : o.templates.front().out;
    }

    bool runTemplates(const Options& o, Json model, bool reflectsSomething, std::vector<std::string>& deps)
    {
        std::vector<std::string> results;
        for (const TemplateJob& t : o.templates)
        {
            model["vars"] = o.vars;
            model["vars"].update(t.vars);
            std::string text; // a header that reflects nothing: an empty file, whatever its format
            if (reflectsSomething && !renderTemplate(t.file, model, text, deps))
                return false;
            results.push_back(std::move(text));
        }
        for (size_t i = 0; i < results.size(); ++i) // only once all of them went through
            if (!write(o.templates[i].out, results[i]))
                return false;
        return true;
    }

    // ── one header ───────────────────────────────────────────────────────────────

    // The arguments libclang gets: the target's, with the annotations switched on.
    Args compilerArguments(const Options& o, bool clMode)
    {
        Args dropped;
        Args args = filterArgs(o.cargs, clMode, &dropped);
        // Headers the target's sources always see first (forced includes, PCH): a
        // header that relies on them is not self-contained but must still parse.
        for (const auto& h : o.preincludes)
        {
            args.emplace_back(clMode ? "/FI" : "-include");
            args.push_back(h);
        }
        normalizeForcedIncludes(args, clMode);
        if (clMode)
        {
            args.emplace_back("/TP");
            args.emplace_back("/DREFLECT_PARSE");
            // The MSVC STL #errors on Clang versions it was not released with; we only
            // need the declarations, so don't let the installed LLVM's age block parsing.
            args.emplace_back("/D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH");
        }
        else
        {
            args.insert(args.begin(), { "-x", "c++" });
            args.emplace_back("-DREFLECT_PARSE");
        }
        args.emplace_back("-Wno-pragma-once-outside-header");
        if (o.verbose && !dropped.empty())
        {
            std::fprintf(stderr, "reflectgen: ignored (no effect on parsing):");
            for (const auto& a : dropped)
                std::fprintf(stderr, " %s", a.c_str());
            std::fprintf(stderr, "\n");
        }
        return args;
    }

    void logArgs(const Options& o, const std::string& what, const Args& args)
    {
        if (!o.verbose)
            return;
        std::fprintf(stderr, "reflectgen: %s with:", what.c_str());
        for (const auto& a : args)
            std::fprintf(stderr, " %s", a.c_str());
        std::fprintf(stderr, "\n");
    }

    void printMessages(const Parsed& p)
    {
        for (const auto& m : p.messages)
            std::fprintf(stderr, "%s\n", m.c_str());
    }

    struct Index
    {
        CXIndex i = clang_createIndex(/*excludePCH*/ 0, /*displayDiagnostics*/ 0);
        Index() = default;
        Index(const Index&) = delete;
        Index& operator=(const Index&) = delete;
        ~Index() { clang_disposeIndex(i); }
    };

    // Precompile the forced includes once for the whole target.
    int emitPch(const Options& o, Args args)
    {
        // No forced includes → nothing to precompile; an empty file tells the
        // per-header steps to parse normally.
        if (!hasForcedIncludes(args))
            return write(o.emitPch, "") && finish(o, o.emitPch, {}) ? 0 : 1;
        const std::string main = o.emitPch + ".hpp"; // an empty, in-memory main file
        const std::string empty;
        // An error inside a header (see parse()) must not cost the whole target its PCH.
        args.insert(args.end(), { "-Xclang", "-fallow-pch-with-compiler-errors" });
        logArgs(o, "precompiling " + o.emitPch, args);
        std::error_code ec;
        fs::create_directories(fs::absolute(o.emitPch).parent_path(), ec);
        const Index index;
        Parsed p = parse(index.i, main, args,
                         CXTranslationUnit_Incomplete | CXTranslationUnit_ForSerialization
                             | CXTranslationUnit_SkipFunctionBodies,
                         &empty);
        if (p.errors || clang_saveTranslationUnit(p.tu, o.emitPch.c_str(), clang_defaultSaveOptions(p.tu)) != CXSaveError_None)
        {
            // Not fatal: the per-header steps fall back to parsing without it.
            std::fprintf(stderr, "reflectgen: warning: could not precompile the forced includes; parsing without a PCH\n");
            printMessages(p);
            write(o.emitPch, "");
        }
        reportTolerated(p, o.verbose);
        const bool ok = finish(o, o.emitPch, p.tu ? inclusions(p.tu) : std::vector<std::string>{});
        release(p);
        return ok ? 0 : 1;
    }

    // Parses the header, on top of the target's PCH when there is a usable one.
    // Prints what went wrong and returns no translation unit if it doesn't parse.
    Parsed parseHeader(const Options& o, CXIndex index, const Args& args, bool clMode, const std::string& headerText)
    {
        const unsigned flags = CXTranslationUnit_SkipFunctionBodies | CXTranslationUnit_KeepGoing;
        std::error_code ec;
        const bool usePch = !o.pch.empty() && hasForcedIncludes(args) && fs::file_size(o.pch, ec) > 0 && !ec;
        Parsed p;
        if (usePch)
        {
            const Args pchArgs = withPch(args, o.pch, clMode);
            logArgs(o, "parsing " + o.header, pchArgs);
            p = parse(index, o.header, pchArgs, flags);
            if (p.errors)
            {
                // A stale or mismatched PCH must never make the result wrong: parse
                // again the slow way and report only what that parse says.
                if (o.verbose)
                    std::fprintf(stderr, "reflectgen: %s did not parse with %s; retrying without it\n", o.header.c_str(),
                                 o.pch.c_str());
                release(p);
                p = Parsed{};
            }
        }
        if (!p.tu)
        {
            logArgs(o, "parsing " + o.header, args);
            p = parse(index, o.header, args, flags);
            p.usedFallback = usePch;
        }
        if (!p.tu || (p.errors && !o.allowErrors))
        {
            printMessages(p);
            if (p.tu)
                std::fprintf(stderr, "reflectgen: %d parse error(s) in %s (pass --allow-errors to generate anyway)\n", p.errors,
                             o.header.c_str());
            release(p);
            return p;
        }
        reportTolerated(p, o.verbose);

        // A REFLECT alias of a class template instantiation (using Vec3f REFLECT() =
        // Vec3<float>;) has no members until something needs the type complete:
        // parse once more with a sizeof() of each such alias appended (in memory).
        const std::vector<std::string> aliases = incompleteAliases(p.tu);
        if (aliases.empty())
            return p;
        std::string text = headerText + "\n// reflectgen: complete the REFLECT aliases\n";
        for (const auto& a : aliases)
            text += "static_assert(sizeof(::" + a + ") > 0, \"\");\n";
        const Args again = usePch && !p.usedFallback ? withPch(args, o.pch, clMode) : args;
        release(p);
        p = parse(index, o.header, again, flags, &text);
        if (!p.tu || (p.errors && !o.allowErrors))
        {
            printMessages(p);
            std::fprintf(stderr, "reflectgen: %s: could not instantiate the REFLECT aliases\n", o.header.c_str());
            release(p);
        }
        return p;
    }

    // PROP and the like, but no REFLECT anywhere: parsed all the same, to say that they
    // do nothing.
    bool forgotReflect(const std::string& text)
    {
        if (text.find("reflect/Reflect.h") == std::string::npos)
            return false;
        for (const char* macro : { "PROP(", "METHOD(", "CTOR(" })
            if (text.find(macro) != std::string::npos)
                return true;
        return false;
    }

    int runHeader(const Options& o, const Args& args, bool clMode, const std::string& headerText)
    {
        Module m;
        m.header = fs::absolute(o.header).generic_string();
        m.include = o.include.empty() ? "\"" + m.header + "\"" : o.include;

        std::vector<std::string> deps;
        // Fast path: a header that never mentions the marker (the REFLECT macro name)
        // cannot declare anything. Write empty results without parsing, so running
        // reflectgen on every header of a target costs next to nothing. (No libclang
        // call either: on Windows its DLL is loaded by the first one.)
        const bool marked = o.marker.empty() || headerText.find(o.marker) != std::string::npos || forgotReflect(headerText);
        if (marked)
        {
            const Index index;
            Parsed p = parseHeader(o, index.i, args, clMode, headerText);
            if (!p.tu)
                return 1;
            analyze(p.tu, { o.defaultAll, !o.out.empty() && o.backends.rttr }, m);
            deps = inclusions(p.tu);
            release(p);
            if (g_errors)
                return 1;
        }
        else
            deps.push_back(fs::weakly_canonical(m.header).generic_string());

        const Json model = modelJson(m, o.target);
        if (!runTemplates(o, model, !m.items.empty(), deps))
            return 1;
        if (!o.modelOut.empty() && !write(o.modelOut, dumpModel(model)))
            return 1;
        if (!o.out.empty() && !write(o.out, emitRegistration(m, o.backends)))
            return 1;
        return finish(o, firstOutput(o), deps) ? 0 : 1;
    }

    // ── many headers ─────────────────────────────────────────────────────────────

    int runMerge(const Options& o)
    {
        std::vector<Json> models;
        for (const std::string& f : o.merge)
        {
            std::string text;
            if (!readFile(f, text))
            {
                std::fprintf(stderr, "reflectgen: cannot read %s\n", f.c_str());
                return 1;
            }
            Json j = Json::parse(text, nullptr, /*allow_exceptions*/ false);
            if (j.is_discarded())
            {
                std::fprintf(stderr, "reflectgen: %s is not JSON\n", f.c_str());
                return 1;
            }
            models.push_back(std::move(j));
        }
        Json merged;
        if (!mergeModels(models, o.target, merged))
        {
            std::fprintf(stderr, "reflectgen: a model of another version; delete the generated files and build again\n");
            return 1;
        }
        std::vector<std::string> deps;
        if (!runTemplates(o, merged, true, deps))
            return 1;
        if (!o.modelOut.empty() && !write(o.modelOut, dumpModel(merged)))
            return 1;
        return finish(o, firstOutput(o), deps) ? 0 : 1;
    }
} // namespace

static int run(int argc, char** argv)
{
    Options o;
    if (!parseCommandLine(Args(argv + 1, argv + argc), o))
        return usage();

    // Before analyze(): the templates say which keys exist.
    for (const TemplateJob& t : o.templates)
        if (!loadTemplateHeader(t.file))
            return 1;
    for (const std::string& f : o.keysFrom)
        if (!loadTemplateHeader(f))
            return 1;
    if (!o.merge.empty())
        return runMerge(o);

    std::string headerText;
    if (o.emitPch.empty() && !readFile(o.header, headerText))
    {
        std::fprintf(stderr, "reflectgen: cannot read %s\n", o.header.c_str());
        return 1;
    }
    const bool clMode = std::find(o.cargs.begin(), o.cargs.end(), "--driver-mode=cl") != o.cargs.end();
    const Args args = compilerArguments(o, clMode);
    return o.emitPch.empty() ? runHeader(o, args, clMode, headerText) : emitPch(o, args);
}

int main(int argc, char** argv)
{
    try
    {
        return run(argc, argv);
    }
    catch (const std::exception& e) // a file system error, say
    {
        std::fprintf(stderr, "reflectgen: %s\n", e.what());
        return 1;
    }
}
