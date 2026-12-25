# Plugins: load, unload, hot reload

Every module (exe or DLL) has its own list of types and registers it itself.

**The host, once, before any plugin:**

```cpp
reflect::register_std_types(world);   // std::string, std::vector<number | string>
reflect::register_qt_types(world);    // with Qt: reflect/Qt.h
```

**The plugin, from its own entry points,** on the thread that runs the world, between
two `progress()`:

```cpp
void plugin_load(flecs::world& world)      // after LoadLibrary
{
    reflect::register_types();             // RTTR + property editor
    reflect::register_world(world);        // flecs
}

bool plugin_unload(flecs::world& world)    // before FreeLibrary
{
    if (!reflect::unregister_world(world))
        return false;                      // still in use: it must stay loaded
    reflect::unregister_types();           // the editor drops every value of these types
    return true;
}
```

## What unloading removes

A flecs world keeps pointers into the modules that fill it: constructors, destructors
and hooks of components, callbacks of systems and observers. After `FreeLibrary`, the
first of them flecs calls is a crash, at the latest when the world is destroyed.
`unregister_world` finds them by where they point, so there is nothing to keep track of
and nothing to forget:

| | |
|---|---|
| Reflected components, tags, enums, value types | taken off every entity (prefabs, disabled ones and pairs as well), then deleted |
| Systems and observers of the plugin | deleted |
| Its components that are *not* reflected; a flecs module it imported | deleted, too |
| A hook (`on_set`, …) it put on a component of another module | taken off |
| Entities | stay, with everything others put on them. To delete the plugin's own, give them a tag and call `world.delete_with<Tag>()` first |
| `flecs::query` objects | are yours to destroy, before. flecs keeps a cached or named query until `destruct()` |
| RTTR's types, properties, methods | removed by RTTR when the DLL is unloaded |

**It returns `false`, and has changed nothing,** when

- it is called from inside a system or an observer, where flecs would make the changes
  only later;
- a system, an observer or a query of *someone else* uses one of the types, or a struct
  of someone else has a member of it. The message says which: *system 'Render' still
  uses 'game::Light'*. Plugins that build on each other are unloaded in reverse order.

The reason goes to rpe's log, category `reflect`
([`rpe::setLogHandler`](../../docs/logging.md)); without rpe, to flecs'. Or into a
`std::vector<std::string>` you pass as the second argument. It then also gets a line for each component that was removed without
being reflected. If one of those is a type that others use, too, register it in the host.

> **flecs' own assert.** Two kinds of users can't be seen from outside: a `flecs::query`
> that isn't cached, and an observer of a single component. If one of them still names a
> type of the plugin, a build of flecs without `NDEBUG` aborts with *cannot delete '…' as
> it is still in use by queries*. Destroy it first. With `NDEBUG` nothing happens; it
> just never matches again.

## Hot reload

```cpp
std::string snapshot = reflect::save_world(world);   // before plugin_unload
...                                                  // unload, build, load
reflect::load_world(world, snapshot);                // after plugin_load: the values are back
```

`save_world` writes every value of the module's components, and which entities carry
its tags, by component, entity and member name. The text holds no pointer into the
module, so the host can keep it. When the new build has registered, `load_world` puts
the values back:

- a member that still exists gets its value, converted if the type changed compatibly
  (`double` → `float`);
- a new member keeps its default, a removed one is ignored;
- a member whose type no longer fits keeps its default; that, and entities or
  components that are gone, is reported in the optional last argument.

Only members [flecs can describe](annotations.md#what-flecs-gets) are saved, and no
values in pairs (`entity.set<Light, Left>(...)`).

## Rules that keep unloading safe

- **Shared types live in a module that never unloads.** flecs and RTTR both keep using
  code and data of the module that asked for a type first. That is why the host
  registers the `std` and Qt types and plugins only use them. Your own shared types
  belong into the host or a core DLL. RTTR counts template types in, so name the ones
  several plugins have members of: `reflect::own_types<std::map<std::string, float>>();`
- **RTTR and flecs are DLLs of their own.** Linked statically, every module would have
  its own registry on Windows, and a plugin's types would be unknown to the host.
- **One compiler for RTTR and all modules.** RTTR identifies types by names the
  compiler makes up.
- Consider `FLECS_CPP_NO_AUTO_REGISTRATION`: a component used before
  `register_world()` then asserts instead of being registered silently without its
  description.
