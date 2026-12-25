#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  Module.h — what a flecs world holds of ONE module (the exe or one DLL).
//  Included by Runtime.h, whose unregister_world() is the function to call.
//
//  A world keeps pointers into the modules that fill it: the constructors,
//  destructors and hooks of component types, the callbacks of systems and observers.
//  Once the module is unloaded, the first of them that flecs calls is a crash, at the
//  latest when the world is destroyed. Here they are found by where they point, so a
//  plugin has nothing to keep track of and nothing to forget.
// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
// As <windows.h> declares it; the header itself would bring its macros along.
struct HINSTANCE__;
extern "C" __declspec(dllimport) int __stdcall GetModuleHandleExA(unsigned long, const char*, HINSTANCE__**);
#elif defined(__linux__)
#include <link.h>
#else
#include <dlfcn.h>
#endif

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility push(hidden) // every module asks about itself
#endif

namespace reflect
{
    namespace detail
    {
        // ── this module's addresses ──────────────────────────────────────────────────

        struct Addresses
        {
            std::uintptr_t begin = 0, end = 0;
        };

        inline Addresses addressesAround(const void* inside)
        {
            Addresses a;
#if defined(_WIN32)
            HINSTANCE__* module = nullptr;
            // GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | ..._UNCHANGED_REFCOUNT
            if (GetModuleHandleExA(4 | 2, static_cast<const char*>(inside), &module) && module)
            {
                // SizeOfImage in the header that every DLL starts with
                const char* image = reinterpret_cast<const char*>(module);
                std::int32_t header = 0;
                std::uint32_t size = 0;
                std::memcpy(&header, image + 0x3c, sizeof header);
                std::memcpy(&size, image + header + 0x50, sizeof size);
                a.begin = reinterpret_cast<std::uintptr_t>(image);
                a.end = a.begin + size;
            }
#elif defined(__linux__)
            a.begin = a.end = reinterpret_cast<std::uintptr_t>(inside);
            dl_iterate_phdr(
                [](dl_phdr_info* m, std::size_t, void* data) {
                    auto& found = *static_cast<Addresses*>(data);
                    Addresses all;
                    for (int i = 0; i < m->dlpi_phnum; ++i)
                        if (m->dlpi_phdr[i].p_type == PT_LOAD)
                        {
                            const std::uintptr_t begin = m->dlpi_addr + m->dlpi_phdr[i].p_vaddr;
                            all.begin = all.end ? std::min(all.begin, begin) : begin;
                            all.end = std::max<std::uintptr_t>(all.end, begin + m->dlpi_phdr[i].p_memsz);
                        }
                    if (found.begin < all.begin || found.begin >= all.end)
                        return 0;
                    found = all;
                    return 1;
                },
                &a);
#else
            Dl_info info;
            if (dladdr(inside, &info))
                a.begin = a.end = reinterpret_cast<std::uintptr_t>(info.dli_fbase); // see isHere()
#endif
            return a;
        }

        inline bool isHere(std::uintptr_t address)
        {
            static const char inside = 0;
            static const Addresses module = addressesAround(&inside);
#if !defined(_WIN32) && !defined(__linux__)
            Dl_info info;
            return address != 0 && dladdr(reinterpret_cast<const void*>(address), &info)
                   && reinterpret_cast<std::uintptr_t>(info.dli_fbase) == module.begin;
#else
            return address >= module.begin && address < module.end;
#endif
        }

        // Does this flecs struct hold a pointer into the module?
        template <class Struct>
        bool pointsHere(const Struct& s)
        {
            std::uintptr_t words[sizeof(Struct) / sizeof(std::uintptr_t)];
            std::memcpy(words, &s, sizeof words);
            return std::any_of(std::begin(words), std::end(words), isHere);
        }

        // ── what is in a world ───────────────────────────────────────────────────────

        inline std::vector<flecs::entity_t> entitiesWith(ecs_world_t* w, ecs_id_t id)
        {
            std::vector<flecs::entity_t> out;
            ecs_iter_t it = ecs_each_id(w, id);
            while (ecs_each_next(&it))
                out.insert(out.end(), it.entities, it.entities + it.count);
            return out;
        }

        inline std::string pathOf(ecs_world_t* w, flecs::entity_t e)
        {
            char* path = ecs_get_path_w_sep(w, 0, e, "::", nullptr);
            std::string s = path ? path : "";
            ecs_os_free(path);
            return s;
        }

        // False inside of progress() or a callback, where flecs only notes a change down
        // and makes it later.
        inline bool changesAtOnce(ecs_world_t* w)
        {
            if (ecs_get_world(w) != w || ecs_stage_is_readonly(w))
                return false;
            const flecs::entity_t probe = ecs_new(w);
            ecs_delete(w, probe);
            return !ecs_is_alive(w, probe);
        }

        // flecs is linked into this very module (an exe without plugins), so that its
        // own functions are in here, too.
        inline bool holdsFlecs(ecs_world_t* w)
        {
            const ecs_type_hooks_t* own = ecs_get_hooks_id(w, ecs_id(EcsIdentifier));
            return own && pointsHere(*own);
        }

        // Values of the type are made, moved, destroyed or written out by code of this
        // module: it was the first to use the type.
        inline bool livesHere(ecs_world_t* w, flecs::entity_t type, const ecs_type_hooks_t* h)
        {
            const auto here = [](auto... f) { return (... || isHere(reinterpret_cast<std::uintptr_t>(f))); };
            if (h && here(h->ctor, h->dtor, h->copy, h->move, h->copy_ctor, h->move_ctor, h->ctor_move_dtor, h->move_dtor))
                return true;
#ifdef FLECS_META
            if (const void* opaque = ecs_get_id(w, type, ecs_id(EcsOpaque)))
                return pointsHere(*static_cast<const EcsOpaque*>(opaque));
#else
            (void)w, (void)type;
#endif
            return false;
        }

        // Takes on_add, on_set, ... of this module off the type of another one. flecs has
        // no function for it; it calls a hook if it is not null.
        inline void dropHooks(const ecs_type_hooks_t& hooks)
        {
            std::uintptr_t words[sizeof(ecs_type_hooks_t) / sizeof(std::uintptr_t)];
            std::memcpy(words, &hooks, sizeof words);
            std::replace_if(std::begin(words), std::end(words), isHere, std::uintptr_t(0));
            std::memcpy(const_cast<ecs_type_hooks_t*>(&hooks), words, sizeof words);
        }

        // A system, an observer or a query. (Not all of them: a flecs::query that is not
        // cached and an observer of a single component keep what they use to themselves.)
        struct Runner
        {
            flecs::entity_t id;
            const char* kind;
            const ecs_query_t* query;
            bool here; // its callbacks are in this module
        };

        inline std::vector<Runner> runners(ecs_world_t* w)
        {
            std::vector<Runner> out;
#ifdef FLECS_SYSTEM
            for (const flecs::entity_t e : entitiesWith(w, ecs_pair(ecs_id(EcsPoly), EcsSystem)))
                if (const ecs_system_t* s = ecs_system_get(w, e))
                    out.push_back({ e, "system", s->query, pointsHere(*s) });
#endif
            for (const flecs::entity_t e : entitiesWith(w, ecs_pair(ecs_id(EcsPoly), EcsObserver)))
                if (const ecs_observer_t* o = ecs_observer_get(w, e))
                    out.push_back({ e, "observer", o->query, pointsHere(*o) });
            for (const flecs::entity_t e : entitiesWith(w, ecs_pair(ecs_id(EcsPoly), EcsQuery)))
                if (const ecs_query_t* q = ecs_query_get(w, e))
                    if (std::none_of(out.begin(), out.end(), [&](const Runner& r) { return r.id == e; }))
                        out.push_back({ e, "query", q, false }); // whose it is, nobody can tell
            return out;
        }

        // The one of `types` that `id` is, or 0. (Compared without generation and flags, so
        // that it works for the ids in a query; what is left is the lower half.)
        inline flecs::entity_t among(const std::vector<flecs::entity_t>& types, flecs::entity_t id)
        {
            for (const flecs::entity_t type : types)
                if (static_cast<std::uint32_t>(id) == static_cast<std::uint32_t>(type))
                    return type;
            return 0;
        }

        // The one of `types` that the query mentions, or 0.
        inline flecs::entity_t firstUsed(const ecs_query_t* q, const std::vector<flecs::entity_t>& types)
        {
            for (int i = 0; q && i < q->term_count; ++i)
            {
                const ecs_term_t& t = q->terms[i];
                for (const flecs::entity_t id : { t.id, t.first.id, t.second.id, t.src.id, t.trav })
                    if (const flecs::entity_t type = among(types, id))
                        return type;
            }
            return 0;
        }

        // The one of `types` that a struct has a member of, as far as flecs knows, or 0.
        inline flecs::entity_t firstMember(ecs_world_t* w, flecs::entity_t aStruct, const std::vector<flecs::entity_t>& types)
        {
#ifdef FLECS_META
            if (const auto* s = static_cast<const EcsStruct*>(ecs_get_id(w, aStruct, ecs_id(EcsStruct))))
                for (int i = 0; i < ecs_vec_count(&s->members); ++i)
                    if (const flecs::entity_t type = among(types, ecs_vec_get_t(&s->members, ecs_member_t, i)->type))
                        return type;
#else
            (void)w, (void)aStruct, (void)types;
#endif
            return 0;
        }
    } // namespace detail
} // namespace reflect

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility pop
#endif
