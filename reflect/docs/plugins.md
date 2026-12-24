# Plugins: load, unload, hot reload

Every module (exe or DLL) has its own list of types and registers it itself.

**The host, once, before any plugin:**

```cpp
reflect::register_std_types(world);   // std::string, std::vector<number | string>
reflect::register_qt_types(world);    // with Qt: reflect/Qt.h
```

**The plugin, from its own entry points:**

```cpp
// after LoadLibrary
reflect::register_types();            // RTTR + property editor
reflect::register_world(world);       // flecs (simulation thread, outside progress())
reflect::load_world(world, snapshot); // hot reload: the values are back

// before FreeLibrary
std::string snapshot = reflect::save_world(world);   // hot reload: keep the values
reflect::unregister_world(world);     // off every entity, components deleted
reflect::unregister_types();          // the editor drops every value of these types
```

RTTR drops a module's registrations by itself when it is unloaded.

## Hot reload

`save_world` writes every value of the module's components, and which entities carry
its tags, by component, entity and member name. The text holds no pointer into the
module. After the new build has registered, `load_world` puts the values back:

- a member that still exists gets its value, converted if the type changed compatibly
  (`double` → `float`);
- a new member keeps its default, a removed one is ignored;
- a member whose type no longer fits keeps its default; that, and entities or
  components that are gone, is reported in the optional second argument.

Only members [flecs can describe](annotations.md#what-flecs-gets) are saved.

## Rules that keep unloading safe

- **Shared types live in a module that never unloads.** flecs and RTTR keep using code
  of the module that registered a type first. That is why the host registers the
  `std` and Qt types and plugins only use them. The same goes for your own math types:
  put them in the host or a core DLL.
- **RTTR and flecs are DLLs of their own.** Linked statically, every module would have
  its own registry on Windows, and a plugin's types would be unknown to the host.
- **Delete the plugin's systems and observers too** before unloading it. Their
  callbacks are its code.
- **One compiler for RTTR and all modules.** RTTR identifies types by names the
  compiler makes up.
- Consider `FLECS_CPP_NO_AUTO_REGISTRATION`: a component used before
  `register_world()` then asserts instead of being registered silently without its
  description.
