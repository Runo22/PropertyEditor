#pragma once

#include "rpe/core/rttr_prelude.h"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace rpe
{

    namespace detail
    {
        template <class T>
        constexpr std::string_view prettyTypeSignature()
        {
#if defined(_MSC_VER)
            return __FUNCSIG__;
#else
            return __PRETTY_FUNCTION__;
#endif
        }

        // Pull the fully-qualified C++ name of T out of the compiler's function
        // signature ("game::Stats"). This is the type's REAL namespaced identity —
        // unlike rttr::type::get_name(), which is whatever string the RTTR
        // registration passed and may be namespace-stripped (or even identical for
        // two different types, which is precisely when name-based lookup breaks).
        inline std::string extractTypeName(std::string_view sig)
        {
            if (const auto eq = sig.find("T = "); eq != std::string_view::npos)
            {
                // GCC/Clang: "... [with T = game::Stats; ...]" / "... [T = game::Stats]"
                const auto start = eq + 4;
                auto end = sig.find_first_of(";]", start);
                if (end == std::string_view::npos)
                {
                    end = sig.size();
                }
                sig = sig.substr(start, end - start);
            }
            else
            {
                // MSVC: "...prettyTypeSignature<struct game::Stats>(void)"
                const auto lt = sig.find('<');
                const auto gt = sig.rfind('>');
                if (lt == std::string_view::npos || gt == std::string_view::npos || gt <= lt)
                {
                    return {};
                }
                sig = sig.substr(lt + 1, gt - lt - 1);
            }
            for (std::string_view kw : { std::string_view("struct "), std::string_view("class "),
                                         std::string_view("enum "), std::string_view("union ") })
            {
                if (sig.size() > kw.size() && sig.substr(0, kw.size()) == kw)
                {
                    sig.remove_prefix(kw.size());
                    break;
                }
            }
            while (!sig.empty() && sig.front() == ' ')
            {
                sig.remove_prefix(1);
            }
            while (!sig.empty() && sig.back() == ' ')
            {
                sig.remove_suffix(1);
            }
            return std::string(sig);
        }

        template <class T>
        inline std::string cppTypeName()
        {
            return extractTypeName(prettyTypeSignature<T>());
        }

        // Last scope segment of a qualified name ("a::b::Leaf" / "a.b.Leaf" → "Leaf").
        inline std::string leafOf(const std::string& s)
        {
            const auto dc = s.rfind("::");
            const auto dot = s.rfind('.');
            size_t pos = std::string::npos;
            size_t skip = 0;
            if (dc != std::string::npos)
            {
                pos = dc;
                skip = 2;
            }
            if (dot != std::string::npos && (pos == std::string::npos || dot > pos))
            {
                pos = dot;
                skip = 1;
            }
            return pos == std::string::npos ? s : s.substr(pos + skip);
        }

        // Complete an alias that was given as a NAMESPACE rather than a full name.
        // A trailing scope separator is the tell: registerType<T>("render::") reads as
        // "put T under render", so it means "render::<T's own leaf name>". Without
        // this, such a string is registered verbatim and can never match any component
        // path — the alias silently does nothing. A full name is passed through.
        template <class T>
        inline std::string qualifyAlias(std::string_view alias)
        {
            std::string a(alias);
            const bool isNamespacePrefix =
                (a.size() >= 2 && a.compare(a.size() - 2, 2, "::") == 0) || (!a.empty() && a.back() == '.');
            return isNamespacePrefix ? a + leafOf(cppTypeName<T>()) : a;
        }
    } // namespace detail

    // ─────────────────────────────────────────────────────────────────────────────
    //  TypeBridge — process-global registry that, for an rttr::type, knows how to:
    //    • wrap a raw `void*` as an rttr::variant holding a correctly-typed `T*`
    //      (so it behaves as an instance of T for get/set), and
    //    • clone the pointee into a self-contained value variant (deep copy, used
    //      by the threading mirror to snapshot a component without touching it on
    //      the GUI thread).
    //
    //  Why a registry exists: RTTR has no public "make an instance from
    //  (type, void*)" API, and no way to copy a runtime-typed object from a void*.
    //  Both need the compile-time `T`, captured by a one-line registration:
    //
    //      rpe::TypeBridge::registerType<TransformComponent>();
    //      rpe::TypeBridge::registerTypes<A, B, C>();
    //      RPE_REGISTER_COMPONENT(TransformComponent);   // equivalent macro
    //
    //  ── Plugin notes ────────────────────────────────────────────────────────────
    //  • The registry is a single process-global, independent of any widget. Put
    //    the registration call next to your RTTR registration (same translation
    //    unit, where T is complete), so the two share one lifetime.
    //  • registerType is idempotent — re-registering a type just overwrites its
    //    entry, so plugin add/remove/add cycles are harmless.
    //  • Unloading a plugin: call unregisterType for each of its types FIRST. RTTR
    //    unregisters and frees a module's types when the module unloads, so rpe
    //    must have let go of them by then — unregisterType is that release point
    //    (see rpe/core/TypeRelease.h). It does not touch RTTR's own registration.
    //  • SINGLE-REGISTRY REQUIREMENT: build rpe_core as a SHARED library so the host
    //    and every plugin link the same registry instance. With a static rpe_core
    //    linked separately into each module, each gets its own copy and the browser
    //    won't see types a plugin registered.
    //
    //  ── Plugin-unload safety ────────────────────────────────────────────────────
    //  The wrap/clone hooks are stored as PLAIN FUNCTION POINTERS, not std::function.
    //  A captureless lambda is just a function pointer, and a function pointer is a
    //  POD: destroying a registry entry (at process exit, or unregisterType) never
    //  calls back into the module that registered it. So even if a plugin DLL is
    //  unloaded while its entries are still in the registry, tearing the registry
    //  down is safe (no "exception on destruction"). The one rule that remains: do
    //  not CALL a hook (wrap/clone, i.e. inspect a component) after its plugin has
    //  unloaded — the code it points at is gone. Call unregisterType() in the
    //  plugin's unload path: it also releases everything rpe holds of the type.
    //
    //  ── Plugin-unload rules: who OWNS an rttr::type ─────────────────────────────
    //  RTTR keeps one registration_manager PER MODULE (DLL / .so) — a function-local
    //  static that owns every type_data, property and method the module registered
    //  FIRST. An rttr::type is only a pointer to that type_data, and type::get<T>()
    //  caches it in another per-module static. When a module is really unloaded, its
    //  registration_manager destructor unregisters AND FREES all of that, including
    //  types other modules still use. Every rttr::type copy held elsewhere (another
    //  plugin's type::get<T>() cache, the host's) then dangles, and the next
    //  is_wrapper()/get_name()/get_properties() reads freed memory: an access
    //  violation (no C++ exception, try/catch won't help). Which module owns a
    //  shared type depends on LOAD ORDER, so the crash comes and goes.
    //
    //   1. A component used by more than one module is owned by a module that never
    //      unloads: the host, or a common components library loaded before any
    //      plugin. Its RTTR_REGISTRATION and registerType<T>() live THERE; plugins
    //      only use the type and don't register it themselves. (rpe_core owns the
    //      common types it names itself — QString, QColor, std::string, … — at load.)
    //   2. Simplest: don't really unload a plugin that registers RTTR types. Pin it
    //      (QLibrary/QPluginLoader::setLoadHints(QLibrary::PreventUnloadHint),
    //      GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_PIN, ...), RTLD_NODELETE). It
    //      can still be "removed" — stop its systems, unregisterType its types — while
    //      its code and RTTR data stay mapped.
    //   3. If a plugin IS unloaded, BEFORE FreeLibrary / dlclose:
    //        a. remove its components from the world (their hooks are its code);
    //        b. unregisterType() every type it bridged, from an explicit shutdown
    //           function — not from a global/static destructor: those run during
    //           the unload itself, in an order you don't control relative to RTTR's
    //           own registration_manager. This drops everything rpe holds of them
    //           (TypeRelease.h), on whatever thread you call it from;
    //        c. drop what YOUR code holds of them (cached rttr::variant / type /
    //           property — an rttr::variant runs code from the module that created
    //           it to copy, read its type or destroy itself), or register an
    //           addTypeReleaseHandler to do it at step b;
    //        d. unload.
    //      This only works together with rule 1: unregistering can't repair another
    //      module's type::get<T>() cache once the type_data under it is freed.
    //   4. Don't unregisterType() a type another live module still uses. The registry
    //      holds ONE entry per type (no reference count): the first module to
    //      unregister removes it for everyone, and a later registerType<T>() simply
    //      overwrites the entry, so the hooks belong to whoever registered LAST.
    //  A LATE unregisterType() — a second shutdown, or after the module is already
    //  gone — is safe: it compares type ids only, and skips the release when RTTR no
    //  longer has the type (too late to release then; that's rule 3's order).
    //
    //  Platform note: on Windows each DLL always gets its own copy of those RTTR
    //  statics. With GCC/Clang default visibility the copies can be merged across
    //  .so files (and "unique" symbols can pin a .so in memory), so the per-module
    //  cleanup may never happen on Linux — the bug can hide there and crash on
    //  Windows. Build plugins with hidden visibility (-fvisibility=hidden
    //  -fvisibility-inlines-hidden) to get the Windows behaviour on Linux too;
    //  test/plugin_module_unload_test.cpp and plugin_reload_test.cpp do exactly that.
    // ─────────────────────────────────────────────────────────────────────────────
    class TypeBridge
    {
    public:
        // Plain function pointers (a captureless lambda decays to one). NOT
        // std::function — see "Plugin-unload safety" above.
        using Wrapper = rttr::variant (*)(void*); // void* -> variant(T*)
        using Cloner = rttr::variant (*)(void*);  // void* -> variant(T by value)

        static void registerEntry(rttr::type t, Wrapper wrap, Cloner clone);

        // T may be MOVE-ONLY (copy constructor deleted). Inspection and editing work
        // through a T* and copy only individual property values, never T itself;
        // the one hook that needs a copy is clone(), which then returns an invalid
        // variant for T. Nothing in rpe calls clone().
        template <class T>
        static void registerType()
        {
            Cloner cloner = nullptr;
            if constexpr (std::is_copy_constructible_v<T>)
            {
                cloner = +[](void* p) -> rttr::variant { return rttr::variant(*static_cast<T*>(p)); };
            }
            else
            {
                cloner = +[](void*) -> rttr::variant { return rttr::variant(); };
            }
            registerEntry(
                rttr::type::get<T>(),
                +[](void* p) -> rttr::variant { return rttr::variant(static_cast<T*>(p)); },
                cloner);
            // Alias the type by its REAL C++ name ("game::Stats"), so a flecs path
            // resolves to the right type even when the RTTR registration used a
            // different — or namespace-stripped, or duplicated — name. Without this,
            // two types registered in RTTR under the same name are indistinguishable
            // and the first one always wins.
            registerAlias(rttr::type::get<T>(), detail::cppTypeName<T>());
        }

        // Same, but also map a flecs component name onto T. Use when the RTTR type name
        // and the flecs component name don't line up (e.g. RTTR "game::Transform" but
        // the flecs component is "TfXform"): resolveByName("TfXform") then finds T.
        //
        // `flecsName` may be either:
        //   • the component's FULL flecs name — "render::Stats" / "render.Stats";
        //   • or just a NAMESPACE, written with a trailing separator — "render::" or
        //     "render." — which means "T under that namespace" and is completed with
        //     T's own leaf name, giving "render::Stats". This is the natural way to
        //     express "the flecs side uses a different namespace" without repeating
        //     every component's name.
        // Either spelling ("::" or ".") matches a flecs path written the other way.
        //
        // When the world is at hand, prefer rpe::bindComponent<T>(world) (see
        // rpe/ecs/ComponentRegistry.h): it reads the component's ACTUAL path from
        // flecs, so the two can never drift apart.
        template <class T>
        static void registerType(std::string_view flecsName)
        {
            registerType<T>();
            registerAlias(rttr::type::get<T>(), detail::qualifyAlias<T>(flecsName));
        }

        template <class... Ts>
        static void registerTypes()
        {
            (registerType<Ts>(), ...);
        }

        // Map an explicit flecs component name onto an already-registered type.
        // Accepts any string source (const char* / std::string / view); the name is
        // copied into the registry, so no null-termination or lifetime is assumed.
        static void registerAlias(rttr::type t, std::string_view flecsName);

        // Remove the bridge entry for `t` AND release everything rpe holds of it —
        // property trees, values, open editors' starting values, queued mirror
        // data — on the calling thread, before returning. Call it before unloading
        // the module that defines `t` (see rpe/core/TypeRelease.h and the
        // "Plugin-unload rules" above). RTTR's own registration is untouched. A
        // late call (already unregistered, or the module already gone) is safe.
        static void unregisterType(rttr::type t);
        template <class T>
        static void unregisterType()
        {
            unregisterType(rttr::type::get<T>());
        }

        // Resolve a flecs component name to a registered bridged type. Tries, in
        // order: an explicit alias (registerType<T>(name) / registerAlias), the
        // exact RTTR name, then the short name (segment after the last "::") — flecs
        // reports the unscoped component name while RTTR types may be registered
        // scoped. Returns an invalid type if nothing registered matches. Accepts any
        // string source (const char* / std::string / view).
        static rttr::type resolveByName(std::string_view flecsName);

        // resolveByName, showing its work — for diagnostics (see rpe/ecs/HealthCheck.h),
        // never the hot path. `via` is the rung that decided; `candidates` lists every
        // bridged type that matched AT that rung (by RTTR name), so more than one at
        // ShortName means the choice between same-leaf types was a tie-break.
        struct ResolveExplanation
        {
            enum class Via
            {
                None,         // nothing bridged matches
                Alias,        // an explicit or C++-name alias
                ExactName,    // the full RTTR name, separator-insensitively
                ScopedSuffix, // a scope-aligned tail of a longer RTTR name
                ShortName     // the leaf only — ambiguous if several share it
            };
            rttr::type type = rttr::type::get_by_name(std::string()); // invalid if None
            Via via = Via::None;
            std::vector<std::string> candidates;
        };
        static ResolveExplanation explainResolve(std::string_view flecsName);

        // Wrap `obj` as a variant holding a typed pointer (invalid if unregistered).
        static rttr::variant wrap(rttr::type t, void* obj);

        // Deep-copy the pointee into a self-contained value variant (invalid if
        // unregistered, or if the type is move-only). The result owns its data and
        // is safe to hand to another thread.
        static rttr::variant clone(rttr::type t, void* obj);

        // ── Read-only types ──────────────────────────────────────────────────────
        // Lock a type against editing: the editor shows its values (normal colour,
        // a lock mark, the reason in a tooltip) but never opens an editor for them —
        // for a component type, the whole component; for any other struct type,
        // every place it appears inside a component. The mirror refuses edits to it
        // on the sim thread too, so API callers can't write around the UI.
        //
        // Runtime, and independent of registration order: the host can lock a
        // plugin's type before the plugin loads (by name), without touching the
        // plugin's code. The RTTR-side equivalent, for a type you register yourself,
        // is class metadata: class_<T>("T")(metadata(rpe::hint::ReadOnly, true)).
        static void setReadOnly(rttr::type t, bool readOnly = true);
        template <class T>
        static void setReadOnly(bool readOnly = true)
        {
            setReadOnly(rttr::type::get<T>(), readOnly);
        }
        // By name ("audio::Speaker" / "audio.Speaker"); matched against a type's RTTR
        // name, its C++ name and its aliases, so it works before the type exists.
        static void setReadOnly(std::string_view typeName, bool readOnly = true);
        static bool isReadOnly(rttr::type t);
        // Bumped on every setReadOnly change — lets views refresh cached decisions.
        // (Separate from registryGeneration: locking a type changes no resolution.)
        static uint64_t readOnlyGeneration();

        // ── Named elements ───────────────────────────────────────────────────────
        // Show a struct used as an ARRAY ELEMENT by its name: one row per element,
        // labelled by the `labelField`'s value (any type — a string, string_view,
        // const char*, enum, number…), with the `valueField` edited on that row
        // (empty: no value field — the row expands to the fields). Search finds an
        // element by its name, and a pin made on one follows it by name. Names are
        // shown, never edited.
        //
        // The RTTR-side equivalent is class metadata (rpe::hint::ElementLabel /
        // ElementValue). What's set here wins over the metadata; an empty
        // `labelField` turns it OFF for that type (whatever the metadata says).
        static void setNamedElement(rttr::type t, const std::string& labelField, const std::string& valueField = {});
        template <class T>
        static void setNamedElement(const std::string& labelField, const std::string& valueField = {})
        {
            setNamedElement(rttr::type::get<T>(), labelField, valueField);
        }
        // By the type's name ("game::Stat"), matched like setReadOnly's.
        static void setNamedElement(std::string_view typeName, const std::string& labelField,
                                    const std::string& valueField = {});
        // Every instantiation of a class template: "NV" (or "game::NV") covers
        // NV<std::string, float>, NV<StatKind, int>, … — including ones a plugin
        // registers later. Matched by the type's registered name ("NV<…>"), so
        // register them under names that start with the template's name. A per-type
        // setting wins over this; an empty `labelField` removes it.
        static void setNamedElementTemplate(std::string_view templateName, const std::string& labelField,
                                            const std::string& valueField = {});
        // The field names for `t` (runtime per type, then per template, then the
        // metadata); empty `label` when it isn't a named element. Cached.
        struct NamedElementFields
        {
            std::string label;
            std::string value;
        };
        static NamedElementFields namedElementFields(rttr::type t);
        // Bumped on every setNamedElement* change.
        static uint64_t namedElementGeneration();

        // Monotonic counter bumped by every registration change (registerEntry,
        // registerAlias, unregisterType). Lets a consumer cache derived data (e.g.
        // "which flecs components are bridged") and rebuild only when this moves —
        // late plugin registrations are then picked up without polling the registry.
        static uint64_t registryGeneration();

        static bool has(rttr::type t);
        static bool isRegistered(rttr::type t)
        {
            return has(t);
        }
        // Whether the calling module and rpe_core use one and the same RTTR. False
        // when RTTR is linked statically into both (on Windows each DLL and the
        // executable then has a registry of its own): the caller's types aren't the
        // library's — not even double, so values show as type names. Call it without
        // arguments: the default is evaluated in the CALLING module.
        static bool sharesTypeRegistry(rttr::type callersDouble = rttr::type::get<double>());
        static std::vector<rttr::type> registeredTypes();
    };

} // namespace rpe

// Register a component type's bridge (place next to its RTTR registration).
#define RPE_REGISTER_COMPONENT(T) ::rpe::TypeBridge::registerType<T>()
