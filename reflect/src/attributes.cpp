#include "attributes.h"

#include <algorithm>
#include <cctype>

namespace reflectgen
{
    Opts parseOpts(std::string_view s)
    {
        std::vector<std::string> parts;
        std::string cur;
        int depth = 0;
        char quote = 0;
        for (size_t i = 0; i < s.size(); ++i)
        {
            const char ch = s[i];
            if (quote)
            {
                cur += ch;
                if (ch == '\\' && i + 1 < s.size())
                    cur += s[++i];
                else if (ch == quote)
                    quote = 0;
                continue;
            }
            if (ch == '"' || ch == '\'')
                quote = ch;
            else if (ch == '(' || ch == '[' || ch == '{' || ch == '<')
                ++depth;
            else if ((ch == ')' || ch == ']' || ch == '}' || ch == '>') && depth > 0)
                --depth;
            else if (ch == ',' && depth == 0)
            {
                parts.push_back(cur);
                cur.clear();
                continue;
            }
            cur += ch;
        }
        parts.push_back(cur);

        std::vector<Opt> out;
        for (const std::string& p : parts)
        {
            const std::string t = trim(p);
            if (t.empty())
                continue;
            Opt o;
            const size_t eq = t.find('=');
            const bool isAssign = eq != std::string::npos && eq > 0 && (eq + 1 >= t.size() || t[eq + 1] != '=')
                                  && t.find('"') > eq; // '=' inside a string is not an assignment
            if (isAssign)
            {
                o.key = trim(std::string_view(t).substr(0, eq));
                o.value = trim(std::string_view(t).substr(eq + 1));
                o.hasValue = true;
            }
            else
            {
                o.key = t;
            }
            out.push_back(std::move(o));
        }
        return out;
    }

    // The text after `prefix` of the first [[clang::annotate]] on `c` carrying it.
    std::optional<std::string> annotation(CXCursor c, std::string_view prefix)
    {
        struct Ctx
        {
            std::string_view prefix;
            std::optional<std::string> found;
        } ctx{ prefix, std::nullopt };
        clang_visitChildren(
            c,
            [](CXCursor ch, CXCursor, CXClientData d) {
                auto* x = static_cast<Ctx*>(d);
                if (clang_getCursorKind(ch) == CXCursor_AnnotateAttr)
                {
                    const std::string s = take(clang_getCursorSpelling(ch));
                    if (s.rfind(x->prefix, 0) == 0)
                    {
                        x->found = s.substr(x->prefix.size());
                        return CXChildVisit_Break;
                    }
                }
                return CXChildVisit_Continue;
            },
            &ctx);
        return ctx.found;
    }

    const Opt* findOpt(const Opts& opts, std::string_view key)
    {
        for (const Opt& o : opts)
            if (o.key == key)
                return &o;
        return nullptr;
    }

    bool hasOpt(const Opts& opts, std::string_view key)
    {
        return findOpt(opts, key) != nullptr;
    }

    // ── known keys ───────────────────────────────────────────────────────────────

    namespace
    {
        struct Place
        {
            On on;
            const char* word;  // in a template's header and --allow-key
            const char* macro; // in messages
            std::set<std::string> keys;
            std::set<std::string> others = {}; // of the project's templates
        };

        std::vector<Place>& places()
        {
            static std::vector<Place> p = {
                { On::Type, "type", "REFLECT",
                  { "all", "explicit", "fields", "component", "meta", "nometa", "readonly", "name", "rttr_name", "create",
                    "noregister", "add", "element_label", "element_value", "editable" } },
                { On::Enum, "enum", "REFLECT", { "flags", "component", "name", "rttr_name", "noregister" } },
                { On::Field, "field", "PROP",
                  { "min", "max", "step", "decimals", "label", "tooltip", "readonly", "editor", "slider", "color",
                    "file", "savefile", "dir", "text", "flags", "name", "setter", "units", "category" } },
                { On::Method, "method", "METHOD", { "name", "label", "tooltip" } },
                { On::Constructor, "constructor", "CTOR", { "policy", "label", "tooltip" } },
                { On::Function, "function", "REFLECT", { "name", "label", "tooltip", "noregister" } },
                { On::Enumerator, "value", "PROP", { "label", "tooltip" } },
            };
            return p;
        }

        size_t distance(const std::string& a, const std::string& b)
        {
            std::vector<size_t> row(b.size() + 1);
            for (size_t j = 0; j <= b.size(); ++j)
                row[j] = j;
            for (size_t i = 1; i <= a.size(); ++i)
            {
                size_t diag = row[0];
                row[0] = i;
                for (size_t j = 1; j <= b.size(); ++j)
                {
                    const size_t up = row[j];
                    row[j] = std::min({ row[j] + 1, row[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0 : 1) });
                    diag = up;
                }
            }
            return row[b.size()];
        }
    } // namespace

    bool allowKey(std::string_view where, const std::string& key)
    {
        for (Place& p : places())
            if (where == p.word)
            {
                p.others.insert(key);
                return true;
            }
        return false;
    }

    void checkKeys(On on, const Opts& opts, const Loc& loc, const std::string& what)
    {
        for (const Place& p : places())
        {
            if (p.on != on)
                continue;
            std::set<std::string> seen;
            for (const Opt& o : opts)
            {
                if (p.keys.count(o.key))
                {
                    if (!seen.insert(o.key).second && o.key != "add") // several flecs traits are fine
                        error(loc, std::string(p.macro) + " key '" + o.key + "' is given twice " + what);
                    continue;
                }
                // meta.<name> = value: RTTR metadata of the user's own
                if (p.others.count(o.key) || p.others.count("*")
                    || (o.key.rfind("meta.", 0) == 0 && o.key.size() > 5 && on != On::Enumerator))
                    continue;
                std::set<std::string> known = p.keys;
                known.insert(p.others.begin(), p.others.end());
                std::string best, all;
                size_t bestD = 3;
                for (const std::string& k : known)
                {
                    all += (all.empty() ? "" : ", ") + k;
                    const size_t d = distance(o.key, k);
                    if (d < bestD && d < k.size())
                    {
                        bestD = d;
                        best = k;
                    }
                }
                error(loc, std::string("unknown ") + p.macro + " key '" + o.key + "' " + what
                               + (best.empty() ? "" : "; did you mean '" + best + "'?")
                               + (all.empty() ? " (none is known here)" : " (known: " + all + ")")
                               + ". A template lists the keys it reads in its {# reflect #} comment");
            }
        }
    }
} // namespace reflectgen
