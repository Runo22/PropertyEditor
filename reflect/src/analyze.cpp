#include "analyze.h"
#include "attributes.h"
#include "common.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace reflectgen
{
    Scope scopeOf(CXCursor c)
    {
        Scope s;
        std::vector<std::string> path; // outermost first
        for (CXCursor p = c; !clang_Cursor_isNull(p) && clang_getCursorKind(p) != CXCursor_TranslationUnit;
             p = clang_getCursorSemanticParent(p))
        {
            const CXCursorKind k = clang_getCursorKind(p);
            const std::string name = take(clang_getCursorSpelling(p));
            if (k == CXCursor_LinkageSpec)
                continue;
            if (k == CXCursor_Namespace)
            {
                if (clang_Cursor_isAnonymous(p))
                    s.ok = false; // only visible inside the header's own TU
                else if (!clang_Cursor_isInlineNamespace(p))
                {
                    path.insert(path.begin(), name);
                    s.nsParts.insert(s.nsParts.begin(), name);
                }
                continue;
            }
            const bool named = k == CXCursor_StructDecl || k == CXCursor_ClassDecl || k == CXCursor_EnumDecl
                               || k == CXCursor_UnionDecl
                               || ((k == CXCursor_TypeAliasDecl || k == CXCursor_TypedefDecl
                                    || k == CXCursor_FunctionDecl)
                                   && path.empty());
            if (!named || name.empty() || clang_Cursor_isAnonymous(p))
            {
                s.ok = false; // local / unnamed type
                continue;
            }
            path.insert(path.begin(), name);
        }
        for (size_t i = 0; i < path.size(); ++i)
            s.qualified += (i ? "::" : "") + path[i];
        return s;
    }

    namespace
    {
        struct State
        {
            AnalyzeOptions options;
            std::set<std::string> seen; // canonical types / functions already reflected here
            std::vector<Item> items;
        };

        std::string docOf(CXCursor c)
        {
            return take(clang_Cursor_getBriefCommentText(c));
        }

        std::string accessName(CX_CXXAccessSpecifier a)
        {
            return a == CX_CXXPrivate ? "private" : a == CX_CXXProtected ? "protected" : "public";
        }

        // ── types ────────────────────────────────────────────────────────────────────

        std::string canonicalSpelling(CXType t)
        {
            return take(clang_getTypeSpelling(clang_getCanonicalType(t)));
        }

        // `T` inside a class template: libclang spells the resolved type "type-parameter-0-0".
        bool isDependent(CXType t)
        {
            return canonicalSpelling(t).find("type-parameter-") != std::string::npos;
        }

        // Is `d` a member of a class template's instantiation? Its scope is not a name then
        // ("std::vector::iterator" lacks the <int>).
        bool isInInstantiation(CXCursor d)
        {
            for (CXCursor p = clang_getCursorSemanticParent(d);
                 !clang_Cursor_isNull(p) && clang_getCursorKind(p) != CXCursor_TranslationUnit;
                 p = clang_getCursorSemanticParent(p))
                if (!clang_Cursor_isNull(clang_getSpecializedCursorTemplate(p)))
                    return true;
            return false;
        }

        // How many arguments the outermost "<...>" of a spelled type has.
        int spelledArguments(const std::string& s)
        {
            const size_t open = s.find('<');
            if (open == std::string::npos)
                return 0;
            int depth = 0, count = 1;
            for (size_t i = open; i < s.size(); ++i)
            {
                if (s[i] == '<' || s[i] == '(' || s[i] == '[')
                    ++depth;
                else if ((s[i] == '>' || s[i] == ')' || s[i] == ']') && --depth == 0)
                    break;
                else if (s[i] == ',' && depth == 1)
                    ++count;
            }
            return count;
        }

        // The type as written, with every name fully qualified, so it means the same
        // in any other file: "Vec3" inside namespace game → "game::Vec3", while
        // "std::string" stays "std::string" (the canonical spelling would be
        // "std::basic_string<char>"). Falls back to the canonical spelling for
        // anything this cannot rebuild exactly.
        std::string qualifiedSpelling(CXType t, int depth = 0)
        {
            if (depth > 16)
                return canonicalSpelling(t);
            if (depth == 0 && isDependent(t))
                return take(clang_getTypeSpelling(t));
            std::string cv;
            if (clang_isConstQualifiedType(t))
                cv += "const ";
            if (clang_isVolatileQualifiedType(t))
                cv += "volatile ";

            switch (t.kind)
            {
            case CXType_LValueReference:
                return qualifiedSpelling(clang_getPointeeType(t), depth + 1) + "&";
            case CXType_RValueReference:
                return qualifiedSpelling(clang_getPointeeType(t), depth + 1) + "&&";
            case CXType_Pointer:
            {
                const CXType to = clang_getPointeeType(t);
                const CXTypeKind k = clang_getCanonicalType(to).kind;
                if (k == CXType_FunctionProto || k == CXType_FunctionNoProto || k == CXType_ConstantArray)
                    return canonicalSpelling(t);
                std::string s = qualifiedSpelling(to, depth + 1) + "*";
                if (!cv.empty())
                    s += " " + cv.substr(0, cv.size() - 1);
                return s;
            }
            case CXType_ConstantArray:
            {
                // int[2][3]: the element's own extents come after this one's
                const std::string el = qualifiedSpelling(clang_getArrayElementType(t), depth + 1);
                const std::string ext = "[" + std::to_string(clang_getArraySize(t)) + "]";
                const size_t at = el.find('[');
                return at == std::string::npos ? el + ext : el.substr(0, at) + ext + el.substr(at);
            }
            case CXType_Elaborated:
                return cv + qualifiedSpelling(clang_Type_getNamedType(t), depth + 1);
            default:
                break;
            }

            const CXCursor d = clang_getTypeDeclaration(t);
            if (clang_Cursor_isNull(d) || clang_getCursorKind(d) == CXCursor_NoDeclFound)
                return canonicalSpelling(t); // built-in types
            const Scope sc = scopeOf(d);
            if (!sc.ok || sc.qualified.empty() || isInInstantiation(d))
                return canonicalSpelling(t);
            if (t.kind == CXType_Typedef)
                return cv + sc.qualified;
            const int n = clang_Type_getNumTemplateArguments(t);
            if (n <= 0)
                return cv + sc.qualified;
            // The arguments as written, if they are the class template's own. Those of an
            // alias template are not: with `template <class T> using Map =
            // std::map<std::string, T>;` Map<int> is no std::map<int>.
            const std::string resolved = canonicalSpelling(t);
            if (n != spelledArguments(resolved))
                return resolved;
            const CXType canon = clang_getCanonicalType(t);
            std::string args;
            for (int i = 0; i < n; ++i)
            {
                const CXType a = clang_Type_getTemplateArgumentAsType(t, static_cast<unsigned>(i));
                const CXType own = clang_Type_getTemplateArgumentAsType(canon, static_cast<unsigned>(i));
                if (a.kind == CXType_Invalid || !clang_equalTypes(clang_getCanonicalType(a), clang_getCanonicalType(own)))
                    return resolved; // or a value: std::array<float, 3>
                args += (i ? ", " : "") + qualifiedSpelling(a, depth + 1);
            }
            return cv + sc.qualified + "<" + args + ">";
        }

        // Template argument `i` as written ("Vec2" of std::vector<Vec2>), through
        // typedefs of the whole type; the resolved one if it cannot be had.
        CXType templateArgument(CXType t, unsigned i)
        {
            for (int guard = 0; guard < 16; ++guard)
            {
                if (t.kind == CXType_Elaborated)
                    t = clang_Type_getNamedType(t);
                else if (t.kind == CXType_Typedef)
                    t = clang_getTypedefDeclUnderlyingType(clang_getTypeDeclaration(t));
                else
                    break;
            }
            const CXType a = clang_Type_getTemplateArgumentAsType(t, i);
            const CXType own = clang_Type_getTemplateArgumentAsType(clang_getCanonicalType(t), i);
            // (An alias template's arguments are not its target's.)
            return a.kind != CXType_Invalid && clang_equalTypes(clang_getCanonicalType(a), clang_getCanonicalType(own)) ? a : own;
        }

        // "name" of a class directly in namespace std (inline namespaces ignored), else "".
        std::string stdName(CXType canon)
        {
            if (canon.kind != CXType_Record)
                return {};
            const Scope sc = scopeOf(clang_getTypeDeclaration(canon));
            return sc.ok && sc.nsParts.size() == 1 && sc.nsParts[0] == "std" ? sc.qualified.substr(5) : std::string();
        }

        // Name of a class in the global namespace (Qt's own live there), else "".
        std::string globalName(CXType canon)
        {
            if (canon.kind != CXType_Record)
                return {};
            const Scope sc = scopeOf(clang_getTypeDeclaration(canon));
            return sc.ok && sc.nsParts.empty() ? sc.qualified : std::string();
        }

        bool isInteger(CXTypeKind k)
        {
            switch (k)
            {
            case CXType_Char_S:
            case CXType_Char_U:
            case CXType_SChar:
            case CXType_UChar:
            case CXType_WChar:
            case CXType_Char16:
            case CXType_Char32:
            case CXType_Short:
            case CXType_UShort:
            case CXType_Int:
            case CXType_UInt:
            case CXType_Long:
            case CXType_ULong:
            case CXType_LongLong:
            case CXType_ULongLong:
                return true;
            default:
                return false;
            }
        }

        // Can the type not be copied, as far as the standard library's types tell?
        bool isMoveOnly(CXType t)
        {
            static const std::set<std::string_view> moveOnly = {
                "unique_ptr", "mutex", "recursive_mutex", "shared_mutex", "timed_mutex", "recursive_timed_mutex",
                "shared_timed_mutex", "atomic", "atomic_flag", "thread", "jthread", "condition_variable",
                "condition_variable_any", "future", "promise", "packaged_task", "unique_lock", "lock_guard",
                "basic_fstream", "basic_ifstream", "basic_ofstream",
            };
            static const std::set<std::string_view> wrappers = {
                "vector", "list", "deque", "array", "optional", "pair", "tuple", "variant", "map", "unordered_map", "set",
                "unordered_set",
            };
            const CXType c = clang_getCanonicalType(t);
            if (c.kind == CXType_ConstantArray)
                return isMoveOnly(clang_getArrayElementType(c));
            std::string s = stdName(c);
            s = s.substr(0, s.find('<'));
            if (moveOnly.count(s))
                return true;
            if (!wrappers.count(s))
                return false;
            for (int i = 0, n = clang_Type_getNumTemplateArguments(c); i < n; ++i)
            {
                const CXType a = clang_Type_getTemplateArgumentAsType(c, static_cast<unsigned>(i));
                if (a.kind != CXType_Invalid && isMoveOnly(a))
                    return true;
            }
            return false;
        }

        // RTTR takes every one-dimensional array with `char` at the bottom of it for a text,
        // and then does not compile for const char*[4].
        bool isArrayOfCStrings(CXType t)
        {
            const CXType c = clang_getCanonicalType(t);
            if (c.kind != CXType_ConstantArray)
                return false;
            CXType e = clang_getCanonicalType(clang_getArrayElementType(c));
            if (e.kind != CXType_Pointer)
                return false;
            while (e.kind == CXType_Pointer)
                e = clang_getCanonicalType(clang_getPointeeType(e));
            return e.kind == CXType_Char_S || e.kind == CXType_Char_U;
        }

        // The coarse kind a template branches on (Field::kind), and the element type
        // of a container.
        std::string kindOf(CXType t, std::string* element)
        {
            const CXType c = clang_getCanonicalType(t);
            if (isInteger(c.kind))
                return "int";
            switch (c.kind)
            {
            case CXType_Bool:
                return "bool";
            case CXType_Float:
            case CXType_Double:
            case CXType_LongDouble:
                return "float";
            case CXType_Enum:
                return "enum";
            case CXType_Pointer:
                return "pointer";
            case CXType_ConstantArray:
                if (element)
                    *element = qualifiedSpelling(clang_getArrayElementType(t.kind == CXType_ConstantArray ? t : c));
                return "array";
            case CXType_Record:
                break;
            default:
                return "other";
            }

            const std::string s = stdName(c), g = globalName(c);
            const auto first = [&] {
                if (element && clang_Type_getNumTemplateArguments(c) > 0)
                    *element = qualifiedSpelling(templateArgument(t, 0));
            };
            if (s == "basic_string" || s == "basic_string_view" || g == "QString")
                return "string";
            if (g == "QColor")
                return "color";
            if (s == "vector" || s == "list" || s == "deque" || g == "QVector" || g == "QList")
            {
                first();
                return "vector";
            }
            if (s == "array")
            {
                first();
                return "array";
            }
            if (s == "optional")
            {
                first();
                return "optional";
            }
            if (s == "map" || s == "unordered_map" || g == "QMap" || g == "QHash")
                return "map";
            return s.empty() ? "struct" : "other";
        }

        // ── the REFLECT declaration behind a type ────────────────────────────────────

        // Types that only an alias reflects (using Inputs REFLECT(...) = ::SomeStruct;), by
        // their canonical type: a member is mostly written with the type's own name, from
        // which nothing leads to the alias.
        const std::map<std::string, CXCursor>& reflectedAliases(CXTranslationUnit tu)
        {
            static CXTranslationUnit of = nullptr;
            static std::map<std::string, CXCursor> aliases;
            if (of == tu)
                return aliases;
            of = tu;
            aliases.clear();
            clang_visitChildren(
                clang_getTranslationUnitCursor(tu),
                [](CXCursor c, CXCursor, CXClientData) {
                    if (clang_Location_isInSystemHeader(clang_getCursorLocation(c)))
                        return CXChildVisit_Continue;
                    const CXCursorKind k = clang_getCursorKind(c);
                    if (k == CXCursor_Namespace)
                        return CXChildVisit_Recurse;
                    if ((k == CXCursor_TypeAliasDecl || k == CXCursor_TypedefDecl) && clang_Cursor_hasAttrs(c)
                        && annotation(c, "reflect:"))
                        aliases.emplace(canonicalSpelling(clang_getTypedefDeclUnderlyingType(c)), c);
                    return CXChildVisit_Continue;
                },
                nullptr);
            return aliases;
        }

        // The REFLECT declaration behind a type as written: through typedefs and
        // aliases first (a REFLECT alias of a template instantiation carries the
        // annotation itself), then the canonical class / enum, then any alias of it.
        // Null if none.
        CXCursor reflectedDecl(CXType t)
        {
            for (int guard = 0; guard < 16; ++guard)
            {
                if (t.kind == CXType_Elaborated)
                {
                    t = clang_Type_getNamedType(t);
                    continue;
                }
                const CXCursor d = clang_getTypeDeclaration(t);
                if (!clang_Cursor_isNull(d) && annotation(d, "reflect:"))
                    return d;
                if (t.kind == CXType_Typedef && !clang_Cursor_isNull(d))
                {
                    t = clang_getTypedefDeclUnderlyingType(d);
                    continue;
                }
                break;
            }
            const CXType canon = clang_getCanonicalType(t);
            const CXCursor d = clang_getTypeDeclaration(canon);
            if (clang_Cursor_isNull(d) || annotation(d, "reflect:"))
                return d;
            if (canon.kind == CXType_Record || canon.kind == CXType_Enum)
            {
                const auto& aliases = reflectedAliases(clang_Cursor_getTranslationUnit(d));
                const auto it = aliases.find(canonicalSpelling(canon));
                if (it != aliases.end())
                    return it->second;
            }
            return clang_getNullCursor();
        }

        bool isReflectedFlagsEnum(CXType t)
        {
            if (t.kind != CXType_Enum)
                return false;
            const CXCursor d = reflectedDecl(t);
            return !clang_Cursor_isNull(d) && hasOpt(parseOpts(*annotation(d, "reflect:")), "flags");
        }

        // Does the REFLECT type behind `t` get flecs meta (meta, or a component
        // without nometa)?
        bool isMetaRecord(CXType t)
        {
            const CXCursor d = reflectedDecl(t);
            if (clang_Cursor_isNull(d))
                return false;
            const Opts opts = parseOpts(*annotation(d, "reflect:"));
            return (hasOpt(opts, "meta") || hasOpt(opts, "component")) && !hasOpt(opts, "nometa")
                   && !hasOpt(opts, "noregister");
        }

        // ── what flecs can describe ──────────────────────────────────────────────────

        // A string, or a vector, as flecs meta can handle them (see Field::stdUse).
        // `elem` receives the element of a vector of the module's own type. False for
        // anything else.
        bool classifyShared(CXType t, Field& f, CXType* elem)
        {
            const CXType canon = clang_getCanonicalType(t);
            const std::string s = stdName(canon), g = globalName(canon);
            const int n = canon.kind == CXType_Record ? clang_Type_getNumTemplateArguments(canon) : 0;
            const CXType arg = n > 0 ? clang_getCanonicalType(clang_Type_getTemplateArgumentAsType(canon, 0)) : CXType{};

            if (s == "basic_string" && arg.kind == CXType_Char_S)
            {
                f.stdUse = "shared";
                f.stdType = "::std::string";
                return true;
            }
            if (g == "QString" || g == "QColor")
            {
                f.stdUse = "shared";
                f.stdType = "::" + g;
                f.usesQt = true;
                return true;
            }
            const bool qt = g == "QVector" || g == "QList"; // the same class from Qt 6 on
            if ((s != "vector" && !qt) || n < 1)
                return false;
            const std::string vec = qt ? "::" + g : std::string("::std::vector");
            f.usesQt = qt;

            // Element types the host registers vectors of (register_std_types / _qt_types).
            switch (arg.kind)
            {
            case CXType_SChar:
            case CXType_UChar:
            case CXType_Short:
            case CXType_UShort:
            case CXType_Int:
            case CXType_UInt:
            case CXType_Long:
            case CXType_ULong:
            case CXType_LongLong:
            case CXType_ULongLong:
            case CXType_Float:
            case CXType_Double:
                f.stdUse = "shared";
                f.stdType = vec + "<" + take(clang_getTypeSpelling(arg)) + ">";
                return true;
            default:
                break;
            }
            Field inner;
            if (classifyShared(clang_Type_getTemplateArgumentAsType(canon, 0), inner, nullptr)
                && (inner.stdType == "::std::string" ? !qt : inner.stdType == "::QString" && qt))
            {
                f.stdUse = "shared";
                f.stdType = vec + "<" + inner.stdType + ">";
                return true;
            }
            // A vector of the module's own reflected struct or enum: module-owned.
            const CXType e = templateArgument(t, 0);
            const CXCursor ed = reflectedDecl(e);
            const bool isEnum = arg.kind == CXType_Enum;
            if (!isEnum && (clang_Cursor_isNull(ed) || !isMetaRecord(e)))
                return false;
            const std::string ename = isEnum && clang_Cursor_isNull(ed)
                                          ? "::" + scopeOf(clang_getTypeDeclaration(arg)).qualified
                                          : "::" + scopeOf(ed).qualified;
            f.stdUse = "owned";
            f.stdType = vec + "<" + ename + ">";
            if (elem)
                *elem = e;
            return true;
        }

        bool flecsCanDescribe(CXType t)
        {
            const CXType canon = clang_getCanonicalType(t);
            switch (canon.kind)
            {
            case CXType_Bool:
            case CXType_Char_S:
            case CXType_Char_U:
            case CXType_SChar:
            case CXType_UChar:
            case CXType_Short:
            case CXType_UShort:
            case CXType_Int:
            case CXType_UInt:
            case CXType_Long:
            case CXType_ULong:
            case CXType_LongLong:
            case CXType_ULongLong:
            case CXType_Float:
            case CXType_Double:
            case CXType_Enum:
                return true;
            case CXType_ConstantArray:
                return flecsCanDescribe(clang_getArrayElementType(t.kind == CXType_ConstantArray ? t : canon));
            case CXType_Record: // another struct described to flecs
                return isMetaRecord(t);
            default:
                return false;
            }
        }

        // Everything the model says about a member's type.
        void describeType(CXType t, Field& f)
        {
            f.typeSpelling = qualifiedSpelling(t);
            f.canonicalType = canonicalSpelling(t);
            f.kind = kindOf(t, &f.element);
            if (isMoveOnly(t))
                f.notInRttr = "which cannot be copied";
            else if (isArrayOfCStrings(t))
                f.notInRttr = "an array of C strings";
            const CXType canon = clang_getCanonicalType(t);
            f.flagsEnum = isReflectedFlagsEnum(canon);
            f.flecsMeta = flecsCanDescribe(t);
            CXType vecElem{};
            if (!f.flecsMeta && classifyShared(t, f, &vecElem))
            {
                f.flecsMeta = true;
                if (f.stdUse == "owned" && clang_getCanonicalType(vecElem).kind == CXType_Record)
                    f.metaDep = "::" + scopeOf(reflectedDecl(vecElem)).qualified;
            }
            CXType elem = t;
            while (clang_getCanonicalType(elem).kind == CXType_ConstantArray)
                elem = clang_getArrayElementType(elem.kind == CXType_ConstantArray ? elem
                                                                                  : clang_getCanonicalType(elem));
            if (f.flecsMeta && f.stdUse.empty() && clang_getCanonicalType(elem).kind == CXType_Record)
                f.metaDep = "::" + scopeOf(reflectedDecl(elem)).qualified; // the alias's name for an alias
            if (stdName(canon) == "optional" && clang_Type_getNumTemplateArguments(canon) == 1)
                f.optionalInner = canonicalSpelling(clang_Type_getTemplateArgumentAsType(canon, 0));
        }

        // ── checks ───────────────────────────────────────────────────────────────────

        const std::set<std::string_view> kEditorNames = { "default", "file", "savefile", "dir", "color", "text", "slider" };
        const std::set<std::string_view> kNeedsValue = { "min",    "max",    "step", "decimals", "label",    "tooltip",
                                                         "editor", "name",   "setter", "units",  "category", "rttr_name",
                                                         "add",    "policy", "element_label",    "element_value" };

        void needValues(const Opts& opts, const Loc& loc, const char* macro)
        {
            for (const Opt& o : opts)
                if (!o.hasValue && kNeedsValue.count(o.key))
                    error(loc, std::string(macro) + " key '" + o.key + "' needs a value (" + o.key + " = ...)");
        }

        void validateField(Field& f)
        {
            for (Opt& o : f.attrs)
                if (o.key == "editor")
                    o.value = unquote(o.value); // editor = file, editor = "file"
            checkKeys(On::Field, f.attrs, f.loc, "on field '" + f.name + "'");
            needValues(f.attrs, f.loc, "PROP");
            bool slider = false, hasMin = false, hasMax = false;
            for (const Opt& o : f.attrs)
            {
                if (o.key == "editor" && o.hasValue && !kEditorNames.count(o.value))
                    error(f.loc, "editor = '" + o.value + "' is not one of default|file|savefile|dir|color|text|slider");
                slider |= o.key == "slider" || (o.key == "editor" && o.value == "slider");
                hasMin |= o.key == "min";
                hasMax |= o.key == "max";
            }
            if (slider && !(hasMin && hasMax))
                error(f.loc, "slider on field '" + f.name + "' needs both min and max");
        }

        bool hasReflectFriend(CXCursor rec)
        {
            bool found = false;
            clang_visitChildren(
                rec,
                [](CXCursor c, CXCursor, CXClientData d) {
                    if (clang_getCursorKind(c) == CXCursor_FriendDecl)
                    {
                        // `template <class> friend struct ::reflect::Access;`
                        clang_visitChildren(
                            c,
                            [](CXCursor cc, CXCursor, CXClientData dd) {
                                if (take(clang_getCursorSpelling(cc)) == "Access")
                                {
                                    *static_cast<bool*>(dd) = true;
                                    return CXChildVisit_Break;
                                }
                                return CXChildVisit_Recurse;
                            },
                            d);
                    }
                    return CXChildVisit_Continue;
                },
                &found);
            return found;
        }

        // The bases a class tells RTTR itself: `using base_class_list = type_list<A, B>`,
        // which RTTR_ENABLE and REFLECT_BASES declare. RTTR then shows the members of
        // those bases on its own.
        bool rttrBaseList(CXCursor rec, std::set<std::string>& bases)
        {
            struct Ctx
            {
                std::set<std::string>* bases;
                bool found = false;
            } ctx{ &bases };
            clang_visitChildren(
                rec,
                [](CXCursor c, CXCursor, CXClientData d) {
                    const CXCursorKind k = clang_getCursorKind(c);
                    if ((k != CXCursor_TypeAliasDecl && k != CXCursor_TypedefDecl)
                        || take(clang_getCursorSpelling(c)) != "base_class_list")
                        return CXChildVisit_Continue;
                    auto* x = static_cast<Ctx*>(d);
                    x->found = true;
                    const CXType list = clang_getCanonicalType(clang_getTypedefDeclUnderlyingType(c));
                    // type_list<A, B> is one parameter pack: its members are "arguments" too
                    for (int i = 0, n = clang_Type_getNumTemplateArguments(list); i < n; ++i)
                    {
                        const CXType a = clang_Type_getTemplateArgumentAsType(list, static_cast<unsigned>(i));
                        if (a.kind != CXType_Invalid)
                            x->bases->insert(canonicalSpelling(a));
                    }
                    return CXChildVisit_Break;
                },
                &ctx);
            return ctx.found;
        }

        // Has the class, or one it derives from, such a list?
        bool inRttrHierarchy(CXCursor cls)
        {
            std::set<std::string> ignored;
            if (rttrBaseList(cls, ignored))
                return true;
            bool found = false;
            clang_visitChildren(
                cls,
                [](CXCursor c, CXCursor, CXClientData d) {
                    if (clang_getCursorKind(c) == CXCursor_CXXBaseSpecifier)
                    {
                        const CXCursor base = clang_getTypeDeclaration(clang_getCanonicalType(clang_getCursorType(c)));
                        if (!clang_Cursor_isNull(base) && clang_getCursorKind(base) != CXCursor_NoDeclFound
                            && inRttrHierarchy(base))
                        {
                            *static_cast<bool*>(d) = true;
                            return CXChildVisit_Break;
                        }
                    }
                    return CXChildVisit_Continue;
                },
                &found);
            return found;
        }

        // ── members of a reflected struct: its own and its REFLECT bases' ────────────

        // How the generated code (reflect::Access<Final>, a friend of Final when it
        // has REFLECT_FRIEND) can reach a member.
        enum class Reach
        {
            Public,      // from anywhere
            NeedsFriend, // protected/private in Final's view: only with REFLECT_FRIEND
            None,        // private to a base class: unreachable from Final
        };

        // `edges` are the inheritance accesses from Final down to the declaring class.
        Reach reachOf(CX_CXXAccessSpecifier member, const std::vector<CX_CXXAccessSpecifier>& edges)
        {
            auto rank = [](CX_CXXAccessSpecifier a) { return a == CX_CXXPublic ? 0 : a == CX_CXXProtected ? 1 : 2; };
            int s = rank(member); // 2 = private in the class that declares it
            for (auto it = edges.rbegin(); it != edges.rend(); ++it)
            {
                if (s == 2)
                    return Reach::None;
                s = std::max(s, rank(*it)); // public base keeps it, protected/private base narrows it
            }
            return s == 0 ? Reach::Public : Reach::NeedsFriend;
        }

        struct Collect
        {
            Record* r = nullptr;
            State* st = nullptr;
            std::string T;            // "::ns::Final": every member pointer is formed through it
            std::string finalName;    // for messages
            bool friendOk = false;    // Final has REFLECT_FRIEND
            std::set<std::string> taken;               // names registered so far (derived hides base)
            std::set<std::string> takenMethods;        // name + signature
            std::map<std::string, CXCursor> concrete;  // template alias: instantiated fields by name
            std::set<std::string> rttrBases;           // direct bases RTTR knows from the class
            int ownFields = 0;
            bool hasBases = false;
        };

        // `struct { ... };` / `union { ... };` inside a class: its members are the class's.
        bool isNameless(CXCursor c)
        {
            const CXCursorKind k = clang_getCursorKind(c);
            return (k == CXCursor_StructDecl || k == CXCursor_UnionDecl || k == CXCursor_ClassDecl)
                   && clang_Cursor_isAnonymousRecordDecl(c);
        }

        // The class whose members are being collected.
        struct Level
        {
            CXCursor cls;
            bool all = false;
            bool isPattern = false; // a class template's pattern: its types are dependent
            std::vector<CX_CXXAccessSpecifier> edges; // from Final down to here; empty = Final
            std::vector<CXCursor> nearer; // the classes between Final (first) and this one
            std::string from;       // the class's name; empty = Final
            bool rttrInherited = false;
            bool isFinal() const { return edges.empty(); }
        };

        // Checks that the generated code can reach member `c`; reports it if the
        // member was asked for. False: leave it out.
        bool reachable(const Collect& k, const Level& lv, CXCursor c, const std::string& what, bool asked)
        {
            CX_CXXAccessSpecifier access = clang_getCXXAccessSpecifier(c);
            // `struct { float x, y; };`: x is as accessible as the nameless struct around it
            for (CXCursor p = clang_getCursorSemanticParent(c); isNameless(p); p = clang_getCursorSemanticParent(p))
                if (clang_getCXXAccessSpecifier(p) != CX_CXXPublic)
                    access = clang_getCXXAccessSpecifier(p);
            switch (reachOf(access, lv.edges))
            {
            case Reach::Public:
                return true;
            case Reach::NeedsFriend:
                if (!k.friendOk && asked)
                    error(locOf(c), what + " is not public; add REFLECT_FRIEND to " + k.finalName);
                return k.friendOk; // `all` mode: non-public fields stay private without it
            case Reach::None:
                break;
            }
            // Through a base RTTR knows, the property is there all the same: the base's own.
            if (asked && !lv.rttrInherited)
                error(locOf(c), what + " is private to its class, so " + k.finalName
                                    + " cannot register it; make it protected or reflect it on its own class");
            return false;
        }

        // Methods of `cls` called `name`.
        std::vector<CXCursor> methodsNamed(CXCursor cls, const std::string& name)
        {
            struct Ctx
            {
                const std::string* name;
                std::vector<CXCursor> out;
            } ctx{ &name, {} };
            clang_visitChildren(
                cls,
                [](CXCursor m, CXCursor, CXClientData d) {
                    auto* x = static_cast<Ctx*>(d);
                    const CXCursorKind k = clang_getCursorKind(m);
                    if ((k == CXCursor_CXXMethod || k == CXCursor_FunctionTemplate)
                        && take(clang_getCursorSpelling(m)) == *x->name)
                        x->out.push_back(m);
                    return CXChildVisit_Continue;
                },
                &ctx);
            return ctx.out;
        }

        // A return type as the first part of a function pointer type. One that cannot
        // be written there (a pointer to a function or an array) goes through an alias.
        std::string returnSpelling(CXType t)
        {
            const std::string s = canonicalSpelling(t);
            return s.find("(*") == std::string::npos && s.find("(&") == std::string::npos ? s : "::reflect::same_t<" + s + ">";
        }

        std::string paramList(CXCursor fn)
        {
            std::string s;
            for (int i = 0, n = clang_Cursor_getNumArguments(fn); i < n; ++i)
                s += (i ? ", " : "") + canonicalSpelling(clang_getCursorType(clang_Cursor_getArgument(fn, static_cast<unsigned>(i))));
            return s;
        }

        // "name(int, double) const"
        std::string signatureOf(CXCursor m)
        {
            return take(clang_getCursorSpelling(m)) + "(" + paramList(m) + ")" + (clang_CXXMethod_isConst(m) ? " const" : "");
        }

        // "static_cast<R (::T::*)(A) const>(&::T::name)": the exact signature picks the
        // overload, turns a base class's member into one of T's, and drops noexcept.
        // In a class template the types are dependent, so only the plain address works.
        std::string methodPointer(const std::string& T, CXCursor m, bool isPattern)
        {
            const std::string name = "&" + T + "::" + take(clang_getCursorSpelling(m));
            if (isPattern)
                return name;
            const bool isStatic = clang_CXXMethod_isStatic(m);
            std::string sig = returnSpelling(clang_getCursorResultType(m)) + " (" + (isStatic ? "*" : T + "::*") + ")("
                              + paramList(m) + ")";
            if (clang_CXXMethod_isConst(m))
                sig += " const";
            return "static_cast<" + sig + ">(" + name + ")";
        }

        std::vector<Param> paramsOf(CXCursor fn)
        {
            std::vector<Param> out;
            for (int i = 0, n = clang_Cursor_getNumArguments(fn); i < n; ++i)
            {
                const CXCursor a = clang_Cursor_getArgument(fn, static_cast<unsigned>(i));
                Param p;
                p.name = take(clang_getCursorSpelling(a));
                if (p.name.empty())
                    p.name = "arg" + std::to_string(i);
                p.type = qualifiedSpelling(clang_getCursorType(a));
                p.canonicalType = isDependent(clang_getCursorType(a)) ? p.type : canonicalSpelling(clang_getCursorType(a));
                out.push_back(std::move(p));
            }
            return out;
        }

        // Does a class nearer to Final declare something else called `name`? Then
        // &Final::name is that, not the base's member. For a method, one with the same
        // parameters is an override and fine, and so is `using Base::name;`.
        bool isHidden(const Level& lv, const std::string& name, const std::string* signature)
        {
            struct Ctx
            {
                const std::string* name;
                const std::string* signature;
                bool other = false, same = false;
            } ctx{ &name, signature };
            for (const CXCursor& cls : lv.nearer)
                clang_visitChildren(
                    cls,
                    [](CXCursor c, CXCursor, CXClientData d) {
                        auto* x = static_cast<Ctx*>(d);
                        if (isNameless(c))
                            return CXChildVisit_Recurse;
                        const CXCursorKind k = clang_getCursorKind(c);
                        if (k != CXCursor_FieldDecl && k != CXCursor_VarDecl && k != CXCursor_CXXMethod
                            && k != CXCursor_FunctionTemplate && k != CXCursor_UsingDeclaration)
                            return CXChildVisit_Continue;
                        if (take(clang_getCursorSpelling(c)) != *x->name)
                            return CXChildVisit_Continue;
                        x->other = true;
                        x->same |= k == CXCursor_UsingDeclaration
                                   || (x->signature && k == CXCursor_CXXMethod && signatureOf(c) == *x->signature);
                        return CXChildVisit_Continue;
                    },
                    &ctx);
            return ctx.other && !ctx.same;
        }

        // "getSpeed" / "get_speed" → "speed"; anything else stays as it is.
        std::string propertyNameFromGetter(const std::string& m)
        {
            std::string n = m;
            if (n.rfind("get_", 0) == 0 && n.size() > 4)
                n = n.substr(4);
            else if ((n.rfind("get", 0) == 0 || n.rfind("Get", 0) == 0) && n.size() > 3
                     && std::isupper(static_cast<unsigned char>(n[3])))
                n = n.substr(3);
            else
                return m;
            n[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(n[0])));
            return n;
        }

        // PROP on a const getter: `PROP(setter = setSpeed) float getSpeed() const;`
        void addAccessor(Collect& k, const Level& lv, CXCursor m, const std::string& annot)
        {
            Field f;
            f.loc = locOf(m);
            f.doc = docOf(m);
            f.from = lv.from;
            f.rttrInherited = lv.rttrInherited;
            f.access = accessName(clang_getCXXAccessSpecifier(m));
            f.getter = take(clang_getCursorSpelling(m));
            f.attrs = parseOpts(annot);
            if (clang_getCursorKind(m) != CXCursor_CXXMethod || clang_CXXMethod_isStatic(m)
                || clang_Cursor_getNumArguments(m) != 0 || !clang_CXXMethod_isConst(m)
                || clang_getCursorResultType(m).kind == CXType_Void)
            {
                error(f.loc, "PROP on a method needs a non-static const getter without parameters ('" + f.getter
                                 + "'); FUNC reflects any other method");
                return;
            }
            if (!reachable(k, lv, m, "getter '" + f.getter + "'", lv.isFinal()))
                return;
            for (const Opt& o : f.attrs)
            {
                if (o.key == "setter")
                    f.setter = o.value;
                if (o.key == "name" && o.hasValue)
                    f.name = unquote(o.value);
            }
            if (f.name.empty())
                f.name = propertyNameFromGetter(f.getter);
            if (k.taken.count(f.name))
            {
                if (lv.isFinal())
                    error(f.loc, "property '" + f.name + "' is registered twice in " + k.finalName);
                return; // a derived class's own property hides the base's
            }
            const std::string sig = signatureOf(m);
            if (isHidden(lv, f.getter, &sig))
            {
                warning(f.loc, "getter '" + f.getter + "' is hidden by another member of that name in " + k.finalName
                                   + "; property '" + f.name + "' is not registered on it");
                return;
            }
            if (lv.isPattern && methodsNamed(lv.cls, f.getter).size() != 1)
            {
                error(f.loc, "overloaded getter '" + f.getter + "' in a class template: give it a unique name");
                return;
            }
            f.getterExpr = methodPointer(k.T, m, lv.isPattern);

            if (!f.setter.empty())
            {
                const auto setters = methodsNamed(lv.cls, f.setter);
                if (setters.size() != 1)
                {
                    error(f.loc, setters.empty() ? "setter '" + f.setter + "' not found in " + k.finalName
                                                 : "setter '" + f.setter + "' is overloaded: give it a unique name");
                    return;
                }
                const CXCursor sm = setters[0];
                const std::string setterSig = signatureOf(sm);
                if (isHidden(lv, f.setter, &setterSig))
                {
                    warning(f.loc, "setter '" + f.setter + "' is hidden by another member of that name in " + k.finalName
                                       + "; property '" + f.name + "' is not registered on it");
                    return;
                }
                if (clang_getCursorKind(sm) != CXCursor_CXXMethod || clang_CXXMethod_isStatic(sm)
                    || clang_Cursor_getNumArguments(sm) != 1 || clang_CXXMethod_isConst(sm))
                {
                    error(f.loc, "setter '" + f.setter + "' must be a non-const member function taking one argument");
                    return;
                }
                if (!reachable(k, lv, sm, "setter '" + f.setter + "'", true))
                    return;
                f.setterExpr = methodPointer(k.T, sm, lv.isPattern);
            }
            // The value's type: what the getter returns, without reference and const
            CXType value = clang_getCursorResultType(m);
            if (value.kind == CXType_LValueReference || value.kind == CXType_RValueReference)
                value = clang_getPointeeType(value);
            describeType(clang_getUnqualifiedType(value), f);
            // flecs describes data members only
            f.flecsMeta = f.usesQt = false;
            f.metaDep.clear();
            if (lv.isFinal()) // a base's own type has reported it already
                validateField(f);
            k.taken.insert(f.name);
            k.r->fields.push_back(std::move(f));
        }

        void addField(Collect& k, const Level& lv, CXCursor c)
        {
            Field f;
            f.name = take(clang_getCursorSpelling(c));
            f.loc = locOf(c);
            const auto prop = annotation(c, "prop:");
            const bool no = annotation(c, "noprop:").has_value();
            const std::string what = "field '" + f.name + "'";
            if (f.name.empty())
                return; // a nameless struct or union: its members come on their own
            if (prop && no)
            {
                error(f.loc, what + " has both PROP and NOPROP");
                return;
            }
            // Of a nameless union only what is asked for: its members are one and the same.
            const bool inUnion = clang_getCursorKind(clang_getCursorSemanticParent(c)) == CXCursor_UnionDecl;
            if (!(lv.all && !inUnion ? !no : prop.has_value()))
                return;
            if (!reachable(k, lv, c, what, prop.has_value()))
                return;
            const auto conc = k.concrete.find(f.name);
            // In a template alias the pattern's field is dependent; the instantiated
            // one has the real type.
            const CXType type = clang_getCursorType(conc != k.concrete.end() ? conc->second : c);
            if (type.kind == CXType_LValueReference || type.kind == CXType_RValueReference)
            {
                if (prop)
                    error(f.loc, "reference member '" + f.name + "' cannot be reflected (no pointer-to-member)");
                return;
            }
            if (clang_Cursor_isBitField(c))
            {
                if (prop)
                    error(f.loc, "bit-field '" + f.name + "' cannot be reflected (no pointer-to-member)");
                return;
            }
            if (k.taken.count(f.name) || isHidden(lv, f.name, nullptr))
            {
                if (!lv.isFinal() && prop)
                    warning(f.loc, what + " is hidden by a member of the same name in " + k.finalName + " and not registered on it");
                return;
            }

            if (prop)
                f.attrs = parseOpts(*prop);
            if (hasOpt(f.attrs, "setter"))
                error(f.loc, "setter = is for PROP on a getter method, not on " + what);
            f.doc = docOf(c);
            f.from = lv.from;
            f.rttrInherited = lv.rttrInherited;
            f.access = accessName(clang_getCXXAccessSpecifier(c));
            describeType(type, f);
            CXType element = clang_getCanonicalType(type);
            while (element.kind == CXType_ConstantArray)
                element = clang_getCanonicalType(clang_getArrayElementType(element));
            f.isConst = clang_isConstQualifiedType(element);
            if (f.isConst)
            {
                f.flecsMeta = f.usesQt = false; // flecs writes what it knows
                f.metaDep.clear();
            }
            if (!f.notInRttr.empty() && prop && k.r->registered && k.st->options.forRttr)
                error(f.loc, what + ": RTTR cannot hold a '" + f.typeSpelling + "', " + f.notInRttr);
            const std::string direct = "&" + k.T + "::" + f.name;
            f.memberExpr = lv.isFinal() ? direct : "::reflect::as_member<" + k.T + ">(" + direct + ")";
            if (lv.isFinal())
                validateField(f);
            k.taken.insert(f.name);
            k.r->fields.push_back(std::move(f));
        }

        void addMethod(Collect& k, const Level& lv, CXCursor c, const std::string& annot)
        {
            Method m;
            m.loc = locOf(c);
            m.name = take(clang_getCursorSpelling(c));
            const std::string what = "method '" + m.name + "'";
            if (clang_getCursorKind(c) == CXCursor_FunctionTemplate)
            {
                error(m.loc, "FUNC on the template '" + m.name + "': a function template has no address to register");
                return;
            }
            if (!reachable(k, lv, c, what, lv.isFinal()))
                return;
            if (lv.isPattern && methodsNamed(lv.cls, m.name).size() != 1)
            {
                error(m.loc, "overloaded " + what + " in a class template: give it a unique name");
                return;
            }
            const std::string sig = signatureOf(c);
            if (!k.takenMethods.insert(sig).second)
                return; // the derived class has it already
            if (isHidden(lv, m.name, &sig))
            {
                warning(m.loc, what + " is hidden by another member of that name in " + k.finalName + " and not registered on it");
                return;
            }
            m.attrs = parseOpts(annot);
            m.doc = docOf(c);
            m.from = lv.from;
            m.rttrInherited = lv.rttrInherited;
            m.returnType = qualifiedSpelling(clang_getCursorResultType(c));
            m.params = paramsOf(c);
            m.isConst = clang_CXXMethod_isConst(c);
            m.isStatic = clang_CXXMethod_isStatic(c);
            m.pointerExpr = methodPointer(k.T, c, lv.isPattern);
            if (lv.isFinal())
            {
                checkKeys(On::Method, m.attrs, m.loc, "on " + what);
                needValues(m.attrs, m.loc, "FUNC");
            }
            k.r->methods.push_back(std::move(m));
        }

        void addConstructor(Collect& k, const Level& lv, CXCursor c, const std::string& annot)
        {
            Constructor ctor;
            ctor.loc = locOf(c);
            if (clang_getCursorKind(c) != CXCursor_Constructor || lv.isPattern)
            {
                error(ctor.loc, "CTOR belongs on a constructor of a class that is not a template");
                return;
            }
            if (clang_getCXXAccessSpecifier(c) != CX_CXXPublic)
            {
                error(ctor.loc, "CTOR on a constructor of " + k.finalName + " that is not public: RTTR itself calls it");
                return;
            }
            ctor.attrs = parseOpts(annot);
            ctor.params = paramsOf(c);
            checkKeys(On::Constructor, ctor.attrs, ctor.loc, "on a constructor of " + k.finalName);
            needValues(ctor.attrs, ctor.loc, "CTOR");
            if (const Opt* p = findOpt(ctor.attrs, "policy"))
                if (p->hasValue && p->value != "shared" && p->value != "object" && p->value != "raw")
                    error(ctor.loc, "policy = '" + p->value + "' is not one of shared|object|raw");
            k.r->constructors.push_back(std::move(ctor));
        }

        void collectMembers(Collect& k, const Level& lv);

        // The members of `lv`'s REFLECT bases, which come after its own.
        void collectBases(Collect& k, const Level& lv, const std::vector<CXCursor>& bases)
        {
            for (const CXCursor& b : bases)
            {
                const CXType bt = clang_getCanonicalType(clang_getCursorType(b));
                const CXCursor bdecl = clang_getTypeDeclaration(bt);
                const std::string bname = take(clang_getTypeSpelling(bt));
                const CX_CXXAccessSpecifier access = clang_getCXXAccessSpecifier(b);
                const bool known = !clang_Cursor_isNull(bdecl) && clang_getCursorKind(bdecl) != CXCursor_NoDeclFound;
                const auto battr = known ? annotation(bdecl, "reflect:") : std::nullopt;
                if (lv.isFinal())
                    k.r->bases.push_back({ bname, accessName(access), battr.has_value() });
                if (!known)
                {
                    warning(locOf(b), "base '" + bname + "' of " + k.finalName
                                          + " is not a concrete class here; its fields are not registered");
                    continue;
                }
                // RTTR would take the base's list for this class's own, and the base for its type.
                if (lv.isFinal() && !k.r->rttrBases && k.r->registered && k.st->options.forRttr && inRttrHierarchy(bdecl))
                    error(locOf(b), "'" + bname + "' tells RTTR its bases (RTTR_ENABLE or REFLECT_BASES), so " + k.finalName
                                        + " has to as well: add REFLECT_BASES(" + bname + ") to it (reflect/Bases.h)");
                // RTTR shows an inherited member itself when the class told it the base.
                const bool byRttr = lv.isFinal() ? k.rttrBases.count(bname) != 0 : lv.rttrInherited;
                if (clang_isVirtualBase(b))
                {
                    if (!byRttr)
                        warning(locOf(b), "virtual base '" + bname + "': its fields are not registered on " + k.finalName);
                    continue;
                }
                if (!battr)
                {
                    int n = 0;
                    clang_visitChildren(
                        bdecl,
                        [](CXCursor c, CXCursor, CXClientData d) {
                            if (clang_getCursorKind(c) == CXCursor_FieldDecl)
                                ++*static_cast<int*>(d);
                            return CXChildVisit_Continue;
                        },
                        &n);
                    if (n && !byRttr)
                        warning(locOf(b), "base '" + bname + "' is not REFLECT: its fields are not registered on " + k.finalName);
                    continue;
                }
                Level next;
                next.cls = bdecl;
                next.all = k.st->options.defaultAll;
                for (const Opt& o : parseOpts(*battr))
                {
                    if (o.key == "all" || (o.key == "fields" && o.value == "all"))
                        next.all = true;
                    else if (o.key == "explicit" || (o.key == "fields" && o.value == "explicit"))
                        next.all = false;
                }
                next.nearer = lv.nearer;
                next.nearer.push_back(lv.cls);
                next.edges = lv.edges;
                next.edges.push_back(access);
                next.from = bname;
                next.rttrInherited = byRttr;
                collectMembers(k, next);
            }
        }

        struct MemberCtx
        {
            Collect* k;
            const Level* lv;
            std::vector<CXCursor> bases;
        };

        CXChildVisitResult visitMember(CXCursor c, CXCursor, CXClientData d)
        {
            auto* x = static_cast<MemberCtx*>(d);
            Collect& k = *x->k;
            const Level& lv = *x->lv;
            if (isNameless(c))
            {
                clang_visitChildren(c, visitMember, d);
                return CXChildVisit_Continue;
            }
            switch (clang_getCursorKind(c))
            {
            case CXCursor_CXXBaseSpecifier:
                x->bases.push_back(c);
                break;
            case CXCursor_FieldDecl:
                if (lv.isFinal())
                    ++k.ownFields;
                addField(k, lv, c);
                break;
            case CXCursor_VarDecl:
                if (annotation(c, "prop:"))
                    error(locOf(c), "PROP on the static member '" + take(clang_getCursorSpelling(c))
                                        + "': it belongs to no object; a const getter can return it");
                break;
            case CXCursor_CXXMethod:
            case CXCursor_FunctionTemplate:
            case CXCursor_ConversionFunction:
            {
                const auto prop = annotation(c, "prop:"), method = annotation(c, "method:");
                if (prop && method)
                    error(locOf(c), "'" + take(clang_getCursorSpelling(c)) + "' has both PROP and FUNC");
                else if (prop)
                    addAccessor(k, lv, c, *prop);
                else if (method)
                    addMethod(k, lv, c, *method);
                [[fallthrough]];
            }
            case CXCursor_Constructor:
            case CXCursor_Destructor:
                if (lv.isFinal())
                    if (const auto ctor = annotation(c, "ctor:"))
                        addConstructor(k, lv, c, *ctor);
                break;
            default:
                break;
            }
            return CXChildVisit_Continue;
        }

        void collectMembers(Collect& k, const Level& lv)
        {
            MemberCtx ctx{ &k, &lv, {} };
            clang_visitChildren(lv.cls, visitMember, &ctx);
            if (!ctx.bases.empty())
                k.hasBases = true;
            collectBases(k, lv, ctx.bases);
        }

        // ── the REFLECT declarations ─────────────────────────────────────────────────

        // A type nested in a class can be named from outside only if it is public there.
        void checkPublic(CXCursor c, bool registered, const Loc& loc, const std::string& name)
        {
            if (!registered)
                return;
            for (CXCursor p = c; !clang_Cursor_isNull(p) && clang_getCursorKind(p) != CXCursor_TranslationUnit;
                 p = clang_getCursorSemanticParent(p))
            {
                const CX_CXXAccessSpecifier a = clang_getCXXAccessSpecifier(p);
                if (a == CX_CXXPrivate || a == CX_CXXProtected)
                {
                    error(loc, "'" + name + "' is " + accessName(a) + " in its class; generated code can only name a public type");
                    return;
                }
            }
        }

        // `c` is the struct's definition, or (concrete != nullptr) a REFLECT alias of a
        // struct or a class template instantiation, whose type is `*concrete`.
        void handleRecord(State& st, CXCursor c, const std::string& annot, const CXType* concrete = nullptr)
        {
            Record r;
            r.loc = locOf(c);
            r.scope = scopeOf(c);
            if (!r.scope.ok)
            {
                error(r.loc, "REFLECT type must be nameable from another file (no anonymous namespace / local / unnamed type)");
                return;
            }
            const CXType self = concrete ? *concrete : clang_getCanonicalType(clang_getCursorType(c));
            const std::string canon = canonicalSpelling(self);
            if (!st.seen.insert(canon).second)
            {
                error(r.loc, "'" + canon + "' is reflected twice in this header (an alias and the type, or two aliases)");
                return;
            }
            r.doc = docOf(c);
            r.attrs = parseOpts(annot);
            checkKeys(On::Type, r.attrs, r.loc, "on '" + r.scope.qualified + "'");
            needValues(r.attrs, r.loc, "REFLECT");

            Level lv;
            lv.all = st.options.defaultAll;
            bool noMeta = false;
            r.rttrName = cppString(r.scope.qualified);
            r.flecsName = "nullptr";
            for (const Opt& o : r.attrs)
            {
                if (o.key == "all")
                    lv.all = true;
                else if (o.key == "explicit")
                    lv.all = false;
                else if (o.key == "fields")
                {
                    if (o.value != "all" && o.value != "explicit")
                        error(r.loc, "fields = '" + o.value + "' is not one of all|explicit");
                    lv.all = o.value == "all";
                }
                else if (o.key == "component")
                    r.component = true;
                else if (o.key == "meta")
                    r.meta = true;
                else if (o.key == "nometa")
                    noMeta = true;
                else if (o.key == "readonly")
                    r.readOnly = true;
                else if (o.key == "noregister")
                    r.registered = false;
                else if (o.key == "editable")
                    r.editable = true;
                else if (o.key == "name")
                    r.flecsName = o.value;
                else if (o.key == "rttr_name")
                    r.rttrName = o.value;
            }
            checkPublic(c, r.registered, r.loc, r.scope.qualified);
            if (!r.component && hasOpt(r.attrs, "add"))
                error(r.loc, "add = is for a flecs component: use REFLECT(component, add = ...)");
            if (!r.registered && (r.component || r.meta || r.editable))
                error(r.loc, "REFLECT: noregister contradicts component / meta / editable");
            // Components are described to flecs (meta) unless told not to: that is
            // what lets flecs show them, serialise them and keep them across a reload.
            if (noMeta && r.meta)
                error(r.loc, "REFLECT: both meta and nometa");
            r.meta = (r.meta || r.component) && !noMeta;

            // Where the members come from: the struct, or for an alias the class
            // template's pattern (annotations, access, methods) with the field types
            // of the instantiation.
            lv.cls = c;
            Collect k;
            if (concrete)
            {
                const CXCursor spec = clang_getTypeDeclaration(*concrete);
                const CXCursor pattern = clang_getSpecializedCursorTemplate(spec);
                lv.cls = clang_Cursor_isNull(pattern) ? spec : pattern;
                lv.isPattern = !clang_Cursor_isNull(pattern);
                clang_Type_visitFields(
                    *concrete,
                    [](CXCursor f, CXClientData d) {
                        static_cast<std::map<std::string, CXCursor>*>(d)->emplace(take(clang_getCursorSpelling(f)), f);
                        return CXVisit_Continue;
                    },
                    &k.concrete);
            }
            k.r = &r;
            k.st = &st;
            k.T = "::" + r.scope.qualified;
            k.finalName = r.scope.qualified;
            k.friendOk = hasReflectFriend(lv.cls);
            r.rttrBases = rttrBaseList(lv.cls, k.rttrBases);
            collectMembers(k, lv);

            r.kind = concrete ? "alias" : clang_getCursorKind(c) == CXCursor_ClassDecl ? "class" : "struct";
            r.isTag = k.ownFields == 0 && !k.hasBases && !concrete;
            if (r.isTag)
                r.meta = false; // nothing to describe
            Item it;
            it.rec = std::move(r);
            st.items.push_back(std::move(it));
        }

        // `def` has the values: `c` itself, or the enum that the alias `c` names.
        void handleEnum(State& st, CXCursor c, const std::string& annot, CXCursor def)
        {
            Enum e;
            e.loc = locOf(c);
            e.scope = scopeOf(c);
            if (!e.scope.ok)
            {
                error(e.loc, "REFLECT enum must be named and reachable from another file");
                return;
            }
            e.doc = docOf(c);
            const CXType underlying = clang_getEnumDeclIntegerType(def);
            e.underlying = canonicalSpelling(underlying);
            e.isUnsigned = isInteger(clang_getCanonicalType(underlying).kind) && e.underlying.rfind("unsigned", 0) == 0;
            e.rttrName = cppString(e.scope.qualified);
            e.flecsName = "nullptr";
            e.attrs = parseOpts(annot);
            checkKeys(On::Enum, e.attrs, e.loc, "on enum '" + e.scope.qualified + "'");
            needValues(e.attrs, e.loc, "REFLECT");
            for (const Opt& o : e.attrs)
            {
                if (o.key == "flags")
                    e.flags = true;
                else if (o.key == "component")
                    e.component = true;
                else if (o.key == "noregister")
                    e.registered = false;
                else if (o.key == "name")
                    e.flecsName = o.value;
                else if (o.key == "rttr_name")
                    e.rttrName = o.value;
            }
            checkPublic(c, e.registered, e.loc, e.scope.qualified);
            if (!e.registered && e.component)
                error(e.loc, "REFLECT: noregister contradicts component");
            clang_visitChildren(
                def,
                [](CXCursor v, CXCursor, CXClientData d) {
                    if (clang_getCursorKind(v) != CXCursor_EnumConstantDecl || annotation(v, "noprop:"))
                        return CXChildVisit_Continue;
                    Enumerator en;
                    en.name = take(clang_getCursorSpelling(v));
                    en.value = clang_getEnumConstantDeclValue(v);
                    en.doc = docOf(v);
                    if (const auto a = annotation(v, "prop:"))
                    {
                        en.attrs = parseOpts(*a);
                        checkKeys(On::Enumerator, en.attrs, locOf(v), "on enumerator '" + en.name + "'");
                        needValues(en.attrs, locOf(v), "PROP");
                    }
                    static_cast<Enum*>(d)->values.push_back(std::move(en));
                    return CXChildVisit_Continue;
                },
                &e);
            Item it;
            it.en = std::move(e);
            st.items.push_back(std::move(it));
        }

        void handleFunction(State& st, CXCursor c, const std::string& annot)
        {
            Method f;
            f.loc = locOf(c);
            f.scope = scopeOf(c);
            f.name = take(clang_getCursorSpelling(c));
            if (!f.scope.ok)
            {
                error(f.loc, "REFLECT function '" + f.name + "' must be reachable from another file (no anonymous namespace)");
                return;
            }
            if (!st.seen.insert(f.scope.qualified + "(" + paramList(c) + ")").second)
                return; // declared again, or defined further down
            f.doc = docOf(c);
            f.attrs = parseOpts(annot);
            checkKeys(On::Function, f.attrs, f.loc, "on function '" + f.scope.qualified + "'");
            needValues(f.attrs, f.loc, "REFLECT");
            f.returnType = qualifiedSpelling(clang_getCursorResultType(c));
            f.params = paramsOf(c);
            f.isStatic = true;
            f.registered = !hasOpt(f.attrs, "noregister");
            f.pointerExpr = "static_cast<" + returnSpelling(clang_getCursorResultType(c)) + " (*)(" + paramList(c) + ")>(&::"
                            + f.scope.qualified + ")";
            Item it;
            it.fn = std::move(f);
            st.items.push_back(std::move(it));
        }

        // PROP in a type without REFLECT does nothing: say so.
        void checkUnmarked(CXCursor c)
        {
            clang_visitChildren(
                c,
                [](CXCursor m, CXCursor cls, CXClientData) {
                    if (isNameless(m))
                        return CXChildVisit_Recurse;
                    const CXCursorKind k = clang_getCursorKind(m);
                    if (k != CXCursor_FieldDecl && k != CXCursor_CXXMethod && k != CXCursor_Constructor)
                        return CXChildVisit_Continue;
                    const char* macro = annotation(m, "prop:")     ? "PROP"
                                        : annotation(m, "method:") ? "FUNC"
                                        : annotation(m, "ctor:")   ? "CTOR"
                                                                   : nullptr;
                    if (!macro)
                        return CXChildVisit_Continue;
                    while (isNameless(cls))
                        cls = clang_getCursorSemanticParent(cls);
                    error(locOf(m), std::string(macro) + " has no effect: '" + take(clang_getCursorSpelling(cls))
                                        + "' is not reflected; add REFLECT() to it");
                    return CXChildVisit_Break;
                },
                nullptr);
        }

        CXChildVisitResult visitTop(CXCursor c, CXCursor, CXClientData d)
        {
            auto* st = static_cast<State*>(d);
            if (!clang_Location_isFromMainFile(clang_getCursorLocation(c)))
                return CXChildVisit_Continue;
            switch (clang_getCursorKind(c))
            {
            case CXCursor_Namespace:
            case CXCursor_LinkageSpec:
                return CXChildVisit_Recurse;
            case CXCursor_StructDecl:
            case CXCursor_ClassDecl:
                if (clang_isCursorDefinition(c))
                {
                    if (auto a = annotation(c, "reflect:"))
                        handleRecord(*st, c, *a);
                    else if (!isNameless(c)) // its members belong to the class around it
                        checkUnmarked(c);
                }
                clang_visitChildren(c, visitTop, d); // nested types
                return CXChildVisit_Continue;
            case CXCursor_ClassTemplate:
                if (annotation(c, "reflect:"))
                    error(locOf(c), "REFLECT on a class template is not supported; reflect an instantiation through an "
                                    "alias instead: using Vec3f REFLECT() = Vec3<float>;");
                return CXChildVisit_Continue;
            case CXCursor_TypeAliasDecl:
            case CXCursor_TypedefDecl:
                if (auto a = annotation(c, "reflect:"))
                {
                    const CXType u = clang_getCanonicalType(clang_getTypedefDeclUnderlyingType(c));
                    if (u.kind == CXType_Enum)
                        handleEnum(*st, c, *a, clang_getTypeDeclaration(u));
                    else if (u.kind != CXType_Record)
                        error(locOf(c), "a REFLECT alias must name a class or an enum");
                    else if (clang_Type_getSizeOf(u) < 0)
                        error(locOf(c), "'" + take(clang_getTypeSpelling(u)) + "' could not be instantiated here");
                    else
                        handleRecord(*st, c, *a, &u);
                }
                return CXChildVisit_Continue;
            case CXCursor_EnumDecl:
                if (clang_isCursorDefinition(c))
                    if (auto a = annotation(c, "reflect:"))
                        handleEnum(*st, c, *a, c);
                return CXChildVisit_Continue;
            case CXCursor_FunctionDecl:
                if (auto a = annotation(c, "reflect:"))
                    handleFunction(*st, c, *a);
                return CXChildVisit_Continue;
            case CXCursor_FunctionTemplate:
                if (annotation(c, "reflect:"))
                    error(locOf(c), "REFLECT on the function template '" + take(clang_getCursorSpelling(c))
                                        + "': it has no address to register");
                return CXChildVisit_Continue;
            case CXCursor_CXXMethod:
                if (annotation(c, "reflect:"))
                    error(locOf(c), "REFLECT on the method '" + take(clang_getCursorSpelling(c)) + "': use FUNC");
                return CXChildVisit_Continue;
            default:
                return CXChildVisit_Continue;
            }
        }
    } // namespace

    std::vector<std::string> incompleteAliases(CXTranslationUnit tu)
    {
        std::vector<std::string> out;
        clang_visitChildren(
            clang_getTranslationUnitCursor(tu),
            [](CXCursor c, CXCursor, CXClientData d) {
                if (!clang_Location_isFromMainFile(clang_getCursorLocation(c)))
                    return CXChildVisit_Continue;
                const CXCursorKind k = clang_getCursorKind(c);
                if (k == CXCursor_Namespace || k == CXCursor_LinkageSpec || k == CXCursor_StructDecl
                    || k == CXCursor_ClassDecl)
                    return CXChildVisit_Recurse;
                if ((k == CXCursor_TypeAliasDecl || k == CXCursor_TypedefDecl) && annotation(c, "reflect:"))
                {
                    const CXType u = clang_getCanonicalType(clang_getTypedefDeclUnderlyingType(c));
                    const Scope sc = scopeOf(c);
                    if (u.kind == CXType_Record && clang_Type_getSizeOf(u) < 0 && sc.ok)
                        static_cast<std::vector<std::string>*>(d)->push_back(sc.qualified);
                }
                return CXChildVisit_Continue;
            },
            &out);
        return out;
    }

    void analyze(CXTranslationUnit tu, const AnalyzeOptions& options, Module& out)
    {
        State st;
        st.options = options;
        clang_visitChildren(clang_getTranslationUnitCursor(tu), visitTop, &st);
        out.items = std::move(st.items);
    }
} // namespace reflectgen
