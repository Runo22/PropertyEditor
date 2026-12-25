# Annotations

```cpp
#include <reflect/Reflect.h>
```

| Macro | Goes on |
|---|---|
| `REFLECT(...)` | a struct, class or enum (after the keyword), a `using` alias (after its name), a free function (in front) |
| `PROP(...)` | a data member or a const getter (in front), an enumerator (after its name) |
| `NOPROP` | a data member or enumerator to leave out |
| `FUNC(...)` | a method (in front) |
| `CTOR(...)` | a constructor (in front) |
| `REFLECT_FRIEND` | inside a class: generated code may use its non-public members |
| `REFLECT_BASES(...)` | inside a class: tells RTTR its bases ([below](#base-classes)) |

Values are C++ expressions, copied into generated code inside the type's namespace,
so your constants work: `PROP(max = kMaxSpeed)`. An unknown key is an error that
names the closest known one, and so is a `PROP` in a type without `REFLECT`, which would
do nothing. The names `PROP`, `NOPROP`, `FUNC` and `CTOR` can be
switched off with `REFLECT_NO_SHORT_MACROS`; `REFLECT_PROP(...)` and so on always
exist.

## Contents

- [Types](#types) · [Fields](#fields) · [Getters and setters](#getters-and-setters)
- [Methods, constructors, functions](#methods-constructors-functions)
- [Enums](#enums) · [Base classes](#base-classes) · [Templates](#class-templates) ·
  [Types you can't edit](#types-you-cant-edit)
- [Metadata of your own](#metadata-of-your-own)
- [What flecs gets](#what-flecs-gets) · [Limits](#limits)

## Types

```cpp
struct REFLECT(component, all, name = "ai::Stats") Stats { ... };
```

| Key | |
|---|---|
| `component` | a flecs component, shown by the property editor |
| `meta` | a value type used inside components: described to flecs, no component of its own |
| `nometa` | don't describe the members to flecs (then no JSON, and no hot-reload of its values) |
| `all` / `explicit` | reflect every public field, or only those with `PROP` (the default; `DEFAULT_FIELDS` changes it) |
| `readonly` | the editor shows the type everywhere and edits it nowhere |
| `editable` | the editor can edit an object of the type in place, as it does components: [settings](settings.md), for example |
| `create` | register the default constructor with RTTR, so `type.create()` works — off by default, it costs about 0.6 s of compile time per type |
| `name = "ns::Name"` | the component's flecs path, if not its C++ name |
| `rttr_name = "..."` | the RTTR name, if not its C++ name |
| `add = flecs::Sparse` | something to add to the component: a trait, or a pair in parentheses: `add = (flecs::OnInstantiate, flecs::Inherit)`. May repeat. |
| `element_label = "name"`, `element_value = "value"` | show an array of this type by name ([named elements](../../docs/editor-hints.md#named-elements)) |
| `noregister` | no registration at all; only your own templates see it |

An empty struct with `component` becomes a flecs tag.

## Fields

```cpp
PROP(min = 0, max = 100, step = 0.5, decimals = 2, slider) float intensity = 1;
```

| Key | |
|---|---|
| `min`, `max`, `step`, `decimals` | limits and format of a number |
| `units = "kN"` | the unit; flecs gets it, rpe doesn't show it yet |
| `category = "Output"` | the section it belongs to; rpe doesn't show it yet |
| `label = "..."`, `tooltip = "..."` | shown instead of the name; on hover |
| `readonly` | shown, not edited |
| `slider`, `color`, `file`, `savefile`, `dir`, `text` | a specific editor (`slider` needs `min` and `max`) |
| `flags` | an enum used as a bitmask; automatic for an enum with `REFLECT(flags)` |
| `name = "..."` | the property's name, if not the field's |

These become RTTR metadata under the keys of `reflect::hint` (`reflect/Hints.h`),
which are the property editor's:
`property.get_metadata(reflect::hint::Min).to_double()`, or by name
`reflect::metadata(property, "min")`.

A `PROP` on a private or protected field needs `REFLECT_FRIEND` in the class.

- A `const` field is read-only.
- The members of a nameless `struct { ... };` or `union { ... };` are the class's own. Of
  the direct members of a union, `all` takes none; put `PROP` on the ones you want.
- A type that can't be copied (`std::unique_ptr`, `std::mutex`, a vector of them) can't
  be held by RTTR: `all` skips it, `PROP` is an error. So it is with an array of C strings
  (`const char* names[4]`). A move-only type of your own needs `NOPROP`.

## Getters and setters

```cpp
PROP(setter = setPower, max = 100) float getPower() const;   // property "power"
PROP(name = "id") const std::string& identifier() const;     // read-only property "id"
```

The getter is const and takes nothing. The name comes from `name =`, else from the
getter (`getPower`, `get_power` → `power`).

## Methods, constructors, functions

```cpp
CTOR() explicit Engine(double thrust);
FUNC(tooltip = "Adds to the thrust") double boost(double by, int times);
FUNC(name = "boostOnce") double boost(double by);           // an overload
REFLECT() int addNumbers(int first, int second);              // a free function
```

RTTR gets the parameter names, and `label`, `tooltip` and `name` where given.
Overloads and static methods work. A free function becomes a global method under its
full name (`game::addNumbers`).

A constructor makes a `std::shared_ptr<T>`, RTTR's default;
`CTOR(policy = object)` a `T`, `CTOR(policy = raw)` a `T*`.

## Enums

```cpp
enum class REFLECT(flags) Damage : uint32_t
{
    None = 0,
    Fire PROP(label = "Burning", tooltip = "Damage over time") = 1,
    Last NOPROP
};
```

`flags` makes it a bitmask, `component` a flecs component; `name`, `rttr_name` and
`noregister` as for types. Labels are stored as the enumeration's metadata
`"Fire.DisplayName"` and `"Fire.Tooltip"`; rpe doesn't show them yet.

## Base classes

The members of a `REFLECT` base — fields, getters, methods — are registered on every
type that derives from it, with their own hints. Protected ones need `REFLECT_FRIEND`
in the derived class; private ones can't be reached and are an error if annotated.

RTTR itself doesn't know about the relation then. If you need
`is_derived_from`, `rttr_cast` or base pointers, tell it:

```cpp
#include <reflect/Bases.h>

struct REFLECT() Part { PROP() int serial = 1;   REFLECT_BASES() };     // the root
struct REFLECT(component) Engine : Part { ...    REFLECT_BASES(Part) };
```

This does not make the class polymorphic, unlike `RTTR_ENABLE`: a component must not
get a vtable. (`RTTR_ENABLE` works too, for classes that are polymorphic anyway.)
Once a base has it, every class derived from it needs it; forgetting is an error. Put
it last: members after it are public.

## Class templates

Reflect an instantiation, through an alias:

```cpp
template <class T> struct Vec2T { PROP(step = 0.1) T x{}; PROP() T y{}; };
using Vec2f REFLECT(meta) = Vec2T<float>;
```

The annotations come from the template, the types from the instantiation.

## Types you can't edit

A struct or an enum in a header that some other tool writes, or that is somebody else's:
reflect it from a header of your own, through an alias.

```cpp
#include "ModelA_types.h"                                  // stays as it is

using Pos    REFLECT(meta, all)      = ::Bus_Pos;          // a struct inside of the last one
using Mode   REFLECT()               = ::Mode_T;           // an enum
using Inputs REFLECT(component, all) = ::ExtU_ModelA_T;
```

RTTR gives the type the alias's name, flecs its own; `rttr_name` and `name` change that.
The fields can't be given hints one by one.

## Metadata of your own

`meta.<name> = value` works on everything that has RTTR metadata and is stored under
that name:

```cpp
PROP(meta.network = "udp") double thrust;
// reflect::metadata(property, "network"), or property.get_metadata(std::string("network"))
```

For anything beyond a value to look up at run time, write a
[template](templates.md).

## What flecs gets

Members flecs can describe: numbers, `bool`, enums, other described structs, fixed
arrays of those (`double m[3][3]` as nine in a row), `std::string`, `std::vector`, and with `reflect/Qt.h` `QString`,
`QColor`, `QVector`, `QList` — vectors of numbers, strings, described structs and
enums. Other members are left out with a comment in the generated code; RTTR and the
editor still have them.

A number with both `min` and `max` gets them as its value range, and `units` becomes a
flecs unit, for tools such as the flecs explorer.

Described members are what flecs shows, writes to JSON, and what survives a plugin
reload.

## Limits

Bit-fields and reference members (there is no pointer to them) · static members · virtual
bases · class-template bases of a template alias · default arguments of methods ·
function templates.
