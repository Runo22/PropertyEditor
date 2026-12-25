// Host side of the plugin test: load → inspect → hot reload v1 → v2 → v1.
// argv[1] = game_plugin (v1), argv[2] = game_plugin_v2 (Light gains `extra`,
// `speed` becomes float). Component values the host changed must survive each
// reload through reflect::save_world / load_world.
#include <reflect/Runtime.h> // register_std_types: the host owns the shared std types
#include <reflect/Qt.h>      // register_qt_types: and the shared Qt types
#include <rpe/core/TypeBridge.h>
#include "plugin/host_types.h"
#include <rttr/type>
#include <flecs.h>
#include <rpe/core/EditorHints.h>
#include <rpe/core/Log.h>
#include <rpe/core/ReadOnly.h>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
static void* openLib(const char* p) { return LoadLibraryA(p); }
static void* sym(void* h, const char* n) { return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(h), n)); }
static bool closeLib(void* h) { return FreeLibrary(static_cast<HMODULE>(h)) != 0; }
static const char* libError() { return "LoadLibrary failed"; }
#else
#include <dlfcn.h>
static void* openLib(const char* p) { return dlopen(p, RTLD_NOW | RTLD_LOCAL); }
static void* sym(void* h, const char* n) { return dlsym(h, n); }
static bool closeLib(void* h) { return dlclose(h) == 0; }
static const char* libError() { return dlerror(); }
#endif
#include <string>
#include <vector>

static int fails = 0;
static void check(const char* what, bool ok) { std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what); fails += !ok; }

struct Plugin
{
    void* h = nullptr;
    void (*load)(flecs::world*) = nullptr;
    bool (*unload)(flecs::world*, std::vector<std::string>*) = nullptr;
    int (*seen)() = nullptr;
    void (*types)(std::vector<rttr::type>*) = nullptr;
    std::size_t (*count)() = nullptr;
    void (*save)(flecs::world*, std::string*, std::vector<std::string>*) = nullptr;
    std::size_t (*restore)(flecs::world*, const std::string*, std::vector<std::string>*) = nullptr;
    bool open(const char* path)
    {
        h = openLib(path);
        if (!h) { std::printf("load: %s\n", libError()); return false; }
        load = reinterpret_cast<void (*)(flecs::world*)>(sym(h, "plugin_load"));
        unload = reinterpret_cast<decltype(unload)>(sym(h, "plugin_unload"));
        seen = reinterpret_cast<decltype(seen)>(sym(h, "plugin_seen"));
        types = reinterpret_cast<decltype(types)>(sym(h, "plugin_types"));
        count = reinterpret_cast<std::size_t (*)()>(sym(h, "plugin_type_count"));
        save = reinterpret_cast<decltype(save)>(sym(h, "plugin_save"));
        restore = reinterpret_cast<decltype(restore)>(sym(h, "plugin_restore"));
        return load && unload && seen && types && count && save && restore;
    }
};

// A metadata string as rpe's metaString reads it (const char* or std::string).
static std::string metaText(const rttr::variant& m)
{
    if (m.is_type<const char*>())
        return m.get_value<const char*>();
    return m.to_string();
}

static double meta(const rttr::type& t, const char* prop, rpe::hint::Key key)
{
    return t.get_property(prop).get_metadata(key).to_double();
}

// Read / write a component member through the editor's path (bridge + RTTR).
static rttr::variant getProp(flecs::world& w, flecs::entity e, const char* comp, const char* type, const char* prop)
{
    rttr::type t = rttr::type::get_by_name(type);
    flecs::entity c = w.lookup(comp);
    if (!t.is_valid() || !c || !e.has(c))
        return {};
    rttr::variant v = rpe::TypeBridge::wrap(t, ecs_get_mut_id(w.c_ptr(), e, c));
    return t.get_property(prop).get_value(v);
}
static bool setProp(flecs::world& w, flecs::entity e, const char* comp, const char* type, const char* prop,
                    rttr::variant value)
{
    rttr::type t = rttr::type::get_by_name(type);
    flecs::entity c = w.lookup(comp);
    if (!t.is_valid() || !c || !e.has(c))
        return false;
    rttr::variant v = rpe::TypeBridge::wrap(t, ecs_get_mut_id(w.c_ptr(), e, c));
    const bool ok = t.get_property(prop).set_value(v, value);
    ecs_modified_id(w.c_ptr(), e, c);
    return ok;
}

// (On MSVC RTTR's name for it is "class QVector<double>".)
static bool rttrKnows(const char* name)
{
    for (const rttr::type& t : rttr::type::get_types())
        if (t.get_name().to_string().find(name) != std::string::npos)
            return true;
    return false;
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf("usage: host <game_plugin> <game_plugin_v2>\n");
        return 2;
    }
    std::vector<std::string> logged; // what reflect tells the host's logger
    rpe::setLogHandler([&logged](rpe::LogLevel, const char* category, const QString& message) {
        if (std::string(category) == "reflect")
            logged.push_back(message.toStdString());
    });
    flecs::world world;
    // std::string / std::vector descriptions belong to a module that never
    // unloads: the host, before any plugin.
    // Something in the host registered std::string first, under its own name:
    // register_std_types must cope, and plugins must still find it.
    world.component<std::string>();
    world.component<HostThing>();
    reflect::register_std_types(world);
    reflect::register_qt_types(world);
    std::string snapshot; // what the host keeps while a plugin build is unloaded
    const char* builds[] = { argv[1], argv[2], argv[1] };
    for (int round = 1; round <= 3; ++round)
    {
        const bool v2 = round == 2;
        std::printf("── round %d (%s)\n", round, v2 ? "v2" : "v1");
        Plugin p;
        check("plugin loads", p.open(builds[round - 1]));
        check("30 reflected types linked in the plugin's own list", p.count() == 30);
        logged.clear();
        p.load(&world);
        check("a type that is registered with RTTR by hand, too: that counts, and the log says so",
              logged.size() == 1 && logged[0].find("game::ByHand is already registered") != std::string::npos
                  && metaText(rttr::type::get_by_name("game::ByHand").get_property("a").get_metadata(rpe::hint::Label)) == "By hand");
        if (!snapshot.empty())
        {
            std::vector<std::string> problems;
            const std::size_t n = p.restore(&world, &snapshot, &problems);
            for (const auto& m : problems)
                std::printf("    restore note: %s\n", m.c_str());
            check("hot reload: snapshot restored without problems", n > 0 && problems.empty());
        }

        rttr::type light = rttr::type::get_by_name("game::Light");
        check("RTTR knows game::Light", light.is_valid());
        check("intensity min/max/step", meta(light, "intensity", rpe::hint::Min) == 0 && meta(light, "intensity", rpe::hint::Max) == 100 && meta(light, "intensity", rpe::hint::Step) == 0.5);
        check("intensity uses slider", metaText(light.get_property("intensity").get_metadata(rpe::hint::Editor)) == "slider");
        check("speed max = kMaxSpeed", meta(light, "speed", rpe::hint::Max) == 250.0);
        check("iconPath label", metaText(light.get_property("iconPath").get_metadata(rpe::hint::Label)) == "Icon");
        check("damage gets flags hint automatically", light.get_property("damage").get_metadata(rpe::hint::Flags).to_bool());
        check("non-PROP field 'cache' not registered", !light.get_property("cache").is_valid());

        rttr::type stats = rttr::type::get_by_name("game::Stats");
        check("all-mode: hp, shield, inventory registered", stats.get_property("hp").is_valid() && stats.get_property("shield").is_valid() && stats.get_property("inventory").is_valid());
        check("all-mode: NOPROP debugCounter skipped", !stats.get_property("debugCounter").is_valid());
        check("private secret via REFLECT_FRIEND, readonly", stats.get_property("secret").get_metadata(rpe::hint::ReadOnly).to_bool());

        check("second header (unity TU) registered: game::Velocity", rttr::type::get_by_name("game::Velocity").get_property("dx").is_valid());

        check("header that includes RTTR (clang rejects it in C++20+): game::UsesRttr",
              meta(rttr::type::get_by_name("game::UsesRttr"), "count", rpe::hint::Min) == 0
                  && rttr::type::get_by_name("game::UsesRttr").get_property("count").is_valid());

        check("non-self-contained header parsed with the target's options: game::Named",
              metaText(rttr::type::get_by_name("game::Named").get_property("name").get_metadata(rpe::hint::Label)) == "Name");

        {
            // Template alias, base fields, accessors (Advanced.h).
            rttr::type vec2 = rttr::type::get_by_name("game::Vec2f");
            check("template alias game::Vec2f: x, y registered, notProp not",
                  vec2.get_property("x").is_valid() && vec2.get_property("y").is_valid()
                      && !vec2.get_property("notProp").is_valid() && meta(vec2, "x", rpe::hint::Step) == 0.5);
            rttr::type unit = rttr::type::get_by_name("game::Unit");
            check("base fields on Unit: hp (public) and armor (protected, via REFLECT_FRIEND)",
                  unit.get_property("hp").is_valid() && unit.get_property("armor").is_valid()
                      && meta(unit, "hp", rpe::hint::Min) == 0);
            check("accessor: power is read/write, label is read-only",
                  unit.get_property("power").is_valid() && !unit.get_property("power").is_readonly()
                      && unit.get_property("label").is_readonly() && meta(unit, "power", rpe::hint::Max) == 100);
            // Through a flecs entity, the way the editor writes values.
            flecs::entity e = world.entity();
            e.add(world.lookup("game::Unit"));
            const bool wrote = setProp(world, e, "game::Unit", "game::Unit", "power", 42.f)
                               && setProp(world, e, "game::Unit", "game::Unit", "hp", 7);
            check("accessor setter and base field write through the editor path",
                  wrote && getProp(world, e, "game::Unit", "game::Unit", "power").to_float() == 42.f
                      && getProp(world, e, "game::Unit", "game::Unit", "hp").to_int() == 7
                      && getProp(world, e, "game::Unit", "game::Unit", "armor").to_int() == 2
                      && getProp(world, e, "game::Unit", "game::Unit", "label").to_string() == "unit");
            {
                flecs::entity uc = world.lookup("game::Unit");
                char* json = ecs_ptr_to_json(world.c_ptr(), uc, ecs_get_id(world.c_ptr(), e, uc));
                const std::string j = json ? json : "";
                ecs_os_free(json);
                check("flecs meta of Unit: base members and the alias-typed member",
                      j.find("\"hp\":7") != std::string::npos && j.find("\"armor\":2") != std::string::npos
                          && j.find("\"pos\":{\"x\":0, \"y\":0}") != std::string::npos);
                if (round == 1)
                    std::printf("    Unit json: %s\n", j.c_str());
            }
            e.destruct();
        }

        {
            rttr::type config = rttr::type::get_by_name("game::Config");
            check("REFLECT(readonly): class metadata set and rpe reports it read-only",
                  config.get_metadata(rpe::hint::ReadOnly).to_bool()
                      && !rpe::readOnlyReason(config, QStringLiteral("level")).isEmpty()
                      && rpe::readOnlyReason(rttr::type::get_by_name("game::Unit"), QStringLiteral("speed")).isEmpty());
        }

        {
            // Features.h: what RTTR can do with a type besides its properties.
            const rttr::type engine = rttr::type::get_by_name("game::Engine"), part = rttr::type::get_by_name("game::Part");
            rttr::variant made = engine.create({ 25.0 }), plain = engine.create();
            check("CTOR: created with and without arguments",
                  made.is_valid() && plain.is_valid() && engine.get_property("thrust").get_value(made).to_double() == 25.0
                      && engine.get_property("thrust").get_value(plain).to_double() == 10.0);
            const auto params = [](const rttr::method& m) {
                std::string s;
                for (const auto& i : m.get_parameter_infos())
                    s += i.get_name().to_string() + ";";
                return s;
            };
            check("FUNC: overloads, parameter names, metadata",
                  engine.get_method("boost").invoke(made, 2.5, 4).to_double() == 35.0
                      && engine.get_method("boostOnce").invoke(made, 1.0).to_double() == 36.0
                      && params(engine.get_method("boost")) == "by;times;"
                      && metaText(engine.get_method("boost").get_metadata(rpe::hint::Tooltip)) == "Adds to the thrust");
            check("FUNC: static", engine.get_method("describe").invoke({}, std::string("the ")).to_string() == "the engine");
            check("REFLECT on a free function",
                  rttr::type::invoke("game::addNumbers", { 2, 3 }).to_int() == 5
                      && params(rttr::type::get_global_method("game::addNumbers")) == "first;second;");

            check("REFLECT_BASES: RTTR knows the relation", engine.is_derived_from(part) && !part.is_derived_from(engine));
            int serials = 0, batches = 0;
            for (const auto& prop : engine.get_properties())
            {
                serials += prop.get_name() == "serial";
                batches += prop.get_name() == "batch";
            }
            const bool set = engine.get_property("serial").set_value(made, 21);
            check("REFLECT_BASES: the base's members, each once, work on the derived type",
                  serials == 1 && batches == 1 && set && engine.get_property("serial").get_value(made).to_int() == 21
                      && engine.get_property("batch").get_value(made).to_int() == 3
                      && engine.get_method("twiceSerial").invoke(made).to_int() == 42);
            const rttr::type pump = rttr::type::get_by_name("game::Pump");
            check("accessors and methods of a REFLECT base are registered on the derived type",
                  !pump.is_derived_from(rttr::type::get_by_name("game::Part2")) && pump.get_property("wear").is_valid()
                      && pump.get_method("worn").is_valid() && pump.get_method("reset").is_valid());

            const rttr::property thrust = engine.get_property("thrust");
            check("hints: units (a constant), category, one of the project's own",
                  metaText(thrust.get_metadata(reflect::hint::Units)) == "kN"
                      && metaText(thrust.get_metadata(reflect::hint::Category)) == "Output"
                      && metaText(thrust.get_metadata(std::string("network"))) == "udp");
            const rttr::enumeration phase = rttr::type::get_by_name("game::Phase").get_enumeration();
            check("enumerator labels and metadata",
                  phase.get_names().size() == 2 && metaText(phase.get_metadata(std::string("Ground.DisplayName"))) == "On the ground"
                      && metaText(phase.get_metadata(std::string("Flight.Tooltip"))) == "Wheels up"
                      && metaText(phase.get_metadata(std::string("group"))) == "flight");
            const rttr::type named = rttr::type::get_by_name("game::NamedValue");
            check("element_label / element_value",
                  metaText(named.get_metadata(rpe::hint::ElementLabel)) == "name"
                      && metaText(named.get_metadata(rpe::hint::ElementValue)) == "value");

            const flecs::entity ec = world.lookup("game::Engine");
            check("add =: flecs traits on the component", ec.has(flecs::OnInstantiate, flecs::Inherit) && ec.has(flecs::Sparse));
            const flecs::entity jet = world.entity("Jet");
            if (round == 1)
            {
                jet.add(ec);
                check("edit thrust of a Sparse component", setProp(world, jet, "game::Engine", "game::Engine", "thrust", 88.0)
                                                              && setProp(world, jet, "game::Engine", "game::Engine", "serial", 9));
            }
            check("Sparse component: value kept across reloads",
                  getProp(world, jet, "game::Engine", "game::Engine", "thrust").to_double() == 88.0
                      && getProp(world, jet, "game::Engine", "game::Engine", "serial").to_int() == 9);
        }
        {
            // Edges.h
            const rttr::type packed = rttr::type::get_by_name("game::Packed");
            check("nameless union: the struct's members, not the other view of them",
                  packed.get_property("x").is_valid() && packed.get_property("z").is_valid() && !packed.get_property("v").is_valid());
            check("members that cannot be copied are left out, static ones too",
                  !packed.get_property("owned").is_valid() && !packed.get_property("many").is_valid()
                      && !packed.get_property("instances").is_valid());
            const flecs::entity box = world.entity("Box"), pc = world.lookup("game::Packed");
            box.add(pc);
            check("nameless union: values", getProp(world, box, "game::Packed", "game::Packed", "y").to_float() == 2.f);
            box.remove(pc);
            const rttr::type versioned = rttr::type::get_by_name("game::Versioned");
            check("a const member is read-only", versioned.get_property("version").is_readonly()
                                                     && !versioned.get_property("value").is_readonly());
        }
        {
            // External.h: types of a header written by another tool, through aliases
            const rttr::type inputs = rttr::type::get_by_name("game::Inputs"), mode = rttr::type::get_by_name("game::Mode");
            const flecs::entity ic = world.lookup("ExtU_ModelA_T"), model = world.entity("Model");
            check("types reflected through an alias: a struct and an enum",
                  inputs.get_property("throttle").is_valid() && inputs.get_property("gains").is_valid()
                      && inputs.get_property("rotation").is_valid() && !inputs.get_property("labels").is_valid()
                      && inputs.get_property("pos").get_type() == rttr::type::get_by_name("game::Pos")
                      && inputs.get_property("mode").get_type() == mode && mode.get_enumeration().get_names().size() == 3);
            check("...known to flecs by their own name, and to rpe", ic.is_valid() && rpe::TypeBridge::resolveByName("ExtU_ModelA_T") == inputs);
            const char* text = "{\"throttle\":0.5, \"gains\":[1, 2, 3, 4], \"rotation\":[1, 2, 3, 4, 5, 6, 7, 8, 9], \"pos\":{\"x\":4, \"y\":5}, \"mode\":\"Mode_On\"}";
            if (round == 1 && ic)
            {
                model.add(ic);
                ecs_ptr_from_json(world.c_ptr(), ic, ecs_get_mut_id(world.c_ptr(), model, ic), text, nullptr);
            }
            char* j = ic ? ecs_ptr_to_json(world.c_ptr(), ic, ecs_get_id(world.c_ptr(), model, ic)) : nullptr;
            const std::string got = j ? j : "";
            ecs_os_free(j);
            check("...described to flecs, with the struct inside, and kept across reloads", got == text);
            if (got != text)
                std::printf("    %s\n", got.c_str());
        }
        {
            // QtThings.h
            const flecs::entity qc = world.lookup("game::QtThings"), sign = world.entity("Sign");
            const auto json = [&] {
                char* j = ecs_ptr_to_json(world.c_ptr(), qc, ecs_get_id(world.c_ptr(), sign, qc));
                std::string s = j ? j : "";
                ecs_os_free(j);
                return s;
            };
            if (round == 1)
            {
                sign.add(qc);
                check("Qt types in flecs meta: defaults",
                      json() == "{\"title\":\"untitled\", \"tint\":\"#40102030\", \"samples\":[], \"names\":[], \"ids\":[], \"path\":[]}");
                std::printf("    Sign: %s\n", json().c_str());
                const char* text = "{\"title\":\"\xC3\x87\xC4\xB1k\xC4\xB1\xC5\x9F\", \"tint\":\"#80ff0000\", \"samples\":[0.5, 1.5], "
                                   "\"names\":[\"a\", \"b\"], \"ids\":[7, 8, 9], \"path\":[{\"x\":1, \"y\":2}]}";
                check("Qt types: written through flecs",
                      ecs_ptr_from_json(world.c_ptr(), qc, ecs_get_mut_id(world.c_ptr(), sign, qc), text, nullptr) != nullptr
                          && json() == text);
            }
            else
                check("Qt types: kept across the reload",
                      json().find("\"tint\":\"#80ff0000\", \"samples\":[0.5, 1.5], \"names\":[\"a\", \"b\"], \"ids\":[7, 8, 9], "
                                  "\"path\":[{\"x\":1, \"y\":2}]") != std::string::npos);
            rttr::variant title = getProp(world, sign, "game::QtThings", "game::QtThings", "title");
            check("Qt types: a QString property", title.is_type<QString>()
                                                      && title.get_value<QString>() == QString::fromUtf8("\xC3\x87\xC4\xB1k\xC4\xB1\xC5\x9F"));
            for (const char* name : { "samples", "ids" }) // QVector and QList are sequences to RTTR
            {
                rttr::variant v = getProp(world, sign, "game::QtThings", "game::QtThings", name);
                bool ok = v.is_sequential_container();
                if (ok)
                {
                    rttr::variant_sequential_view view = v.create_sequential_view();
                    const std::size_t n = view.get_size();
                    const bool ids = std::string(name) == "ids";
                    ok = n == (ids ? 3u : 2u) && view.set_size(n + 1) && view.get_size() == n + 1
                         && view.get_value(0).extract_wrapped_value().to_double() == (ids ? 7.0 : 0.5);
                    double sum = 0;
                    for (const auto& e : view)
                        sum += e.extract_wrapped_value().to_double();
                    ok = ok && sum == (ids ? 24.0 : 2.0);
                    // take the first one out, and put another in its place
                    const auto next = view.erase(view.begin());
                    ok = ok && view.get_size() == n && next == view.begin();
                    const auto put = ids ? view.insert(view.begin(), 1) : view.insert(view.begin(), 1.0);
                    ok = ok && put == view.begin();
                    ok = ok && view.get_size() == n + 1 && view.get_value(0).extract_wrapped_value().to_double() == 1.0;
                }
                check(std::string(name) == "ids" ? "Qt types: QList is a sequence" : "Qt types: QVector is a sequence", ok);
            }
        }

        {
            // Settings.h: what a settings window needs, all of it from RTTR.
            std::vector<rttr::type> all, settings;
            p.types(&all);
            for (const rttr::type& t : all)
                if (reflect::metadata(t, "group"))
                    settings.push_back(t);
            check("reflect::types(): the plugin's settings are found by their metadata",
                  all.size() == 29 && settings.size() == 1 && settings[0].get_name() == "game::RecorderSettings"
                      && metaText(reflect::metadata(settings[0], "group")) == "Output/Flight Recorder");
            const rttr::type s = rttr::type::get_by_name("game::RecorderSettings");
            const rttr::property address = s.get_property("address"), rate = s.get_property("rate"), player = s.get_property("player");
            check("reflect::metadata(): one's own and the known keys, by name",
                  metaText(reflect::metadata(address, "label")) == "Address" && metaText(reflect::metadata(address, "validator")) == "ip"
                      && reflect::metadata(rate, "min").to_double() == 10 && reflect::metadata(rate, "max").to_double() == 100
                      && reflect::metadata(rate, "step").to_double() == 5 && metaText(reflect::metadata(rate, "units")) == "Hz"
                      && metaText(reflect::metadata(player, "editor")) == "file" && !reflect::metadata(player, "min").is_valid()
                      && !reflect::metadata(player, "nothing").is_valid() && s.get_properties().size() == 3);
            check("editable: rpe edits an object in place, flecs doesn't know the type",
                  rpe::TypeBridge::has(s) && !world.lookup("game::RecorderSettings"));
        }

        rttr::type shape = rttr::type::get_by_name("game::Shape");
        check("enum Shape: NOPROP Count skipped", shape.is_enumeration() && shape.get_enumeration().get_names().size() == 2);

        check("rpe resolves flecs name game.Light", rpe::TypeBridge::resolveByName("game.Light") == light);
        check("rpe resolves custom flecs name ai.Stats", rpe::TypeBridge::resolveByName("ai.Stats") == stats);
        check("rpe resolves game.inner.Stats separately", rpe::TypeBridge::resolveByName("game.inner.Stats") == rttr::type::get_by_name("game::inner::Stats"));

        flecs::entity lamp = world.lookup("Lamp");
        flecs::entity lightComp = world.lookup("game::Light");
        check("flecs component game.Light exists", lightComp.is_valid());
        check("flecs custom-named ai.Stats exists", world.lookup("ai::Stats").is_valid());
        check("Lamp has Light", lamp.has(lightComp));
        flecs::entity orc = world.lookup("Orc");
        flecs::entity selected = world.lookup("game::Selected");
        if (round == 1)
        {
            check("editor reads intensity = 42 through the bridge",
                  getProp(world, lamp, "game::Light", "game::Light", "intensity").to_float() == 42.f);
            // The host edits values and moves a tag; all of it must survive reloads.
            check("edit intensity → 77", setProp(world, lamp, "game::Light", "game::Light", "intensity", 77.f));
            check("edit speed → 33.5", setProp(world, lamp, "game::Light", "game::Light", "speed", 33.5));
            check("edit Orc hp → 55", setProp(world, orc, "ai::Stats", "game::Stats", "hp", 55));
            check("edit iconPath (std::string)",
                  setProp(world, lamp, "game::Light", "game::Light", "iconPath", std::string("icons/lamp.png")));
            {
                // std::vector members, written through flecs JSON like a level file would.
                flecs::entity soldier = world.entity("Soldier");
                flecs::entity unitComp = world.lookup("game::Unit");
                soldier.add(unitComp);
                const char* r1 = ecs_ptr_from_json(world.c_ptr(), unitComp, ecs_get_mut_id(world.c_ptr(), soldier, unitComp),
                                                   "{\"path\":[{\"x\":1, \"y\":2}, {\"x\":3, \"y\":4}]}", nullptr);
                ecs_modified_id(world.c_ptr(), soldier, unitComp);
                flecs::entity statsComp = world.lookup("ai::Stats");
                const char* r2 = ecs_ptr_from_json(world.c_ptr(), statsComp, ecs_get_mut_id(world.c_ptr(), orc, statsComp),
                                                   "{\"inventory\":[5, 6, 7]}", nullptr);
                ecs_modified_id(world.c_ptr(), orc, statsComp);
                check("flecs JSON writes std::vector<Vec2f> (module-owned) and std::vector<int> (host)", r1 && r2);
            }
            lamp.remove(selected);
            orc.add(selected);
        }
        else
        {
            check("hot reload: intensity is still 77",
                  getProp(world, lamp, "game::Light", "game::Light", "intensity").to_float() == 77.f);
            check("hot reload: speed is still 33.5 (double ↔ float across builds)",
                  getProp(world, lamp, "game::Light", "game::Light", "speed").to_double() == 33.5);
            check("hot reload: Orc hp is still 55", getProp(world, orc, "ai::Stats", "game::Stats", "hp").to_int() == 55);
            check("hot reload: the Selected tag moved to Orc stays there", orc.has(selected) && !lamp.has(selected));
            check("hot reload: iconPath (std::string) is still set",
                  getProp(world, lamp, "game::Light", "game::Light", "iconPath").to_string() == "icons/lamp.png");
            {
                flecs::entity soldier = world.lookup("Soldier");
                flecs::entity unitComp = world.lookup("game::Unit");
                flecs::entity statsComp = world.lookup("ai::Stats");
                auto json = [&](flecs::entity e, flecs::entity c) {
                    char* j = (e && c && e.has(c)) ? ecs_ptr_to_json(world.c_ptr(), c, ecs_get_id(world.c_ptr(), e, c)) : nullptr;
                    std::string out = j ? j : "";
                    ecs_os_free(j);
                    return out;
                };
                const std::string u = json(soldier, unitComp), st = json(orc, statsComp);
                check("hot reload: std::vector<Vec2f> path survived",
                      u.find("\"path\":[{\"x\":1, \"y\":2}, {\"x\":3, \"y\":4}]") != std::string::npos);
                check("hot reload: std::vector<int> inventory survived", st.find("\"inventory\":[5, 6, 7]") != std::string::npos);
                if (round == 2)
                    std::printf("    Soldier: %s\n    Orc stats: %s\n", u.c_str(), st.c_str());
            }
            if (v2)
                check("hot reload: v2's new member `extra` has its default 5",
                      getProp(world, lamp, "game::Light", "game::Light", "extra").to_int() == 5);
            else
                check("hot reload: back on v1, `extra` is gone", !light.get_property("extra").is_valid());
        }
#ifdef FLECS_META
        check("flecs meta: Light has members", lightComp.has<flecs::Struct>());
        char* json = ecs_ptr_to_json(world.c_ptr(), lightComp, lamp.get(lightComp));
        std::printf("    flecs json: %s\n", json ? json : "(null)");
        ecs_os_free(json);
        const auto described = [&](const char* component) {
            char* info = ecs_type_info_to_json(world.c_ptr(), world.lookup(component));
            const std::string s = info ? info : "";
            ecs_os_free(info);
            return s;
        };
        const std::string lightInfo = described("game::Light"), engineInfo = described("game::Engine");
        check("flecs meta: min and max", lightInfo.find("\"intensity\":[\"float\", {\"range\":[0, 100]}]") != std::string::npos);
        check("flecs meta: units", engineInfo.find("\"symbol\":\"kN\"") != std::string::npos);
        if (round == 1)
            std::printf("    Light: %s\n    Engine: %s\n", lightInfo.c_str(), engineInfo.c_str());
#endif

        // Values on a prefab and on a disabled entity count, too.
        const flecs::entity mould = world.prefab("Mould"), off = world.entity("Off").disable();
        if (round == 1)
        {
            mould.add(lightComp);
            off.add(lightComp);
            setProp(world, mould, "game::Light", "game::Light", "intensity", 11.f);
            setProp(world, off, "game::Light", "game::Light", "intensity", 12.f);
            world.entity("Cast").is_a(mould);
        }
        const flecs::entity cast = world.entity("Cast");
        check("prefabs and disabled entities keep their values across reloads",
              getProp(world, mould, "game::Light", "game::Light", "intensity").to_float() == 11.f
                  && getProp(world, off, "game::Light", "game::Light", "intensity").to_float() == 12.f
                  && getProp(world, cast, "game::Light", "game::Light", "intensity").to_float() == 11.f);

        world.progress();
        check("the plugin's system and observers run", p.seen() >= 3);
        const int seen = p.seen();
        world.entity("Thing").set<HostThing>({});
        check("a hook of the plugin on a component of the host runs", p.seen() == seen + (round == 1));

        {
            std::vector<std::string> notSaved;
            p.save(&world, &snapshot, &notSaved);
            for (const auto& m : notSaved)
                std::printf("    not saved: %s\n", m.c_str());
            check("save_world: every component of the module saved", notSaved.empty());
        }
        std::vector<std::string> notes;
        if (round == 1)
        {
            bool done = true;
            const flecs::entity inside = world.system().run([&](flecs::iter& it) {
                flecs::world stage = it.world();
                done = p.unload(&stage, &notes);
            });
            world.progress();
            inside.destruct();
            check("unloading from inside a system is refused", !done && notes.size() == 1 && lamp.has(lightComp));
            notes.clear();
            const flecs::entity user = world.system("HostSystem").with(lightComp).run([](flecs::iter& it) {
                while (it.next())
                    ;
            });
            check("unloading while a system of the host uses one of its types is refused, and says which",
                  !p.unload(&world, &notes) && notes.size() == 1 && notes[0].find("'HostSystem' still uses 'game::Light'") != std::string::npos
                      && lamp.has(lightComp) && world.lookup("PluginSystem"));
            logged.clear();
            check("without a list for the notes, the reason goes to the log",
                  !p.unload(&world, nullptr) && logged.size() == 1 && logged[0].find("still uses 'game::Light'") != std::string::npos);
            user.destruct();
            notes.clear();
            const flecs::entity holder = world.component("HostHolder").member(lightComp, "light");
            check("so is unloading while a struct of the host has a member of one",
                  !p.unload(&world, &notes) && notes.size() == 1 && notes[0].find("'HostHolder' still has a member of 'game::Light'") != std::string::npos
                      && lamp.has(lightComp));
            holder.destruct();
            notes.clear();
        }
        check("unloading", p.unload(&world, &notes));
        std::string noted;
        for (const std::string& n : notes)
            noted += n + "\n";
        check("components of the plugin that are not reflected go, too, and that is noted",
              noted.find("'Notebook'") != std::string::npos && noted.find("'Extension'") != std::string::npos
                  && notes.size() == (round == 1 ? 4 : 3) && !world.lookup("Notebook") && !world.lookup("Extension"));
        if (round == 1)
            std::printf("%s", noted.c_str());
        check("so do its systems and observers", !world.lookup("PluginSystem") && !world.lookup("PluginTask")
                                                     && !world.lookup("PluginObserver") && !world.lookup("Extension::InExtension"));
        check("Orc kept, only its name left", std::string(orc.type().str().c_str()) == "(Identifier,Name)");
        check("after unload: flecs component deleted", !world.lookup("game::Light").is_valid() && !world.lookup("ai::Stats").is_valid());
        check("after unload: Lamp kept, only its name left", lamp.is_alive() && std::string(lamp.type().str().c_str()) == "(Identifier,Name)");
        check("after unload: rpe no longer resolves game.Light", !rpe::TypeBridge::resolveByName("game.Light").is_valid());
        check("library unloaded", closeLib(p.h));
        check("after unload: RTTR forgot game::Light", !rttr::type::get_by_name("game::Light").is_valid());
        check("...but not QVector<double>, which the host owns although only the plugin has members of it",
              rttrKnows("QVector<double>"));
        // Anything of the plugin that was left behind would be called now.
        world.progress();
        world.entity("Thing").set<HostThing>({ "another text that needs the heap" });
        world.prefab().destruct();
        world.entity().is_a(mould).destruct();
        world.progress();
    }
    {
        // Plugins only USE the host's std types: one std::vector<int> component in
        // the world, however often plugins were loaded; and the module-owned
        // std::vector<Vec2f> left with the plugin.
        int vecInt = 0, vecVec2 = 0;
        world.each([&](flecs::entity c, flecs::Component&) {
            const char* sym = ecs_get_symbol(world.c_ptr(), c);
            const std::string s = sym ? sym : "";
            if (s.rfind("std.vector<int", 0) == 0)
                ++vecInt;
            if (s.find("vector<game.Vec2T") != std::string::npos)
                ++vecVec2;
        });
        check("one std::vector<int> component in the world (host's)", vecInt == 1);
        check("module-owned std::vector<Vec2f> removed with the plugin", vecVec2 == 0);
    }
    rpe::setLogHandler({});
    std::printf("%s (%d failure(s))\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
