# Settings

A settings window has to know of every setting: what to call it, its limits, how to
check it. Say it at the field; at run time it is read from RTTR. There is no other list
to keep or to generate, and the window knows none of the types.

```cpp
struct REFLECT(editable, meta.group = "Output/Flight Recorder") RecorderSettings
{
    PROP(label = "Address", meta.validator = "ip")         std::string  address = "127.0.0.1";
    PROP(label = "Rate", min = 10, max = 100, step = 5)    std::uint8_t rate    = 50;
    PROP(label = "Player", file)                           std::string  player;
};
```

`label`, `min`, `file` … are [known keys](annotations.md#fields); `meta.<name>` is
whatever else you want to find again. Without `component`, flecs never hears of the type.

## Reading them

```cpp
for (const rttr::property& p : type.get_properties())
{
    const std::string label = reflect::metadata(p, "label").to_string();   // empty if there is none
    if (const rttr::variant min = reflect::metadata(p, "min"))             // invalid if there is none
        spinBox->setMinimum(min.to_double());
    if (reflect::metadata(p, "validator").to_string() == "ip")
        ...

    const rttr::variant value = p.get_value(settings);
    p.set_value(settings, value);
}
```

`reflect::metadata(item, key)` takes a property, a type, a method or an enumeration, and
the name of a key, known or your own. (RTTR's `get_metadata("label")` finds neither: the
known keys are numbers, and it compares a `const char*` by its address.)

## Which settings does a plugin have?

The plugin exports the types it registered, and the host picks those with a group:

```cpp
std::vector<rttr::type> plugin_types() { return reflect::types(); }        // in the plugin

for (const rttr::type& type : plugin_types())                              // in the host
    if (const rttr::variant group = reflect::metadata(type, "group"))
        window.addPage(group.to_string(), type);
```

`rttr::type::get_types()` has the types of all loaded modules, without asking anyone.
Either way, let go of them before the plugin is unloaded.

## Showing them with rpe

`editable` lets rpe's `VariantEditor` edit an object in place: `editor->edit(settings)`,
or `editor->setLinked(type, pointer)` when the type is only known at run time. Labels,
limits, tooltips and the file dialog are there without further code. The editor may stay
open when the plugin is unloaded: `unregister_types()` makes it let go.

## Loading and saving

With RTTR, loop over the properties as above. If you would rather have plain functions
with nothing looked up at run time, let a [template](templates.md) write them:
[test/project/codegen/settings.inja](../test/project/codegen/settings.inja) makes a
`load` and a `save` for every type with `REFLECT(settings = "Group")`.
