#include "templates.h"
#include "attributes.h"

#include <inja/inja.hpp>

#include <cctype>
#include <regex>
#include <set>

namespace reflectgen
{
    namespace
    {
        struct TemplateFailure
        {
            std::string message;
        };

        [[noreturn]] void fail(const std::string& message)
        {
            throw TemplateFailure{ message };
        }

        std::string text(const inja::Arguments& a, size_t i, const char* fn)
        {
            if (i >= a.size() || !a[i]->is_string())
                fail(std::string(fn) + "(): argument " + std::to_string(i + 1) + " must be text");
            return a[i]->get<std::string>();
        }

        // `x` is an item of the model, or an attrs object itself.
        const Json* findAttr(const Json& x, const std::string& key)
        {
            const Json* attrs = &x;
            if (x.is_object())
                if (const auto it = x.find("attrs"); it != x.end())
                    attrs = &*it;
            if (!attrs->is_object())
                return nullptr;
            const auto it = attrs->find(key);
            return it == attrs->end() ? nullptr : &*it;
        }

        // "'speed' (Motor.h:12)", for messages about an item of the model
        std::string describe(const Json& item)
        {
            if (!item.is_object() || !item.contains("name"))
                return "this value";
            std::string s = "'" + item.value("name", "") + "'";
            if (item.contains("file"))
                s += " (" + fs::path(item.value("file", "")).filename().string() + ":" + std::to_string(item.value("line", 0u)) + ")";
            return s;
        }

        Loc locOfItem(const Json& item)
        {
            Loc l{ "<template>", 0, 0 };
            if (item.is_object())
            {
                l.file = item.value("file", l.file);
                l.line = item.value("line", 0u);
                l.col = item.value("column", 0u);
            }
            return l;
        }

        // "maxHTTPSpeed", "max_http_speed" → max, http, speed
        std::vector<std::string> words(const std::string& s)
        {
            const auto up = [](char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; };
            const auto alnum = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; };
            std::vector<std::string> out;
            std::string cur;
            for (size_t i = 0; i < s.size(); ++i)
            {
                const char c = s[i];
                const bool starts = up(c) && i > 0
                                    && (!up(s[i - 1]) || (i + 1 < s.size() && alnum(s[i + 1]) && !up(s[i + 1])));
                if ((!alnum(c) || starts) && !cur.empty())
                {
                    out.push_back(cur);
                    cur.clear();
                }
                if (alnum(c))
                    cur += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (!cur.empty())
                out.push_back(cur);
            return out;
        }

        std::string capitalized(std::string w)
        {
            if (!w.empty())
                w[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
            return w;
        }

        void addFunctions(inja::Environment& env)
        {
            using inja::Arguments;

            // ── attributes ──
            env.add_callback("has", 2, [](Arguments& a) { return Json(findAttr(*a[0], text(a, 1, "has")) != nullptr); });
            const auto attr = [](Arguments& a, bool asText) -> Json {
                const std::string key = text(a, 1, "attr");
                if (const Json* v = findAttr(*a[0], key))
                    return asText && v->is_string() ? Json(unquote(v->get<std::string>())) : *v;
                if (a.size() < 3)
                    fail("attr(): " + describe(*a[0]) + " has no '" + key
                         + "'; test it with has(), or give a default as the last argument");
                return *a[2];
            };
            for (int n : { 2, 3 })
            {
                env.add_callback("attr", n, [attr](Arguments& a) { return attr(a, false); });
                env.add_callback("attr_text", n, [attr](Arguments& a) { return attr(a, true); });
            }
            env.add_callback("having", 2, [](Arguments& a) {
                Json out = Json::array();
                const std::string key = text(a, 1, "having");
                for (const Json& e : *a[0])
                    if (findAttr(e, key))
                        out.push_back(e);
                return out;
            });

            // ── C++ ──
            // A data member or an accessor alike: read(f, "o") → o.x / o.getX()
            env.add_callback("read", 2, [](Arguments& a) {
                const Json& f = *a[0];
                const std::string getter = f.value("getter", "");
                return Json(text(a, 1, "read") + "." + (getter.empty() ? f.value("name", "") : getter + "()"));
            });
            // assign(f, "o", "v") → o.x = v / o.setX(v)
            env.add_callback("assign", 3, [](Arguments& a) {
                const Json& f = *a[0];
                const std::string obj = text(a, 1, "assign"), value = text(a, 2, "assign");
                if (!f.value("writable", false))
                    fail("assign(): " + describe(f) + " has a getter only; test f.writable");
                const std::string setter = f.value("setter", "");
                return Json(obj + "." + (setter.empty() ? f.value("name", "") + " = " + value : setter + "(" + value + ")"));
            });
            env.add_callback("quote", 1, [](Arguments& a) { return Json(cppString(text(a, 0, "quote"))); });
            env.add_callback("unquote", 1, [](Arguments& a) { return Json(unquote(text(a, 0, "unquote"))); });
            env.add_callback("ident", 1, [](Arguments& a) { // game::Light → game_Light
                std::string out;
                for (char c : text(a, 0, "ident"))
                    if (std::isalnum(static_cast<unsigned char>(c)))
                        out += c;
                    else if (!out.empty() && out.back() != '_')
                        out += '_';
                return Json(out);
            });

            // ── names ──
            env.add_callback("snake", 1, [](Arguments& a) {
                std::string out;
                for (const std::string& w : words(text(a, 0, "snake")))
                    out += (out.empty() ? "" : "_") + w;
                return Json(out);
            });
            env.add_callback("pascal", 1, [](Arguments& a) {
                std::string out;
                for (const std::string& w : words(text(a, 0, "pascal")))
                    out += capitalized(w);
                return Json(out);
            });
            env.add_callback("camel", 1, [](Arguments& a) {
                std::string out;
                for (const std::string& w : words(text(a, 0, "camel")))
                    out += out.empty() ? w : capitalized(w);
                return Json(out);
            });
            env.add_callback("matches", 2, [](Arguments& a) {
                return Json(std::regex_search(text(a, 0, "matches"), std::regex(text(a, 1, "matches"))));
            });

            // ── rules ── reported at the item's own source line
            env.add_void_callback("error", 2, [](Arguments& a) { error(locOfItem(*a[0]), text(a, 1, "error")); });
            env.add_void_callback("warning", 2, [](Arguments& a) { warning(locOfItem(*a[0]), text(a, 1, "warning")); });
        }

        // ── reading a template ───────────────────────────────────────────────────────

        // Past the end of the tag that starts at `open` ("{%", "{#" or "{{"); npos if it has none.
        size_t tagEnd(const std::string& s, size_t open)
        {
            const char kind = s[open + 1];
            const char* const close = kind == '%' ? "%}" : kind == '#' ? "#}" : "}}";
            bool quoted = false;
            for (size_t p = open + 2; p + 1 < s.size(); ++p)
            {
                if (kind != '#')
                {
                    if (quoted && s[p] == '\\')
                    {
                        ++p;
                        continue;
                    }
                    if (s[p] == '"')
                        quoted = !quoted;
                    if (quoted)
                        continue;
                }
                if (s.compare(p, 2, close) == 0)
                    return p + 2;
            }
            return std::string::npos;
        }

        // A line of nothing but {% ... %} and {# ... #} leaves no trace; every other
        // character comes out as written. (inja's own trim options also eat blanks next
        // to a tag in the middle of a line: "{% if c %}const{% endif %} int" → "constint".)
        // The blanks and the line break of such a line move into its tags, where they
        // mean nothing, so positions in messages stay right.
        std::string dropTagLines(const std::string& src)
        {
            std::string out;
            size_t i = 0;
            while (i < src.size())
            {
                bool onlyTags = true;
                std::vector<std::pair<size_t, size_t>> tags;
                size_t p = i;
                while (p < src.size() && src[p] != '\n')
                {
                    const bool tag = src[p] == '{' && p + 1 < src.size() && (src[p + 1] == '%' || src[p + 1] == '#');
                    const bool expression = src.compare(p, 2, "{{") == 0;
                    if (!tag && !expression)
                    {
                        onlyTags &= src[p] == ' ' || src[p] == '\t' || src[p] == '\r';
                        ++p;
                        continue;
                    }
                    const size_t end = tagEnd(src, p);
                    if (end == std::string::npos)
                        return out + src.substr(i); // inja reports it
                    if (tag)
                        tags.emplace_back(p, end);
                    else
                        onlyTags = false;
                    p = end;
                }
                const size_t next = p < src.size() ? p + 1 : p;
                if (!onlyTags || tags.empty())
                {
                    out += src.substr(i, next - i);
                    i = next;
                    continue;
                }
                size_t from = i;
                for (size_t k = 0; k < tags.size(); ++k)
                {
                    const auto [open, end] = tags[k];
                    size_t head = open + 2, tail = end - 2;
                    if (head < tail && (src[head] == '-' || src[head] == '+'))
                        ++head;
                    if (tail > head && src[tail - 1] == '-')
                        --tail;
                    out += src.substr(open, head - open) + src.substr(from, open - from) + src.substr(head, tail - head);
                    if (k + 1 == tags.size())
                        out += src.substr(end, next - end);
                    out += src.substr(tail, end - tail);
                    from = end;
                }
                i = next;
            }
            return out;
        }

        struct Engine
        {
            inja::Environment env;
            std::vector<std::string> files;   // read so far
            std::vector<std::string> reading; // being parsed: the one a syntax error is in is last

            Engine()
            {
                addFunctions(env);
                // "##" would start a statement, and every heading of a Markdown template.
                env.set_line_statement("\x01");
                env.set_search_included_templates_in_files(false); // but as below:
                env.set_include_callback([this](const std::filesystem::path&, const std::string& name) {
                    return load(fs::path(reading.back()).parent_path() / name);
                });
            }
            Engine(const Engine&) = delete;
            Engine& operator=(const Engine&) = delete;

            inja::Template load(const fs::path& file)
            {
                std::string src;
                if (!readFile(file, src))
                    fail("cannot read " + file.generic_string());
                const std::string name = fs::absolute(file).lexically_normal().generic_string();
                if (std::find(reading.begin(), reading.end(), name) != reading.end())
                    fail(name + " includes itself");
                files.push_back(name);
                reading.push_back(name);
                inja::Template t = env.parse(dropTagLines(src));
                reading.pop_back();
                return t;
            }
        };

        // The {# reflect ... #} comment at the start, without its delimiters.
        bool headerComment(const std::string& src, std::string& body, unsigned& firstLine)
        {
            size_t at = 0;
            while (at < src.size() && (std::isspace(static_cast<unsigned char>(src[at])) || src.compare(at, 3, "\xEF\xBB\xBF") == 0))
                at += src[at] == '\xEF' ? 3 : 1;
            if (src.compare(at, 2, "{#") != 0)
                return false;
            const size_t end = src.find("#}", at);
            if (end == std::string::npos)
                return false;
            body = src.substr(at + 2, end - at - 2);
            const size_t word = body.find_first_not_of("- \t\r\n");
            if (word == std::string::npos || body.compare(word, 7, "reflect") != 0)
                return false;
            firstLine = 1 + static_cast<unsigned>(std::count(src.begin(), src.begin() + static_cast<long>(at), '\n'));
            return true;
        }
    } // namespace

    bool loadTemplateHeader(const std::string& file)
    {
        std::string src, body;
        unsigned line = 0;
        if (!readFile(file, src))
        {
            error({ file, 0, 0 }, "cannot read the template");
            return false;
        }
        if (!headerComment(src, body, line))
            return true; // it uses no keys of its own
        const int before = g_errors;
        size_t pos = 0;
        for (bool first = true; pos <= body.size(); first = false, ++line)
        {
            const size_t end = std::min(body.find('\n', pos), body.size());
            std::string l = trim(std::string_view(body).substr(pos, end - pos));
            pos = end + 1;
            if (first) // "reflect", and perhaps a first entry
                l = trim(std::string_view(l).substr(l.find("reflect") + 7));
            if (l.size() >= 1 && l.back() == '-')
                l = trim(std::string_view(l).substr(0, l.size() - 1)); // "-#}"
            const size_t colon = l.find(':');
            if (l.empty() || l[0] == '/')
                continue;
            const std::string word = trim(std::string_view(l).substr(0, std::min(colon, l.size())));
            const size_t suffix = word.rfind("-keys");
            if (colon == std::string::npos || suffix == std::string::npos || suffix + 5 != word.size())
            {
                error({ file, line, 1 }, "in the {# reflect #} comment: expected \"field-keys: a, b\" (also type-, enum-, "
                                         "method-, constructor-, function-, value-keys), or a // comment; got '" + l + "'");
                continue;
            }
            for (const Opt& key : parseOpts(std::string_view(l).substr(colon + 1)))
                if (!allowKey(word.substr(0, suffix), key.key))
                {
                    error({ file, line, 1 }, "'" + word + "' is not one of type-, enum-, field-, method-, constructor-, "
                                             "function-, value-keys");
                    break;
                }
        }
        return g_errors == before;
    }

    bool renderTemplate(const std::string& file, const Json& model, std::string& out, std::vector<std::string>& deps)
    {
        const int before = g_errors;
        Engine engine;
        const auto report = [&](const std::string& message, inja::SourceLocation at = { 0, 0 }) {
            error({ engine.reading.empty() ? file : engine.reading.back(), static_cast<unsigned>(at.line),
                    static_cast<unsigned>(at.column) },
                  "template: " + message);
        };
        try
        {
            const inja::Template t = engine.load(file);
            out = engine.env.render(t, model);
        }
        catch (const inja::InjaError& e)
        {
            // While rendering, only the position is known, not in which file.
            const bool unsure = engine.reading.empty() && engine.files.size() > 1;
            report(e.message + (unsure ? " (here or at that line of an included template)" : ""), e.location);
        }
        catch (const TemplateFailure& e)
        {
            report(e.message);
        }
        catch (const std::exception& e) // nlohmann, std::regex
        {
            report(e.what());
        }
        deps.insert(deps.end(), engine.files.begin(), engine.files.end());
        return g_errors == before;
    }
} // namespace reflectgen
