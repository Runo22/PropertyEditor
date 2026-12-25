#include "model_json.h"

#include <algorithm>

namespace reflectgen
{
    namespace
    {
        // {"min": "0", "slider": true}: C++ source text, true for a bare key, a list
        // for a key given more than once.
        Json attrsJson(const Opts& attrs)
        {
            Json j = Json::object();
            for (const Opt& o : attrs)
            {
                const Json v = o.hasValue ? Json(o.value) : Json(true);
                const auto it = j.find(o.key);
                if (it == j.end())
                    j[o.key] = v;
                else if (it->is_array())
                    it->push_back(v);
                else
                    *it = Json::array({ *it, v });
            }
            return j;
        }

        void putLoc(Json& j, const Loc& l)
        {
            j["file"] = fs::path(l.file).generic_string();
            j["line"] = l.line;
            j["column"] = l.col;
        }

        void putNames(Json& j, const Scope& s)
        {
            const size_t at = s.qualified.rfind("::");
            j["qualified"] = s.qualified;
            j["name"] = at == std::string::npos ? s.qualified : s.qualified.substr(at + 2);
            std::string ns;
            for (const std::string& p : s.nsParts)
                ns += (ns.empty() ? "" : "::") + p;
            j["namespace"] = ns;
        }

        Json paramsJson(const std::vector<Param>& params)
        {
            Json j = Json::array();
            for (const Param& p : params)
                j.push_back({ { "name", p.name }, { "type", p.type }, { "canonical", p.canonicalType } });
            return j;
        }

        Json fieldJson(const Field& f)
        {
            const bool accessor = !f.getter.empty();
            Json j{ { "name", f.name },
                    { "type", f.typeSpelling },
                    { "canonical", f.canonicalType },
                    { "kind", f.kind },
                    { "element", f.element },
                    { "access", f.access },
                    { "from", f.from },
                    { "doc", f.doc },
                    { "attrs", attrsJson(f.attrs) },
                    { "accessor", accessor },
                    { "writable", accessor ? !f.setter.empty() : !f.isConst } };
            if (accessor)
            {
                j["getter"] = f.getter;
                j["setter"] = f.setter;
            }
            putLoc(j, f.loc);
            return j;
        }

        Json methodJson(const Method& m)
        {
            Json j{ { "name", m.name },     { "returns", m.returnType },
                    { "const", m.isConst }, { "static", m.isStatic },
                    { "from", m.from },     { "doc", m.doc },
                    { "attrs", attrsJson(m.attrs) }, { "params", paramsJson(m.params) } };
            putLoc(j, m.loc);
            return j;
        }

        Json recordJson(const Record& r)
        {
            Json j{ { "kind", r.kind },
                    { "doc", r.doc },
                    { "attrs", attrsJson(r.attrs) },
                    { "component", r.component },
                    { "tag", r.isTag },
                    { "bases", Json::array() },
                    { "fields", Json::array() },
                    { "methods", Json::array() },
                    { "constructors", Json::array() } };
            putNames(j, r.scope);
            putLoc(j, r.loc);
            for (const Base& b : r.bases)
                j["bases"].push_back({ { "name", b.name }, { "access", b.access }, { "reflected", b.reflected } });
            for (const Field& f : r.fields)
                j["fields"].push_back(fieldJson(f));
            for (const Method& m : r.methods)
                j["methods"].push_back(methodJson(m));
            for (const Constructor& c : r.constructors)
            {
                Json k{ { "attrs", attrsJson(c.attrs) }, { "params", paramsJson(c.params) } };
                putLoc(k, c.loc);
                j["constructors"].push_back(std::move(k));
            }
            return j;
        }

        Json enumJson(const Enum& e)
        {
            Json j{ { "doc", e.doc },     { "attrs", attrsJson(e.attrs) }, { "underlying", e.underlying },
                    { "flags", e.flags }, { "component", e.component },    { "values", Json::array() } };
            putNames(j, e.scope);
            putLoc(j, e.loc);
            for (const Enumerator& v : e.values)
                j["values"].push_back({ { "name", v.name },
                                        { "value", e.isUnsigned ? Json(static_cast<unsigned long long>(v.value)) : Json(v.value) },
                                        { "doc", v.doc },
                                        { "attrs", attrsJson(v.attrs) } });
            return j;
        }

        Json emptyModel(const std::string& name, const std::string& target)
        {
            return { { "schema", kModelSchema },      { "name", name },    { "filename", "" },
                     { "target", target },            { "headers", Json::array() },
                     { "includes", Json::array() },   { "records", Json::array() },
                     { "enums", Json::array() },      { "functions", Json::array() } };
        }
    } // namespace

    Json modelJson(const Module& m, const std::string& target)
    {
        const fs::path header(m.header);
        Json j = emptyModel(header.stem().generic_string(), target);
        j["filename"] = header.filename().generic_string();
        j["headers"].push_back(header.generic_string());
        j["includes"].push_back(m.include);
        for (const Item& it : m.items)
        {
            if (it.rec)
                j["records"].push_back(recordJson(*it.rec));
            else if (it.en)
                j["enums"].push_back(enumJson(*it.en));
            else if (it.fn)
            {
                Json f = methodJson(*it.fn);
                putNames(f, it.fn->scope);
                j["functions"].push_back(std::move(f));
            }
        }
        return j;
    }

    bool mergeModels(const std::vector<Json>& models, const std::string& target, Json& out)
    {
        out = emptyModel(target, target);
        for (const Json& m : models)
        {
            if (!m.is_object() || m.value("schema", 0) != kModelSchema)
                return false;
            if (m["records"].empty() && m["enums"].empty() && m["functions"].empty())
                continue;
            for (const char* list : { "headers", "includes", "records", "enums", "functions" })
                for (const Json& e : m[list])
                    out[list].push_back(e);
        }
        return true;
    }

    std::string dumpModel(const Json& j)
    {
        // A comment in some other encoding must not stop the run.
        return j.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
    }
} // namespace reflectgen
