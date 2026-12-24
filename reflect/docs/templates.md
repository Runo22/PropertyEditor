# Your own generators

A rule turns the annotated types into files, with a template or a script. The language
is [inja](https://pantor.github.io/inja/), which looks like Jinja.

## A rule, start to finish

What you want to write:

```cpp
struct REFLECT(noregister, all, settings = "Viewer") ViewerSettings
{
    PROP(key = "render/quality") int quality = 80;
    std::string lastFile;
    PROP(nosave) int frame = 0;
};
```

`codegen/settings.inja`:

```jinja
{# reflect
   // REFLECT(settings = "Group") on a type; PROP(key = "name") or PROP(nosave) on a field.
   type-keys:  settings
   field-keys: key, nosave
#}
{% set types = having(records, "settings") %}
{% if length(types) > 0 %}
{% for i in includes %}
#include {{ i }}
{% endfor %}
#include <QSettings>

{% for r in types %}
void load(::{{ r.qualified }}& o, QSettings& s)
{
    s.beginGroup({{ attr(r, "settings") }});
{% for f in r.fields %}
{% if not has(f, "nosave") %}
    {{ assign(f, "o", "s.value(" + attr(f, "key", quote(f.name)) + ", QVariant::fromValue(" + read(f, "o") + ")).value<" + f.type + ">()") }};
{% endif %}
{% endfor %}
    s.endGroup();
}
{% endfor %}
{% endif %}
```

CMake:

```cmake
reflect_add_rule(settings TEMPLATE codegen/settings.inja OUTPUT .settings.cpp)
reflect_generate(my_app RULES settings)            # or for all: reflect_set_defaults(RULES settings)
```

`ViewerSettings.settings.cpp` is written and compiled into `my_app`. A working version
is in [test/project](../test/project).

## The first comment

A template starts with a `{# reflect #}` comment that lists the keys it reads:
`type-keys`, `enum-keys`, `field-keys`, `value-keys` (enumerators), `method-keys`,
`constructor-keys`, `function-keys`. `*` allows any. Lines starting with `//` are
yours. Everything else stays an error, so a typo in a header is found.

## Blanks and lines

A line that holds nothing but `{% ... %}` and `{# ... #}` leaves no trace in the output.
Everything else comes out as written, so `{% if f.const %}const {% endif %}int` keeps
its space. (Unlike in inja itself, `##` at the start of a line has no meaning.)

## What a template sees

`records`, `enums`, `functions`, `includes`, `name`, `target`, `vars` — all of it is in
[model.md](model.md). Attribute values are C++ source text: `"Viewer"` with its quotes,
`kMaxSpeed`, `100`.

On top of [inja's functions](https://pantor.github.io/inja/) (`length`, `join`,
`upper`, `default`, …):

| Function | |
|---|---|
| `has(x, "key")` | is the key on this type / field / …? |
| `attr(x, "key")`, `attr(x, "key", default)` | its value; `true` for a key without one; a list if given more than once |
| `attr_text(x, "key"[, default])` | its value without quotes, for use in a name or a comment |
| `having(list, "key")` | the items that have the key |
| `read(f, "o")` | `o.x`, or `o.getX()` for a getter |
| `assign(f, "o", "v")` | `o.x = v`, or `o.setX(v)`; `f.writable` says if it can be |
| `ident("a::B")` | `a_B` |
| `snake(s)`, `camel(s)`, `pascal(s)` | `max_speed`, `maxSpeed`, `MaxSpeed` |
| `quote(s)`, `unquote(s)` | add, remove C++ quotes |
| `matches(s, "regex")` | |
| `error(x, "...")`, `warning(x, "...")` | a build error or warning at the line of `x` |

## Checks of your own

`error()` makes a template a rule book. The message points at the source, like the
compiler's, and nothing is written:

```jinja
{% for r in having(records, "component") %}
{% for f in r.fields %}
{% if f.kind == "pointer" %}
{{ error(f, r.name + "." + f.name + ": components must not hold pointers") }}
{% endif %}
{% endfor %}
{% endfor %}
```

## `reflect_add_rule`

| Option | |
|---|---|
| `TEMPLATE file` | the template. It may `{% include "other.inja" %}`, relative to itself. |
| `COMMAND program arg...` | a script instead; it is called with `<model.json> <output>` appended, once per target |
| `OUTPUT .suffix.cpp` | one file per header: `Name.h` → `Name.suffix.cpp` |
| `OUTPUT name PER_TARGET` | one file for all headers of the target |
| `VARS name=value...` | `vars.name` in the template |
| `DEPENDS file...` | more files the output depends on |
| `NO_BATCH` | compile each generated `.cpp` on its own (by default 16 share a translation unit, so names in it must be unique: `ident(r.qualified)`) |

By the suffix: `.cpp` / `.cc` / `.cxx` is compiled into the target, a header can be
included as `"<path>/Name.suffix.h"`, anything else is just written.

Editing a template, what it includes, or a script regenerates. A header that reflects
nothing gives an empty file.

```cmake
find_package(Python3 REQUIRED)
reflect_add_rule(docs COMMAND ${Python3_EXECUTABLE} codegen/docs.py OUTPUT components.md)
```

## Trying a template

```sh
reflectgen Foo.h --template settings.inja out.cpp --model out.json -- -std=c++23 -I include
```

(On Windows with MSVC's options: `-- --driver-mode=cl /std:c++latest /I include`.)
`--model` shows what there is to work with.
