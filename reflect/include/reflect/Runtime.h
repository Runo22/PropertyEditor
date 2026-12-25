#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  Runtime.h — included by the files reflectgen generates. Collects every
//  reflected type of ONE module (the exe or one DLL) and registers / unregisters
//  them with RTTR, flecs and the rpe property editor (TypeBridge). Each of the
//  three is used when its headers are found; REFLECT_NO_RTTR, REFLECT_NO_FLECS and
//  REFLECT_NO_RPE leave one out.
//
//  The type list is PER MODULE: nothing here is exported, so on Windows each DLL
//  that includes this header gets its own copy (and on ELF it is forced hidden).
//  Call these from the module that owns the types — i.e. from the plugin's own
//  load/unload entry points, never from the host on the plugin's behalf.
//
//  Plugin lifecycle (docs/plugins.md has the rules):
//
//      LoadLibrary
//      reflect::register_types();          // RTTR + rpe bridges (process level)
//      reflect::register_world(world);     // flecs components   (per world, sim thread)
//      ...
//      std::string keep = reflect::save_world(world); // (hot reload) component data
//      if (!reflect::unregister_world(world)) // takes everything of the module out of the
//          return false;                      //   world (sim thread, outside progress());
//                                          //   false: still in use, stay loaded
//      reflect::unregister_types();        // drop rpe bridges (GUI stops inspecting)
//      FreeLibrary                          // RTTR undoes this module's registrations
//      ... rebuild, LoadLibrary, register_types(), register_world(world) ...
//      reflect::load_world(world, keep);   // the values are back, by member name
// ─────────────────────────────────────────────────────────────────────────────

#include "reflect/Reflect.h"
#include "reflect/Hints.h"

#if !defined(REFLECT_NO_RTTR) && __has_include(<rttr/registration.h>)
#define REFLECT_WITH_RTTR 1
#include "reflect/RttrCompat.h" // before any RTTR header
#include <rttr/registration.h>
#else
#define REFLECT_WITH_RTTR 0
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if REFLECT_WITH_RTTR && !defined(REFLECT_NO_RPE) && __has_include(<rpe/core/TypeBridge.h>)
#define REFLECT_WITH_RPE 1
#include <rpe/core/EditorHints.h>
#include <rpe/core/FlagsSupport.h>
#include <rpe/core/Log.h>
#include <rpe/core/OptionalSupport.h>
#include <rpe/core/TypeBridge.h>
static_assert(reflect::hint::Min == rpe::hint::Min && reflect::hint::ReadOnly == rpe::hint::ReadOnly,
              "reflect/Hints.h and rpe/core/EditorHints.h must agree on the metadata keys");
#else
#define REFLECT_WITH_RPE 0
#endif

#if !defined(REFLECT_NO_FLECS) && __has_include(<flecs.h>)
#define REFLECT_WITH_FLECS 1
// Generated files include your header first, and if that brings Qt, its keyword
// macros are defined by now: flecs.h has functions called emit().
#pragma push_macro("emit")
#pragma push_macro("signals")
#pragma push_macro("slots")
#undef emit
#undef signals
#undef slots
#include <flecs.h>
#if REFLECT_WITH_RPE
#include <rpe/ecs/ComponentRegistry.h>
#endif
#pragma pop_macro("slots")
#pragma pop_macro("signals")
#pragma pop_macro("emit")
#else
#define REFLECT_WITH_FLECS 0
#endif

#if REFLECT_WITH_FLECS
#include "reflect/Module.h"
#endif

#if defined(_MSC_VER)
#define REFLECT_NOINLINE __declspec(noinline)
#else
#define REFLECT_NOINLINE __attribute__((noinline))
#endif

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility push(hidden) // keep every symbol below module-local on ELF
#endif

namespace reflect
{

    struct TypeEntry
    {
        const char* name;
#if REFLECT_WITH_RTTR
        void (*rttr)();       // RTTR registration (once per module load), may be null
        rttr::type (*type)(); // the type; null for a function
        void (*bridge)();   // rpe bridges, may be null
        void (*unbridge)(); // undo bridge(), may be null
#endif
#if REFLECT_WITH_FLECS
        void (*flecs)(flecs::world&);      // may be null (not a component)
        bool (*flecsReady)(flecs::world&); // null = no dependencies; else true once
                                           //   the meta types it embeds are described
        flecs::entity_t (*flecsId)(flecs::world&); // its component in a world, or 0
#endif
        TypeEntry* next = nullptr;
    };

    // A type that cannot be written in front of a declarator, such as a pointer to
    // a function, as a function's return type.
    template <class T>
    struct same
    {
        using type = T;
    };
    template <class T>
    using same_t = typename same<T>::type;

    // &Derived::baseField has the type `M Base::*`; RTTR and flecs need it as a
    // member of the class being registered: `M Derived::*` (same offset).
    template <class D, class M, class B>
    constexpr M D::*as_member(M B::*p) noexcept
    {
        return static_cast<M D::*>(p);
    }

    namespace detail
    {
        template <class>
        struct MemberClass;
        template <class C, class M>
        struct MemberClass<M C::*>
        {
            using type = C;
        };
        template <class Member>
        using memberClass = typename MemberClass<Member>::type;

        inline TypeEntry*& head()
        {
            static TypeEntry* h = nullptr;
            return h;
        }
        inline TypeEntry*& tail()
        {
            static TypeEntry* t = nullptr;
            return t;
        }

        // Generated files link their entries in during static initialisation of
        // THIS module (the .gen.cpp files are compiled into it, not a static lib).
        // Appended, so types keep their declaration order within a header.
        struct AutoLink
        {
            explicit AutoLink(TypeEntry& e)
            {
                (head() ? tail()->next : head()) = &e;
                tail() = &e;
            }
        };

        // Something its developer should know: to rpe's log (rpe::setLogHandler) if rpe is
        // there, else to flecs'.
        inline void warn(const std::string& text)
        {
#if REFLECT_WITH_RPE
            rpe::logf(rpe::LogLevel::Warning, "reflect", "%s", text.c_str());
#elif REFLECT_WITH_FLECS
            ecs_warn("reflect: %s", text.c_str());
#else
            std::fprintf(stderr, "reflect: %s\n", text.c_str());
#endif
        }

        inline bool& rttrDone()
        {
            static bool done = false;
            return done;
        }

#if REFLECT_WITH_FLECS
        // flecs types this module registers beyond its components (vectors of its own
        // types), as functions that find them in a world, for unregister_world().
        inline std::vector<flecs::entity_t (*)(flecs::world&)>& ownedFlecsTypes()
        {
            static std::vector<flecs::entity_t (*)(flecs::world&)> v;
            return v;
        }
        inline void ownFlecsType(flecs::entity_t (*find)(flecs::world&))
        {
            auto& v = ownedFlecsTypes();
            if (std::find(v.begin(), v.end(), find) == v.end())
                v.push_back(find);
        }

        // Once per module and type: a member skipped because the host has not
        // described a std type to flecs.
        inline void missingStdType(const char* type, const char* member, const char* fix)
        {
            static std::set<std::string> told;
            if (told.insert(type).second)
                warn(std::string(type) + " is not described to flecs, so members like " + member
                     + " are left out there (and by save_world). Call reflect::" + fix + "(world) in the host.");
        }
#endif
    } // namespace detail

#if REFLECT_WITH_RTTR

    // ── what the generated RTTR registrations call ───────────────────────────────
    //
    // Deliberately not inlined. A property is one call with a few arguments then,
    // where RTTR's own chain expands to some hundred instructions per property: a
    // component of 400 fields compiles several times faster.

    template <class V>
    REFLECT_NOINLINE rttr::detail::metadata meta(hint::Key key, V value)
    {
        return rttr::metadata(key, std::move(value));
    }
    // Text is copied: a pointer would dangle once the module is unloaded.
    REFLECT_NOINLINE inline rttr::detail::metadata meta(hint::Key key, const char* value)
    {
        return rttr::metadata(key, std::string(value));
    }
    template <class V>
    REFLECT_NOINLINE rttr::detail::metadata meta(const char* key, V value)
    {
        return rttr::metadata(std::string(key), std::move(value));
    }
    REFLECT_NOINLINE inline rttr::detail::metadata meta(const char* key, const char* value)
    {
        return rttr::metadata(std::string(key), std::string(value));
    }

    template <class Get, class Set>
    struct Accessor
    {
        Get get;
        Set set;
    };
    template <class Get, class Set>
    Accessor<Get, Set> accessor(Get get, Set set)
    {
        return { get, set };
    }

    namespace detail
    {
        // Something readable instead of RTTR's own errors about a deleted function.
        template <class Member>
        constexpr bool rttrCanHold()
        {
            if constexpr (std::is_member_object_pointer_v<Member>)
                return std::is_copy_constructible_v<std::remove_all_extents_t<
                    std::remove_reference_t<decltype(std::declval<memberClass<Member>&>().*std::declval<Member>())>>>;
            else
                return true;
        }
    } // namespace detail

    // (RTTR takes metadata only as rvalues.)
    template <class Class, class Member, class... Meta>
    REFLECT_NOINLINE void property(Class& c, const char* name, Member member, Meta... meta)
    {
        static_assert(detail::rttrCanHold<Member>(),
                      "reflect: RTTR cannot hold a member whose type cannot be copied; put NOPROP on it");
        if constexpr (sizeof...(Meta) == 0)
            c.property(name, member);
        else
            c.property(name, member)(std::move(meta)...);
    }
    template <class Class, class Get, class Set, class... Meta>
    REFLECT_NOINLINE void property(Class& c, const char* name, Accessor<Get, Set> a, Meta... meta)
    {
        if constexpr (sizeof...(Meta) == 0)
            c.property(name, a.get, a.set);
        else
            c.property(name, a.get, a.set)(std::move(meta)...);
    }
    template <class Class, class Get, class... Meta>
    REFLECT_NOINLINE void property_readonly(Class& c, const char* name, Get get, Meta... meta)
    {
        if constexpr (sizeof...(Meta) == 0)
            c.property_readonly(name, get);
        else
            c.property_readonly(name, get)(std::move(meta)...);
    }

    template <class T>
    rttr::type type_of()
    {
        return rttr::type::get<T>();
    }

    // What an annotation says about a property, method, type or enumeration, by the
    // name of its key: metadata(property, "label"), metadata(property, "validator").
    // An invalid variant if it says nothing.
    template <class Item>
    rttr::variant metadata(const Item& item, std::string_view key)
    {
        if (const hint::Key known = hint::find(key))
            return item.get_metadata(known);
        return item.get_metadata(std::string(key));
    }

    // RTTR, too, gives a type to the first module that asks for it, and frees it when that
    // module is unloaded, under everybody else's feet. From the host, before any plugin:
    // own_types<std::map<std::string, float>, std::array<float, 3>>();
    template <class... T>
    void own_types()
    {
        ((void)rttr::type::get<T>(), ...);
    }

    // The types this module registers, in RTTR's terms: for a plugin that tells its host
    // what it brings, such as its settings.
    inline std::vector<rttr::type> types()
    {
        std::vector<rttr::type> out;
        for (TypeEntry* e = detail::head(); e; e = e->next)
        {
            if (e->type)
            {
                out.push_back(e->type());
            }
        }
        return out;
    }

    namespace detail
    {
        inline bool inRttrAlready(const rttr::type& t)
        {
            if (t.is_enumeration())
                return t.get_enumeration().is_valid();
            for (const rttr::property& p : t.get_properties())
                if (p.get_declaring_type() == t)
                    return true;
            return false;
        }
    } // namespace detail

    // RTTR + rpe bridges for every type of this module. Safe to call again: RTTR is
    // registered once per load (FreeLibrary undoes it), bridges are idempotent.
    inline void register_types()
    {
        const bool doRttr = !detail::rttrDone();
        detail::rttrDone() = true;
        for (TypeEntry* e = detail::head(); e; e = e->next)
        {
            if (doRttr && e->rttr)
            {
                // RTTR keeps the first of two registrations, without a word.
                if (e->type && detail::inRttrAlready(e->type()))
                {
                    detail::warn(std::string(e->name) + " is already registered with RTTR, by an RTTR_REGISTRATION or "
                                 "another module. What that says counts, and the annotations don't: remove it.");
                }
                e->rttr();
            }
            if (e->bridge)
            {
                e->bridge();
            }
        }
    }

    // Remove this module's types from the property editor. Call BEFORE unloading
    // (and let the GUI/mirror drop cached values) — the editor must not call into
    // the module after it is gone.
    inline void unregister_types()
    {
        for (TypeEntry* e = detail::head(); e; e = e->next)
        {
            if (e->unbridge)
            {
                e->unbridge();
            }
        }
    }

#endif // REFLECT_WITH_RTTR

    inline std::size_t type_count()
    {
        std::size_t n = 0;
        for (TypeEntry* e = detail::head(); e; e = e->next)
        {
            ++n;
        }
        return n;
    }

#if REFLECT_WITH_FLECS

    // Register T with flecs (optionally under an explicit C++-style path such as
    // "render::Stats"). For an inspectable component (`bind`), also point the rpe
    // alias at the path flecs actually uses, so the editor resolves it exactly.
    template <class T>
    flecs::component<T> flecs_register(flecs::world& w, const char* name, bool bind)
    {
        flecs::component<T> c = name ? w.component<T>(name) : w.component<T>();
#if REFLECT_WITH_RPE
        if constexpr (!std::is_empty_v<T> && !std::is_enum_v<T>)
        {
            if (bind)
            {
                rpe::bindComponent<T>(c);
            }
        }
#else
        (void)bind;
#endif
        return c;
    }

    // The component entity flecs has for T in `w`, or 0. Looked up by the C++
    // symbol, so it also finds a type that ANOTHER module registered (the per-module
    // flecs::_::type<T> id cache would not).
    template <class T>
    flecs::entity_t flecs_find(flecs::world& w)
    {
        char* symbol = ecs_cpp_get_symbol_name(nullptr, flecs::_::type_name<T>(), 0); // "game.Light"
        const flecs::entity_t id = ecs_lookup_symbol(w.c_ptr(), symbol, false, false);
        ecs_os_free(symbol);
        return id;
    }

    // True once T's members are described to flecs (meta). Generated `flecsReady`
    // checks use it so a struct is described only after the structs it embeds.
    template <class T>
    bool flecs_has_members(flecs::world& w)
    {
#ifdef FLECS_META
        const flecs::entity_t id = flecs_find<T>(w);
        return id != 0 && ecs_has_id(w.c_ptr(), id, ecs_id(EcsStruct));
#else
        (void)w;
        return true;
#endif
    }

    // True when T's flecs meta (members) has not been described yet — so a second
    // register_world() call does not add the members twice.
    inline bool flecs_needs_members(flecs::entity c)
    {
#ifdef FLECS_META
        return !c.has<flecs::Struct>();
#else
        (void)c;
        return false;
#endif
    }

#ifdef FLECS_META
    namespace detail
    {
        template <class T, class = void>
        struct HasToStdString : std::false_type
        {
        };
        template <class T>
        struct HasToStdString<T, std::void_t<decltype(std::declval<const T&>().toStdString())>> : std::true_type
        {
        };
    } // namespace detail

    // min and max of a member. min == max: none, as in flecs.
    struct Range
    {
        double min = 0, max = 0;
    };
    template <class Min, class Max>
    Range range(const Min& min, const Max& max)
    {
        if constexpr (std::is_convertible_v<Min, double> && std::is_convertible_v<Max, double>)
            return { static_cast<double>(min), static_cast<double>(max) };
        else
            return {}; // dates and the like: flecs has ranges of numbers only
    }

    // units = kForce, whatever kind of text that is; none if it is no text.
    template <class T>
    std::string text(const T& value)
    {
        if constexpr (std::is_constructible_v<std::string, const T&>)
            return std::string(value);
        else if constexpr (detail::HasToStdString<T>::value) // QString
            return value.toStdString();
        else
            return {};
    }

    // The unit with this symbol: one the world has (flecs::units), else a new one.
    inline flecs::entity_t flecs_unit(flecs::world& w, const std::string& symbol)
    {
        for (const flecs::entity_t e : detail::entitiesWith(w.c_ptr(), ecs_id(EcsUnit)))
        {
            const auto* unit = static_cast<const EcsUnit*>(ecs_get_id(w.c_ptr(), e, ecs_id(EcsUnit)));
            if (unit && unit->symbol && symbol == unit->symbol)
                return e;
        }
        ecs_entity_desc_t entity = {};
        entity.parent = w.entity("reflect::units").id();
        entity.name = symbol.c_str();
        entity.sep = ""; // "kg.m/s" is a name, not a path
        ecs_unit_desc_t unit = {};
        unit.entity = ecs_entity_init(w.c_ptr(), &entity);
        unit.symbol = symbol.c_str();
        return ecs_unit_init(w.c_ptr(), &unit);
    }

    // Describe one data member of T to flecs. flecs 4.2 swapped the pointer-to-
    // member overload (4.1: member(name, &T::m), 4.2: member(&T::m, name)), so this
    // goes through member(type id, unit, name, count, offset), which both have. The
    // offset is taken on uninitialised storage, not on a null pointer.
    template <class T, class M, class C>
    void flecs_member(flecs::component<T>& c, const char* name, M C::*ptr, Range range = {}, const std::string& unit = {})
    {
        static_assert(std::is_base_of<C, T>::value, "a member of T or of one of its bases");
        using Real = std::remove_all_extents_t<M>; // to flecs, double m[3][3] is nine in a row
        alignas(T) unsigned char storage[sizeof(T)];
        T* obj = reinterpret_cast<T*>(storage);
        const auto offset = static_cast<size_t>(reinterpret_cast<const unsigned char*>(&(obj->*ptr)) - storage);
        flecs::world w = c.world();
        const flecs::entity_t type = flecs::_::type<Real>::id(w.c_ptr()), unitId = unit.empty() ? 0 : flecs_unit(w, unit);
        c.member(type, unitId, name, static_cast<int32_t>(std::is_array_v<M> ? sizeof(M) / sizeof(Real) : 0), offset);
        if constexpr (std::is_arithmetic_v<Real> && !std::is_same_v<Real, bool>)
            if (range.min < range.max)
                c.range(range.min, range.max);
    }
#endif

#ifdef FLECS_META

    // T is known to flecs with a description (meta struct, enum, opaque, ...).
    template <class T>
    bool flecs_has_type(flecs::world& w)
    {
        const flecs::entity_t id = flecs_find<T>(w);
        return id != 0 && ecs_has_id(w.c_ptr(), id, ecs_id(EcsType));
    }

    namespace detail
    {
        template <class V, class = void>
        struct HasResize : std::false_type
        {
        };
        template <class V>
        struct HasResize<V, std::void_t<decltype(std::declval<V&>().resize(1))>> : std::true_type
        {
        };

        template <class V>
        void resizeTo(V& v, size_t n)
        {
            if constexpr (HasResize<V>::value)
                v.resize(static_cast<decltype(v.size())>(n));
            else // Qt 5's QList
            {
                while (static_cast<size_t>(v.size()) > n)
                    v.pop_back();
                while (static_cast<size_t>(v.size()) < n)
                    v.push_back(typename V::value_type());
            }
        }

        // flecs opaque support for std::vector<E> and containers like it, such as
        // QVector (as in flecs' ser_std_vector).
        template <class V>
        flecs::opaque<V, typename V::value_type> vectorSupport(flecs::world& w)
        {
            using E = typename V::value_type;
            return flecs::opaque<V, E>()
                .as_type(w.vector<E>())
                .serialize([](const flecs::serializer* s, const V* data) {
                    for (const auto& el : *data)
                        s->value(el);
                    return 0;
                })
                .count([](const V* data) { return static_cast<size_t>(data->size()); })
                .resize([](V* data, size_t size) { resizeTo(*data, size); })
                .ensure_element([](V* data, size_t i) {
                    if (static_cast<size_t>(data->size()) <= i)
                        resizeTo(*data, i + 1);
                    return &(*data)[static_cast<decltype(data->size())>(i)];
                });
        }
    } // namespace detail

    // ── std types in flecs meta ───────────────────────────────────────────────────
    //
    // flecs describes std::string / std::vector through "opaque" callbacks, and a
    // component's ctor/dtor/move hooks are code too — all of it lives in whichever
    // module registers the type first. Shared std types must therefore be
    // registered by a module that never unloads: call register_std_types() from
    // the HOST, before loading plugins. Generated plugin code only USES them (a
    // member whose std type the host has not registered is left out of flecs meta
    // with a warning, never registered with the plugin's code).
    //
    // They are found by a name chosen here ("reflect::std::vector<i32>"), not by
    // flecs' C++ type name: compilers spell the same instantiation differently in
    // different modules (GCC: "std::vector<int>" here, "std::vector<int,
    // std::allocator<int> >" there), so a plugin would not find the host's type
    // and flecs would register a second one with the plugin's hooks.

    namespace detail
    {
        template <class E>
        std::string stdElemName()
        {
            if constexpr (std::is_same_v<E, std::string>)
                return "string";
            else if constexpr (std::is_floating_point_v<E>)
                return sizeof(E) == 4 ? "f32" : "f64";
            else
            {
                static_assert(std::is_integral_v<E> && !std::is_same_v<E, bool>,
                              "shared std::vector elements: integers, floating point, std::string");
                return (std::is_signed_v<E> ? "i" : "u") + std::to_string(sizeof(E) * 8);
            }
        }

        template <class T>
        struct StdName;
        template <>
        struct StdName<std::string>
        {
            static std::string get() { return "reflect::std::string"; }
        };
        template <class E>
        struct StdName<std::vector<E>>
        {
            static std::string get() { return "reflect::std::vector<" + stdElemName<E>() + ">"; }
        };
    } // namespace detail

    namespace detail
    {
        // "reflect::std::vector<i32>" → (reflect::std::type_of, <the component>):
        // a marker entity per shared std type, so a module finds the host's type
        // by a stable name whatever name flecs gave the component itself (the
        // host may have registered it earlier, under its own spelling).
        inline flecs::entity_t stdTypeOf(flecs::world& w)
        {
            return w.entity("reflect::std::type_of").id();
        }

        template <class T>
        void markStdType(flecs::world& w, flecs::entity_t component)
        {
            w.entity(StdName<T>::get().c_str()).add(stdTypeOf(w), component);
        }

        template <class T>
        flecs::entity_t findStdType(flecs::world& w)
        {
            const flecs::entity_t marker =
                ecs_lookup_path_w_sep(w.c_ptr(), 0, StdName<T>::get().c_str(), "::", "::", false);
            const flecs::entity_t rel = ecs_lookup_path_w_sep(w.c_ptr(), 0, "reflect::std::type_of", "::", "::", false);
            if (marker == 0 || rel == 0)
                return 0;
            const flecs::entity_t id = ecs_get_target(w.c_ptr(), marker, rel, 0);
            return (id != 0 && ecs_is_alive(w.c_ptr(), id) && ecs_has_id(w.c_ptr(), id, ecs_id(EcsType))) ? id : 0;
        }
    } // namespace detail

    namespace detail
    {
        template <class V>
        void registerSharedVector(flecs::world& w)
        {
#if REFLECT_WITH_RTTR
            own_types<V>();
#endif
            if (findStdType<V>(w))
                return;
            flecs::component<V> c = w.component<V>();
            if (!c.has(ecs_id(EcsType)))
                c.opaque(vectorSupport<V>);
            markStdType<V>(w, c.id());
        }
    } // namespace detail

    // One of register_std_types() alone (E: an integer type, float, double, std::string).
    template <class E>
    void register_std_vector(flecs::world& w)
    {
        detail::registerSharedVector<std::vector<E>>(w);
    }

    inline void register_std_types(flecs::world& w)
    {
        if (!detail::findStdType<std::string>(w))
        {
            flecs::component<std::string> c = w.component<std::string>();
            if (!c.has(ecs_id(EcsType)))
            {
                c.opaque(flecs::String)
                    .serialize([](const flecs::serializer* s, const std::string* data) {
                        const char* str = data->c_str();
                        return s->value(flecs::String, &str);
                    })
                    .assign_string([](std::string* data, const char* value) { *data = value ? value : ""; });
            }
            detail::markStdType<std::string>(w, c.id());
        }
        register_std_vector<std::int8_t>(w);
        register_std_vector<std::int16_t>(w);
        register_std_vector<std::int32_t>(w);
        register_std_vector<std::int64_t>(w);
        register_std_vector<std::uint8_t>(w);
        register_std_vector<std::uint16_t>(w);
        register_std_vector<std::uint32_t>(w);
        register_std_vector<std::uint64_t>(w);
        register_std_vector<float>(w);
        register_std_vector<double>(w);
        register_std_vector<std::string>(w);
    }

    // Use the host's flecs type for a shared std type T in THIS module: found by
    // its stable name and bound to this module's flecs type cache, so member<T>()
    // refers to it instead of registering T again (with this module's hooks).
    // False if the host has not registered it.
    template <class T>
    bool flecs_use_std(flecs::world& w)
    {
        const flecs::entity_t id = detail::findStdType<T>(w);
        if (id == 0)
            return false;
        flecs_component_ids_set(w.c_ptr(), flecs::_::type<T>::index(), id);
        return true;
    }

    // V, a std::vector (or QVector) of one of this module's types: registered (and
    // owned) by the module if nobody has yet, so unregister_world() removes it with
    // the components. False if the element itself is not described to flecs.
    template <class V>
    bool flecs_ensure_vector(flecs::world& w)
    {
        if (flecs_has_type<V>(w))
            return true;
        if (!flecs_has_type<typename V::value_type>(w))
            return false;
        w.component<V>().opaque(detail::vectorSupport<V>);
        detail::ownFlecsType(&flecs_find<V>);
        return true;
    }

#endif // FLECS_META

    // Register every flecs component of this module in `w` (sim thread).
    // Structs embedding other meta structs wait until those are described; a
    // dependency that never shows up (e.g. its module is not loaded) cannot block
    // the rest — those entries are registered last, without it.
    inline void register_world(flecs::world& w)
    {
        std::vector<TypeEntry*> pending;
        for (TypeEntry* e = detail::head(); e; e = e->next)
        {
            if (e->flecs)
            {
                pending.push_back(e);
            }
        }
        while (!pending.empty())
        {
            bool progressed = false;
            for (auto it = pending.begin(); it != pending.end();)
            {
                if (!(*it)->flecsReady || (*it)->flecsReady(w))
                {
                    (*it)->flecs(w);
                    it = pending.erase(it);
                    progressed = true;
                }
                else
                {
                    ++it;
                }
            }
            if (!progressed)
            {
                for (TypeEntry* e : pending)
                {
                    e->flecs(w);
                }
                break;
            }
        }
    }

    // Takes everything of this module out of the world, so that it can be unloaded:
    //   * its systems and observers;
    //   * its reflected types, with every value of them. The entities stay;
    //   * every other component type that it was the first to use, reflected or not. (A
    //     type that others use, too, must be registered by the host, before any plugin.);
    //   * hooks (on_set, ...) that it put on a component of another module.
    //
    // True: the world holds nothing of the module any more. False: nothing was changed,
    // and the module must stay loaded, because
    //   * the world is running (this was called from a system or an observer) and would
    //     only remove things later. Call it between two progress();
    //   * a system, an observer or a query of someone else uses one of the types, or a
    //     struct has a member of it. Take that away first; plugins that build on each
    //     other are unloaded in reverse.
    // `notes` says which, and what was removed besides the first two points; without it,
    // the reason for a false goes to the log.
    [[nodiscard]] inline bool unregister_world(flecs::world& world, std::vector<std::string>* notes = nullptr)
    {
        ecs_world_t* w = world.c_ptr();
        const auto named = [&](flecs::entity_t e) { return "'" + detail::pathOf(w, e) + "'"; };
        const auto note = [&](const std::string& text) {
            if (notes)
                notes->push_back(text);
        };
        const auto refuse = [&](const std::string& why) {
            if (notes)
                notes->push_back(why);
            else
                detail::warn(why + "; nothing is removed");
        };
        if (!detail::changesAtOnce(w))
        {
            refuse("unregister_world() was called while the world is running");
            return false;
        }

        // What there is of it.
        std::vector<flecs::entity_t> types; // in the order they were registered
        const auto add = [&](flecs::entity_t id) {
            if (id != 0 && ecs_is_alive(w, id) && !detail::among(types, id))
                types.push_back(id);
        };
        for (const auto find : detail::ownedFlecsTypes())
            add(find(world));
        for (TypeEntry* e = detail::head(); e; e = e->next)
            if (e->flecsId)
                add(e->flecsId(world));
        const std::vector<flecs::entity_t> reflected = types;
        const std::vector<flecs::entity_t> components = detail::entitiesWith(w, ecs_id(EcsComponent));
        std::vector<flecs::entity_t> hooked, runners;
        const bool look = !detail::holdsFlecs(w);
        if (look)
            for (const flecs::entity_t id : components)
            {
                const ecs_type_hooks_t* hooks = ecs_get_hooks_id(w, id);
                if (detail::livesHere(w, id, hooks))
                    add(id);
                else if (hooks && !detail::among(types, id) && detail::pointsHere(*hooks))
                    hooked.push_back(id);
            }

        // Is it free to go?
        bool free = true;
        for (const detail::Runner& r : detail::runners(w))
        {
            const flecs::entity_t used = detail::firstUsed(r.query, types);
            if (look && r.here)
                runners.push_back(r.id);
            else if (used && !detail::among(types, ecs_get_parent(w, r.id))) // (flecs puts some of its own below a type)
            {
                refuse(std::string(r.kind) + " " + named(r.id) + " still uses " + named(used)
                       + " of the module to be unloaded: destruct() it first");
                free = false;
            }
        }
        for (const flecs::entity_t id : components)
            if (!detail::among(types, id))
                if (const flecs::entity_t member = detail::firstMember(w, id, types))
                {
                    refuse(named(id) + " still has a member of " + named(member) + " of the module to be unloaded");
                    free = false;
                }
        if (!free)
            return false;

        for (const flecs::entity_t id : runners)
            if (ecs_is_alive(w, id))
                ecs_delete(w, id);
        for (const flecs::entity_t id : hooked)
        {
            note("the hook that this module put on " + named(id) + " is taken off");
            detail::dropHooks(*ecs_get_hooks_id(w, id));
        }
        for (const flecs::entity_t id : types)
            if (!detail::among(reflected, id))
                note(named(id) + " is removed, too: not reflected, but this module was the first to use it");
        // Backwards: structs before the types they embed. A flecs module last, as whatever
        // was registered inside of it goes with it.
        std::stable_partition(types.begin(), types.end(), [&](flecs::entity_t id) { return ecs_has_id(w, id, EcsModule); });
        for (auto id = types.rbegin(); id != types.rend(); ++id)
        {
            if (!ecs_is_alive(w, *id))
                continue; // it was inside of one that is gone
            ecs_remove_all(w, *id);
            ecs_remove_all(w, ecs_pair(*id, EcsWildcard));
            ecs_remove_id(w, *id, ecs_pair(EcsOnDelete, EcsWildcard)); // (OnDelete, Panic) is not meant for this
            ecs_delete(w, *id);
        }
        return true;
    }

#if defined(FLECS_META) && defined(FLECS_JSON)

    // ── hot reload: keep component data across unload / reload ─────────────────
    //
    // save_world() writes every value of this module's components (and which
    // entities carry its tags) to a string, keyed by component symbol, entity id
    // and MEMBER NAME (flecs meta JSON). The host keeps the string while the module
    // is unloaded — it holds no pointer into the module. After the new build is
    // loaded and registered, load_world() puts the values back:
    //   * members that still exist get their old value (by name, converted if the
    //     type changed compatibly, e.g. int → float),
    //   * new members keep their default, removed members are ignored,
    //   * a component that no longer exists, or an entity deleted meanwhile, is
    //     skipped and reported.
    // Only components flecs can describe (meta) are saved; the others are reported
    // in `notSaved`. Run both on the sim thread, outside world.progress().

    namespace detail
    {
        // Split a JSON object's top-level members: {"a":1,"b":{"x":2}} →
        // ("a","1"), ("b","{\"x\":2}"). False if `json` is not an object.
        inline bool splitJsonObject(const std::string& json, std::vector<std::pair<std::string, std::string>>& out)
        {
            size_t i = json.find('{');
            if (i == std::string::npos)
                return false;
            ++i;
            while (i < json.size())
            {
                while (i < json.size() && (json[i] == ' ' || json[i] == ',' || json[i] == '\n' || json[i] == '\t'))
                    ++i;
                if (i >= json.size() || json[i] == '}')
                    return true;
                if (json[i] != '"')
                    return false;
                const size_t keyEnd = json.find('"', i + 1);
                if (keyEnd == std::string::npos)
                    return false;
                std::string key = json.substr(i + 1, keyEnd - i - 1);
                i = json.find(':', keyEnd);
                if (i == std::string::npos)
                    return false;
                const size_t valueStart = ++i;
                int depth = 0;
                bool inString = false;
                for (; i < json.size(); ++i)
                {
                    const char c = json[i];
                    if (inString)
                    {
                        if (c == '\\')
                            ++i;
                        else if (c == '"')
                            inString = false;
                        continue;
                    }
                    if (c == '"')
                        inString = true;
                    else if (c == '{' || c == '[')
                        ++depth;
                    else if (c == '}' || c == ']')
                    {
                        if (depth == 0)
                            break; // the object's own closing brace
                        --depth;
                    }
                    else if (c == ',' && depth == 0)
                        break;
                }
                out.emplace_back(std::move(key), json.substr(valueStart, i - valueStart));
            }
            return false;
        }
    } // namespace detail

    inline std::string save_world(flecs::world& w, std::vector<std::string>* notSaved = nullptr)
    {
        ecs_world_t* world = w.c_ptr();
        std::string out = "reflect-snapshot 1\n";
        for (TypeEntry* e = detail::head(); e; e = e->next)
        {
            if (!e->flecsId)
                continue;
            const flecs::entity_t id = e->flecsId(w);
            if (id == 0 || !ecs_is_alive(world, id))
                continue;
            const char* symbol = ecs_get_symbol(world, id);
            if (!symbol)
                continue;
            const ecs_type_info_t* ti = ecs_get_type_info(world, id);
            const bool tag = !ti || ti->size == 0;
            if (!tag && !ecs_has_id(world, id, ecs_id(EcsType)))
            {
                if (notSaved)
                    notSaved->push_back(std::string(e->name) + ": flecs has no description (meta) for it");
                continue;
            }
            out += "C\t";
            out += symbol;
            out += tag ? "\ttag\n" : "\n";
            ecs_iter_t it = ecs_each_id(world, id);
            while (ecs_each_next(&it))
            {
                for (int32_t i = 0; i < it.count; ++i)
                {
                    out += "E\t" + std::to_string(static_cast<unsigned long long>(it.entities[i]));
                    if (!tag)
                    {
                        // Per entity, not as an array: a Sparse component is not one.
                        char* json = ecs_ptr_to_json(world, id, ecs_get_id(world, it.entities[i], id));
                        out += '\t';
                        if (json)
                        {
                            // flecs escapes control characters in strings, so a value
                            // never spans lines; strip any raw one defensively.
                            for (const char* c = json; *c; ++c)
                                out += (*c == '\n' || *c == '\r') ? ' ' : *c;
                            ecs_os_free(json);
                        }
                    }
                    out += '\n';
                }
            }
        }
        return out;
    }

    // Returns how many component values / tags were restored.
    inline std::size_t load_world(flecs::world& w, const std::string& snapshot,
                                  std::vector<std::string>* problems = nullptr)
    {
        ecs_world_t* world = w.c_ptr();
        auto report = [&](std::string msg) {
            if (problems)
                problems->push_back(std::move(msg));
        };
        if (snapshot.rfind("reflect-snapshot 1\n", 0) != 0)
        {
            report("not a reflect snapshot (or an unknown version)");
            return 0;
        }
        std::size_t restored = 0;
        flecs::entity_t comp = 0;
        bool tag = false;
        size_t size = 0;
        std::string compName;
        size_t pos = snapshot.find('\n') + 1;
        while (pos < snapshot.size())
        {
            size_t end = snapshot.find('\n', pos);
            if (end == std::string::npos)
                end = snapshot.size();
            const std::string line = snapshot.substr(pos, end - pos);
            pos = end + 1;
            if (line.rfind("C\t", 0) == 0)
            {
                const size_t tab = line.find('\t', 2);
                compName = line.substr(2, tab == std::string::npos ? std::string::npos : tab - 2);
                comp = ecs_lookup_symbol(world, compName.c_str(), false, false);
                tag = tab != std::string::npos;
                if (comp == 0)
                {
                    report(compName + ": component no longer exists; its values are dropped");
                    continue;
                }
                const ecs_type_info_t* ti = ecs_get_type_info(world, comp);
                size = ti ? static_cast<size_t>(ti->size) : 0;
                if (!tag && size == 0)
                {
                    report(compName + ": is a tag now; restoring presence only");
                    tag = true;
                }
                continue;
            }
            if (line.rfind("E\t", 0) != 0 || comp == 0)
                continue;
            const size_t tab = line.find('\t', 2);
            const flecs::entity_t entity = std::strtoull(line.c_str() + 2, nullptr, 10);
            if (!ecs_is_alive(world, entity))
            {
                report(compName + ": entity " + std::to_string(static_cast<unsigned long long>(entity))
                       + " no longer exists");
                continue;
            }
            if (tag)
            {
                ecs_add_id(world, entity, comp);
                ++restored;
                continue;
            }
            if (tab == std::string::npos)
                continue;
            const std::string json = line.substr(tab + 1);
            void* ptr = ecs_ensure_id(world, entity, comp, size);
            if (!ptr)
                continue;
            if (!ecs_ptr_from_json(world, comp, ptr, json.c_str(), nullptr))
            {
                // A member whose type changed incompatibly fails the whole object:
                // restore member by member and keep every one that still fits.
                std::vector<std::pair<std::string, std::string>> members;
                detail::splitJsonObject(json, members);
                for (const auto& [name, value] : members)
                {
                    const std::string one = "{\"" + name + "\":" + value + "}";
                    if (!ecs_ptr_from_json(world, comp, ptr, one.c_str(), nullptr))
                        report(compName + "." + name + " on entity "
                               + std::to_string(static_cast<unsigned long long>(entity))
                               + ": old value does not fit the new type; default kept");
                }
            }
            ecs_modified_id(world, entity, comp);
            ++restored;
        }
        return restored;
    }

#endif // FLECS_META && FLECS_JSON

#endif // REFLECT_WITH_FLECS

} // namespace reflect

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility pop
#endif
