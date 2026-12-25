#include "emit_registration.h"
#include "attributes.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>
#include <sstream>

namespace reflectgen
{
    namespace
    {
        // ── RTTR metadata ────────────────────────────────────────────────────────────

        std::string hint(const char* key, const std::string& value)
        {
            return "::reflect::meta(::reflect::hint::" + std::string(key) + ", " + value + ")";
        }

        // meta.<name> = value, on anything RTTR takes metadata for
        void addUserMeta(const Opts& attrs, std::vector<std::string>& md)
        {
            for (const Opt& o : attrs)
                if (o.key.rfind("meta.", 0) == 0)
                    md.push_back("::reflect::meta(" + cppString(o.key.substr(5)) + ", " + (o.hasValue ? o.value : "true") + ")");
        }

        std::vector<std::string> metadataFor(const Field& f)
        {
            std::vector<std::string> md;
            bool flagsAdded = false;
            for (const Opt& o : f.attrs)
            {
                if (o.key == "min")
                    md.push_back(hint("Min", o.value));
                else if (o.key == "max")
                    md.push_back(hint("Max", o.value));
                else if (o.key == "step")
                    md.push_back(hint("Step", o.value));
                else if (o.key == "decimals")
                    md.push_back(hint("Decimals", o.value));
                else if (o.key == "label")
                    md.push_back(hint("Label", o.value));
                else if (o.key == "tooltip")
                    md.push_back(hint("Tooltip", o.value));
                else if (o.key == "units")
                    md.push_back(hint("Units", o.value));
                else if (o.key == "category")
                    md.push_back(hint("Category", o.value));
                else if (o.key == "readonly")
                    md.push_back(hint("ReadOnly", o.hasValue ? o.value : "true"));
                else if (o.key == "editor")
                    md.push_back(hint("Editor", cppString(o.value)));
                else if (o.key == "slider" || o.key == "color" || o.key == "file" || o.key == "savefile" || o.key == "dir"
                         || o.key == "text")
                    md.push_back(hint("Editor", cppString(o.key)));
                else if (o.key == "flags")
                {
                    md.push_back(hint("Flags", o.hasValue ? o.value : "true"));
                    flagsAdded = true;
                }
            }
            if (f.flagsEnum && !flagsAdded)
                md.push_back(hint("Flags", "true"));
            addUserMeta(f.attrs, md);
            return md;
        }

        std::vector<std::string> metadataFor(const Record& r)
        {
            std::vector<std::string> md;
            if (r.readOnly) // read-only wherever the type appears
                md.push_back(hint("ReadOnly", "true"));
            if (const Opt* o = findOpt(r.attrs, "element_label"))
                md.push_back(hint("ElementLabel", o->value));
            if (const Opt* o = findOpt(r.attrs, "element_value"))
                md.push_back(hint("ElementValue", o->value));
            addUserMeta(r.attrs, md);
            return md;
        }

        // What follows a method or a constructor: parameter names, policies, metadata.
        std::vector<std::string> extrasFor(const Opts& attrs, const std::vector<Param>& params)
        {
            std::vector<std::string> x;
            if (!params.empty())
            {
                std::string names;
                for (const Param& p : params)
                    names += (names.empty() ? "" : ", ") + cppString(p.name);
                x.push_back("::rttr::parameter_names(" + names + ")");
            }
            if (const Opt* o = findOpt(attrs, "label"))
                x.push_back(hint("Label", o->value));
            if (const Opt* o = findOpt(attrs, "tooltip"))
                x.push_back(hint("Tooltip", o->value));
            addUserMeta(attrs, x);
            return x;
        }

        std::string nameOr(const Opts& attrs, const std::string& fallback)
        {
            const Opt* o = findOpt(attrs, "name");
            return o && o->hasValue ? o->value : cppString(fallback);
        }

        std::string joined(const std::vector<std::string>& v, const char* separator)
        {
            std::string s;
            for (const std::string& e : v)
                s += (s.empty() ? "" : separator) + e;
            return s;
        }

        // ── pieces ───────────────────────────────────────────────────────────────────

        void emitUsing(std::ostringstream& o, const Scope& s, const char* indent)
        {
            if (s.nsParts.empty())
                return;
            std::string ns;
            for (const auto& p : s.nsParts)
                ns += "::" + p;
            o << indent << "using namespace " << ns << "; // values may name constants unqualified\n";
        }

        // The function slots of one reflect::TypeEntry ("nullptr" when absent).
        struct EntryFns
        {
            std::string rttr = "nullptr", type = "nullptr", bridge = "nullptr", unbridge = "nullptr";
            std::string flecs = "nullptr", ready = "nullptr", id = "nullptr";
        };

        // `id` is unique per generated file AND per header (see fileTag), so several
        // .gen.cpp files can share one translation unit (CMake UNITY_BUILD, batching).
        void emitEntry(std::ostringstream& o, const std::string& id, const std::string& name, const EntryFns& f)
        {
            o << "namespace\n{\n    ::reflect::TypeEntry s_entry_" << id << "{ " << cppString(name) << ",\n#if REFLECT_WITH_RTTR\n        "
              << f.rttr << ", " << f.type << ", " << f.bridge << ", " << f.unbridge << ",\n#endif\n#if REFLECT_WITH_FLECS\n        " << f.flecs
              << ", " << f.ready << ", " << f.id << ",\n#endif\n    };\n    ::reflect::detail::AutoLink s_link_"
              << id << "{ s_entry_" << id << " };\n}\n\n";
        }

        // Every property is a statement of its own calling a function that is not
        // inlined, not one long chain: a component of 400 fields compiles in a quarter
        // of the time (GCC -O2: 33 s → 5 s) and stays clear of MSVC's nesting limits.
        void emitProperty(std::ostringstream& o, const Field& f)
        {
            const std::string name = nameOr(f.attrs, f.name);
            if (!f.notInRttr.empty())
            {
                o << "            // skipped " << f.name << ": RTTR cannot hold '" << f.typeSpelling << "', " << f.notInRttr << "\n";
                return;
            }
            if (f.getterExpr.empty())
                o << "            ::reflect::property" << (f.isConst ? "_readonly" : "") << "(rg_class, " << name << ", " << f.memberExpr;
            else if (f.setterExpr.empty())
                o << "            ::reflect::property_readonly(rg_class, " << name << ", " << f.getterExpr;
            else
                o << "            ::reflect::property(rg_class, " << name << ", ::reflect::accessor(" << f.getterExpr << ", "
                  << f.setterExpr << ")";
            for (const std::string& m : metadataFor(f))
                o << ",\n                " << m;
            o << ");\n";
        }

        // ── one type ─────────────────────────────────────────────────────────────────

        void emitRttr(std::ostringstream& o, const Record& r, const std::string& T)
        {
            o << "        static void reg_rttr()\n        {\n";
            emitUsing(o, r.scope, "            ");
            o << "            ::rttr::registration::class_<" << T << "> rg_class(" << r.rttrName << ");\n";
            const auto classMeta = metadataFor(r);
            if (!classMeta.empty())
                o << "            rg_class(" << joined(classMeta, ",\n                ") << ");\n";

            bool hasDefault = false;
            for (const Constructor& k : r.constructors)
            {
                std::vector<std::string> types;
                for (const Param& p : k.params)
                    types.push_back(p.canonicalType);
                hasDefault |= types.empty();
                std::vector<std::string> x = extrasFor(k.attrs, k.params);
                const Opt* policy = findOpt(k.attrs, "policy");
                x.insert(x.begin(), !policy || policy->value == "shared" ? "::rttr::policy::ctor::as_std_shared_ptr"
                                    : policy->value == "object"          ? "::rttr::policy::ctor::as_object"
                                                                         : "::rttr::policy::ctor::as_raw_ptr");
                o << "            rg_class.constructor<" << joined(types, ", ") << ">()(" << joined(x, ", ") << ");\n";
            }
            if (hasOpt(r.attrs, "create") && !hasDefault)
                o << "            rg_class.constructor<>();\n";

            for (const Field& f : r.fields)
                if (!f.rttrInherited)
                    emitProperty(o, f);
            for (const Method& m : r.methods)
            {
                if (m.rttrInherited)
                    continue;
                const auto x = extrasFor(m.attrs, m.params);
                o << "            rg_class.method(" << nameOr(m.attrs, m.name) << ", " << m.pointerExpr << ")";
                if (!x.empty())
                    o << "(" << joined(x, ", ") << ")";
                o << ";\n";
            }
            o << "        }\n";
        }

        // The rpe calls of a type; nothing at all for one that needs none.
        std::vector<std::string> bridgeCalls(const Record& r, const std::string& T, bool bridged)
        {
            std::vector<std::string> calls;
            if (bridged)
                calls.push_back("::rpe::TypeBridge::registerType<" + T + ">();");
            std::set<std::string> optionals;
            for (const Field& f : r.fields)
                if (f.optionalInner)
                    optionals.insert(*f.optionalInner);
            for (const auto& inner : optionals)
                calls.push_back("::rpe::OptionalBridge::registerType<" + inner + ">();");
            return calls;
        }

        void emitBridge(std::ostringstream& o, const char* fn, const std::vector<std::string>& calls)
        {
            o << "        static void " << fn << "()\n        {\n#if REFLECT_WITH_RPE\n";
            for (const std::string& c : calls)
                o << "            " << c << "\n";
            o << "#endif\n        }\n";
        }

        void emitFlecsMember(std::ostringstream& o, const Record& r, const Field& f)
        {
            std::string more;
            const Opt *min = findOpt(f.attrs, "min"), *max = findOpt(f.attrs, "max"), *units = findOpt(f.attrs, "units");
            if (min && max)
                more = ", ::reflect::range(" + min->value + ", " + max->value + ")";
            if (units)
                more += (more.empty() ? ", {}, " : ", ")
                        + (units->value[0] == '"' ? units->value : "::reflect::text(" + units->value + ")");
            const std::string add = "::reflect::flecs_member(rg_component, " + cppString(f.name) + ", " + f.memberExpr + more + ");\n";
            if (!f.getterExpr.empty())
                o << "                // skipped " << f.name << ": an accessor, not a data member\n";
            else if (f.isConst)
                o << "                // skipped " << f.name << ": const, and flecs would write to it\n";
            else if (!f.flecsMeta)
                o << "                // skipped " << f.name << ": flecs has no description for '" << f.typeSpelling << "'\n";
            else if (f.stdUse == "shared")
                o << "                if (::reflect::flecs_use_std<" << f.stdType << ">(rg_world))\n"
                  << "                    " << add << "                else\n"
                  << "                    ::reflect::detail::missingStdType(" << cppString(f.stdType) << ", "
                  << cppString(r.scope.qualified + "::" + f.name) << ", " << cppString(f.usesQt ? "register_qt_types" : "register_std_types")
                  << ");\n";
            else if (f.stdUse == "owned")
                o << "                if (::reflect::flecs_ensure_vector<" << f.stdType << ">(rg_world))\n"
                  << "                    " << add;
            else
                o << "                " << add;
        }

        // Components, and value types described with `meta`.
        void emitFlecs(std::ostringstream& o, const Record& r, const std::string& T, bool bridged, const std::set<std::string>& deps)
        {
            o << "#if REFLECT_WITH_FLECS\n";
            o << "        static void reg_flecs(::flecs::world& rg_world)\n        {\n";
            const bool values = std::any_of(r.fields.begin(), r.fields.end(), [](const Field& f) {
                return hasOpt(f.attrs, "min") || hasOpt(f.attrs, "units");
            });
            if (hasOpt(r.attrs, "add") || (r.meta && values))
                emitUsing(o, r.scope, "            ");
            o << "            auto rg_component = ::reflect::flecs_register<" << T << ">(rg_world, " << r.flecsName << ", "
              << (bridged ? "true" : "false") << ");\n";
            for (const Opt& a : r.attrs) // add = flecs::Singleton, add = (flecs::OnInstantiate, flecs::Inherit)
                if (a.key == "add")
                {
                    const bool pair = a.value.size() > 2 && a.value.front() == '(' && a.value.back() == ')';
                    o << "            rg_component.add(" << (pair ? a.value.substr(1, a.value.size() - 2) : a.value) << ");\n";
                }
            if (r.meta)
            {
                o << "#ifdef FLECS_META\n            if (::reflect::flecs_needs_members(rg_component))\n            {\n";
                for (const Field& f : r.fields)
                    emitFlecsMember(o, r, f);
                o << "            }\n#endif\n";
            }
            o << "            (void)rg_component;\n        }\n";
            if (!deps.empty())
            {
                std::vector<std::string> checks;
                for (const auto& d : deps)
                    checks.push_back("::reflect::flecs_has_members<" + d + ">(rg_world)");
                o << "        static bool ready(::flecs::world& rg_world)\n        {\n            return "
                  << joined(checks, "\n                && ") << ";\n        }\n";
            }
            o << "#endif\n";
        }

        void emitRecord(std::ostringstream& o, const Record& r, const std::string& id, const Backends& be)
        {
            const std::string T = "::" + r.scope.qualified;
            const bool bridged = r.component && !r.isTag;
            const bool inEditor = bridged || r.editable;
            const auto bridge = be.rttr && be.rpe ? bridgeCalls(r, T, inEditor) : std::vector<std::string>();
            const bool unbridge = !bridge.empty() && inEditor;
            const bool inFlecs = be.flecs && (r.component || r.meta);
            std::set<std::string> deps;
            if (r.meta)
                for (const Field& f : r.fields)
                    if (!f.metaDep.empty() && f.metaDep != T)
                        deps.insert(f.metaDep);

            o << "// ── " << r.scope.qualified << "  (line " << r.loc.line << ")\n";
            o << "namespace reflect\n{\n    template <>\n    struct Access<" << T << ">\n    {\n";
            if (be.rttr)
            {
                o << "#if REFLECT_WITH_RTTR\n";
                emitRttr(o, r, T);
                if (!bridge.empty())
                    emitBridge(o, "reg_rpe", bridge);
                if (unbridge)
                    emitBridge(o, "unreg_rpe", { "::rpe::TypeBridge::unregisterType<" + T + ">();" });
                o << "#endif\n";
            }
            if (inFlecs)
                emitFlecs(o, r, T, bridged && be.rpe && be.rttr, deps);
            o << "    };\n} // namespace reflect\n\n";

            const std::string A = "&::reflect::Access<" + T + ">::";
            EntryFns fns;
            if (be.rttr)
            {
                fns.rttr = A + "reg_rttr";
                fns.type = "&::reflect::type_of<" + T + ">";
            }
            if (!bridge.empty())
                fns.bridge = A + "reg_rpe";
            if (unbridge)
                fns.unbridge = A + "unreg_rpe";
            if (inFlecs)
            {
                fns.flecs = A + "reg_flecs";
                fns.id = "&::reflect::flecs_find<" + T + ">";
                if (!deps.empty())
                    fns.ready = A + "ready";
            }
            emitEntry(o, id, r.scope.qualified, fns);
        }

        void emitEnum(std::ostringstream& o, const Enum& e, const std::string& id, const Backends& be)
        {
            const std::string T = "::" + e.scope.qualified;
            const bool inFlecs = be.flecs && e.component;
            o << "// ── enum " << e.scope.qualified << "  (line " << e.loc.line << ")\n";
            o << "namespace reflect\n{\n    template <>\n    struct Access<" << T << ">\n    {\n";
            if (be.rttr)
            {
                o << "#if REFLECT_WITH_RTTR\n        static void reg_rttr()\n        {\n";
                std::vector<std::string> x;
                for (const Enumerator& v : e.values)
                    x.push_back("::rttr::value(" + cppString(v.name) + ", " + T + "::" + v.name + ")");
                // RTTR has no metadata per enumerator: "<name>.DisplayName" on the enumeration
                bool labels = false;
                for (const Enumerator& v : e.values)
                    for (const Opt& a : v.attrs)
                        if (a.key == "label" || a.key == "tooltip")
                        {
                            x.push_back("::reflect::meta(" + cppString(v.name + (a.key == "label" ? ".DisplayName" : ".Tooltip"))
                                        + ", " + a.value + ")");
                            labels = true;
                        }
                addUserMeta(e.attrs, x);
                if (labels || x.size() > e.values.size())
                    emitUsing(o, e.scope, "            ");
                o << "            ::rttr::registration::enumeration<" << T << ">(" << e.rttrName << ")(\n                "
                  << joined(x, ",\n                ") << ");\n        }\n";
                if (be.rpe && e.flags)
                    emitBridge(o, "reg_rpe", { "::rpe::FlagsBridge::registerType<" + T + ">();" });
                o << "#endif\n";
            }
            if (inFlecs)
            {
                o << "#if REFLECT_WITH_FLECS\n        static void reg_flecs(::flecs::world& rg_world)\n        {\n";
                o << "            ::reflect::flecs_register<" << T << ">(rg_world, " << e.flecsName << ", false);\n        }\n#endif\n";
            }
            o << "    };\n} // namespace reflect\n\n";

            const std::string A = "&::reflect::Access<" + T + ">::";
            EntryFns fns;
            if (be.rttr)
            {
                fns.rttr = A + "reg_rttr";
                fns.type = "&::reflect::type_of<" + T + ">";
            }
            if (be.rttr && be.rpe && e.flags)
                fns.bridge = A + "reg_rpe";
            if (inFlecs)
            {
                fns.flecs = A + "reg_flecs";
                fns.id = "&::reflect::flecs_find<" + T + ">";
            }
            emitEntry(o, id, e.scope.qualified, fns);
        }

        // A free function: an RTTR global method.
        void emitFunction(std::ostringstream& o, const Method& f, const std::string& id)
        {
            o << "// ── function " << f.scope.qualified << "  (line " << f.loc.line << ")\n";
            o << "#if REFLECT_WITH_RTTR\nnamespace\n{\n    void s_function_" << id << "()\n    {\n";
            emitUsing(o, f.scope, "        ");
            o << "        ::rttr::registration::method(" << nameOr(f.attrs, f.scope.qualified) << ", " << f.pointerExpr << ")";
            const auto x = extrasFor(f.attrs, f.params);
            if (!x.empty())
                o << "(" << joined(x, ", ") << ")";
            o << ";\n    }\n}\n#endif\n";
            EntryFns fns;
            fns.rttr = "&s_function_" + id;
            emitEntry(o, id, f.scope.qualified, fns);
        }

        // 8 hex digits of FNV-1a over the header path: makes this file's symbols
        // distinct from every other generated file's.
        std::string fileTag(const std::string& path)
        {
            std::uint32_t h = 2166136261u;
            for (unsigned char c : path)
                h = (h ^ c) * 16777619u;
            char buf[9];
            std::snprintf(buf, sizeof buf, "%08x", h);
            return buf;
        }
    } // namespace

    bool parseBackends(const std::string& list, Backends& out, std::string& bad)
    {
        out = { false, false, false };
        size_t pos = 0;
        while (pos <= list.size())
        {
            const size_t end = std::min(list.find(',', pos), list.size());
            const std::string word = trim(std::string_view(list).substr(pos, end - pos));
            pos = end + 1;
            if (word == "rttr")
                out.rttr = true;
            else if (word == "flecs")
                out.flecs = true;
            else if (word == "rpe")
                out.rpe = true;
            else if (!word.empty())
            {
                bad = word;
                return false;
            }
        }
        return true;
    }

    std::string emitRegistration(const Module& m, const Backends& be)
    {
        std::ostringstream body;
        const std::string tag = fileTag(m.header);
        int idx = 0;
        bool qt = false;
        for (const Item& it : m.items)
        {
            const std::string id = tag + "_" + std::to_string(idx++);
            if (it.rec && it.rec->registered)
            {
                emitRecord(body, *it.rec, id, be);
                for (const Field& f : it.rec->fields)
                    qt |= f.usesQt || f.canonicalType.find("QVector<") != std::string::npos
                          || f.canonicalType.find("QList<") != std::string::npos;
            }
            else if (it.en && it.en->registered)
                emitEnum(body, *it.en, id, be);
            else if (it.fn && it.fn->registered && be.rttr)
                emitFunction(body, *it.fn, id);
        }

        std::ostringstream o;
        o << "// Generated by reflectgen from " << fs::path(m.header).filename().generic_string() << " - DO NOT EDIT.\n";
        if (body.str().empty())
        {
            o << "// (nothing to register in this header)\n";
            return o.str();
        }
        // The header first, as in any source: it must not depend on what we include.
        o << "#include " << m.include << "\n";
        o << "#include <reflect/Runtime.h>\n";
        if (qt)
            o << "#include <reflect/Qt.h>\n";
        o << "\n" << body.str();
        return o.str();
    }
} // namespace reflectgen
