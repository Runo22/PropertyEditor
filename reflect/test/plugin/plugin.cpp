#include <reflect/Runtime.h>
#include "game/Components.h"
#include "game/More.h"
#include "game/NeedsPrelude.h"
#include "game/Advanced.h"
#include "game/UsesRttr.h"
#include "game/Features.h"
#include "game/QtThings.h"
#include "game/Edges.h"
#include "game/External.h"
#include "game/Settings.h"
#include "host_types.h"

#ifdef _WIN32
#define PLUGIN_API extern "C" __declspec(dllexport)
#else
#define PLUGIN_API extern "C" __attribute__((visibility("default")))
#endif

RTTR_REGISTRATION
{
    rttr::registration::class_<game::ByHand>("game::ByHand")
        .property("a", &game::ByHand::a)(rttr::metadata(rpe::hint::Label, std::string("By hand")));
}

// Of no interest to anyone else, so not reflected. Its destructor is code of this module.
struct Notebook
{
    std::string text = "long enough to be allocated on the heap by std::string";
};

struct Owned
{
};

static int s_seen = 0; // what the callbacks below did

// A flecs module: a component of its own, too, with whatever is registered in it.
struct Extension
{
    struct Inner // one inside of the other
    {
        std::string state = "long enough to be allocated on the heap by std::string";
        explicit Inner(flecs::world& w) { w.module<Inner>(); }
    };
    std::string state = "long enough to be allocated on the heap by std::string";
    explicit Extension(flecs::world& w)
    {
        w.module<Extension>();
        w.import<Inner>();
        w.system<const game::Stats>("InExtension").each([](const game::Stats&) { ++s_seen; });
    }
};

PLUGIN_API void plugin_load(flecs::world* w)
{
    const bool first = !w->lookup("Lamp");
    reflect::register_types();
    reflect::register_world(*w);
    // A reload finds the entities still there; only a first load creates them.
    if (!w->lookup("Lamp"))
        w->entity("Lamp").set<game::Light>({ 42.f }).add<game::Selected>();
    if (!w->lookup("Orc"))
        w->entity("Orc").set<game::Stats>({}).set<game::inner::Stats>({ 3 });

    // More that the world will call this module for. plugin_unload() doesn't mention
    // any of it.
    w->component<Notebook>().add(flecs::OnDelete, flecs::Panic); // not to be deleted, says the plugin
    w->entity("Orc").set<Notebook>({}).set<game::Light, Owned>({ 7.f });
    w->import<Extension>();
    if (first) // flecs allows this only as long as no entity has the component
        w->component<HostThing>().on_set([](HostThing&) { ++s_seen; });
    w->system<const game::Light>("PluginSystem").each([](const game::Light&) { ++s_seen; });
    w->system("PluginTask").run([](flecs::iter&) { ++s_seen; }).disable();
    w->observer<const game::Stats>("PluginObserver").event(flecs::OnSet).each([](const game::Stats&) { ++s_seen; });
    w->observer().with(flecs::Prefab).event(flecs::OnAdd).each([](flecs::entity) { ++s_seen; });
}

PLUGIN_API bool plugin_unload(flecs::world* w, std::vector<std::string>* notes)
{
    if (!reflect::unregister_world(*w, notes))
        return false; // still in use: stay loaded
    reflect::unregister_types();
    return true;
}

PLUGIN_API int plugin_seen() { return s_seen; }

PLUGIN_API void plugin_types(std::vector<rttr::type>* out) { *out = reflect::types(); }

// Hot reload: the host keeps the string while the plugin is unloaded.
PLUGIN_API void plugin_save(flecs::world* w, std::string* out, std::vector<std::string>* notSaved)
{
    *out = reflect::save_world(*w, notSaved);
}

PLUGIN_API std::size_t plugin_restore(flecs::world* w, const std::string* in, std::vector<std::string>* problems)
{
    return reflect::load_world(*w, *in, problems);
}

PLUGIN_API std::size_t plugin_type_count() { return reflect::type_count(); }
