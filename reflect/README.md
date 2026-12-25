# reflect — code generation from annotated C++ headers

Annotate your types; `reflectgen` (a small exe on top of libclang) reads the
headers during the build and writes code from them:

- **registration** with **RTTR** (properties, methods, constructors, enums,
  metadata), **flecs** (components, their members with range and unit, traits) and the
  **rpe** property editor — each only if the target uses it;
- **anything else you describe in a template**: settings load / save, bindings,
  tables, documentation. Your templates bring their own keys and their own rules.

```cpp
#include <reflect/Reflect.h>

namespace game
{
    struct REFLECT(component) Engine
    {
        PROP(min = 0, max = 100, units = "kN", category = "Output") double thrust = 10;
        PROP(label = "Phase of flight") Phase phase = Phase::Ground;
        double cache = 0;                       // not a PROP: not reflected

        FUNC() void boost(double by) { thrust += by; }
    };
}
```

```cmake
add_library(engine_plugin MODULE src/plugin.cpp)
target_link_libraries(engine_plugin PRIVATE reflect::module)   # that's all
```

```cpp
// the plugin's entry points
reflect::register_types();          // RTTR + property editor
reflect::register_world(world);     // flecs
```

The folder of that `CMakeLists.txt` is scanned. A new header, or the first
`REFLECT` in an old one, is picked up by the next build; nothing has to be listed
anywhere. For your own compiler the macros expand to nothing.

It depends on nothing else in this repository. rpe is only one of the things it can
register with.

## Setting it up

1. **Add it to the build**, before the targets that use it:

   ```cmake
   set(RPE_WITH_REFLECT ON)                      # with PropertyEditor as a submodule
   add_subdirectory(external/PropertyEditor)
   # or on its own:
   add_subdirectory(external/PropertyEditor/reflect)
   ```
   `reflectgen` is built along with your project and needs libclang (LLVM 16 or newer)
   to read headers; your code is still compiled by your compiler. On Windows Visual
   Studio's own will do, and if there is none, it is downloaded
   ([details](docs/visual-studio.md)). On Debian / Ubuntu install `libclang-dev`.
2. **Link `reflect::module`** to every exe or plugin DLL that owns types.
3. In the host, once, before loading plugins:

   ```cpp
   #include <reflect/Runtime.h>                  // link reflect::runtime
   reflect::register_std_types(world);           // std::string, std::vector in flecs
   reflect::register_qt_types(world);            // QString, QColor, QVector (reflect/Qt.h)
   ```

If your headers include something heavy, say so once and parsing gets about ten
times faster: `reflect_set_defaults(PREINCLUDE <QtWidgets/QtWidgets>)`.

## Documentation

| I want to… | Read |
|---|---|
| add it to a project that uses PropertyEditor already, step by step (in Turkish) | [docs/integration.md](docs/integration.md) |
| know every annotation and what it does | [docs/annotations.md](docs/annotations.md) |
| choose folders, headers, options; understand an error CMake gave me | [docs/cmake.md](docs/cmake.md) |
| load, unload and hot-reload plugins safely | [docs/plugins.md](docs/plugins.md) |
| describe settings and read that back in a settings window | [docs/settings.md](docs/settings.md) |
| know what Visual Studio needs, and what IntelliSense makes of it | [docs/visual-studio.md](docs/visual-studio.md) |
| generate my own code; add my own keys and checks | [docs/templates.md](docs/templates.md) |
| read the reflected types from a script | [docs/model.md](docs/model.md) |

## What it costs

Measured on Linux with GCC 13:

- A header without `REFLECT`: 0.02 s, once. It isn't parsed.
- A header with it: 0.2–0.5 s; with QtWidgets 3.3 s, or 0.2 s once precompiled
  (`PREINCLUDE`).
- Compiling the result: RTTR's registration headers take some seconds per
  translation unit, so 16 generated files share one (`BATCH_SIZE`). A component of
  400 fields takes 5 s with `-O2`; the usual chain of `.property(...)(...)` takes 33 s.
- Building again without a change does nothing.

## Compilers

| | RTTR 0.9.6 | RTTR master |
|---|---|---|
| MSVC 14.52 (Visual Studio 2026), C++17 | ✔ in CI | |
| MSVC 14.52, C++23 | does not compile (`bind_impl.h`) | ✔ in CI, Debug |
| MSVC 14.44 (Visual Studio 2022), C++23 | | ✔ in CI |
| GCC 13, C++17 | ✔ | |
| GCC 13, C++23 | | ✔ |

RTTR is not maintained any more. What newer toolsets need is in
`reflect/RttrCompat.h`, outside of RTTR: no patched copy is necessary. A source that
includes RTTR without `reflect/Runtime.h` may need that header first.

Parsing uses the target's own include paths, defines, options and C++ standard. An
error inside an *included* header is only a warning, because clang and your compiler
do differ (clang refuses RTTR's headers from C++20 on). Your compiler has the last
word.

## Tests

```sh
cmake -S reflect/test -B build-reflect -G Ninja -DCMAKE_PREFIX_PATH="<rttr install>;<Qt5>" \
      -DFLECS_ROOT=<flecs checkout> -DRPE_ROOT=$PWD
ninja -C build-reflect && ctest --test-dir build-reflect -j4
```

| Test | Checks |
|---|---|
| `plugin_roundtrip` | a real plugin: every feature registered, then unloaded and hot-reloaded twice with its data kept, and nothing of it left in the world |
| `project_*` | [test/project](test/project), a sample project built the way you would, with rules of its own; headers added, changed and removed; each mistake it can make |
| `generator_*` | the model of one of each, keys, templates, and every error message |
| `rttr_compat` | what `reflect/RttrCompat.h` does for an unpatched RTTR: arrays as properties |

Third party, included: [inja](https://github.com/pantor/inja) 3.5.0 and
[nlohmann/json](https://github.com/nlohmann/json) 3.11.3, both MIT; the headers of
libclang's C API from [LLVM](https://llvm.org) 18, Apache 2.0 with LLVM exceptions.
