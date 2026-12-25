# Development status / handoff

_Last updated: 2026-12-25 (`reflect/`: settings, unloading plugins, no LLVM to install; on branch `reflectgen`)._ Read this first when picking the work up in a new
session.

## Branches

| Branch | State |
|---|---|
| `master` | Default and integration branch (`main` no longer exists). Has everything below. |
| `reflectgen` | `master` + `reflect/`, the code generator (below). The user had it pushed here on 2026-12-25 and has not merged it into `master` yet. With `claude/vigilant-knuth-x82dhh` only this file conflicts; the two were built and tried together. |
| `claude/upbeat-brahmagupta-1nklj1` | Where `tools/reflectgen` was reworked into `reflect/`. The same commits as `reflectgen`. |
| `claude/vigilant-knuth-x82dhh` | `master` + a review of the repo, shared RTTR, units / sections / enum labels. Not merged yet; the user builds it on Windows first. |
| `claude/laughing-fermi-4q2r5l`, `new-features` | Fully contained in `master`. Safe to delete (not deleted yet). |

## Done

- **flecs 4.2.0** (`0b832a2`). Builds and passes on 4.2.0 and 4.1.5.
  - `EcsMirror` re-attach fix: "already is a system".
  - Teardown use-after-free fix in `detach()`.
- **Pinned Properties rework** (`9ff8118`, `aa53b50`). See
  [pinned-properties.md](pinned-properties.md).
  - **Auto-pin rules** `{component glob, field path, entity glob}`. They don't
    name an entity.
    - Resolved on the sim side in `EcsMirror::_resolveAutoPins`: on a rule
      change, on resync, and every 250 ms.
    - Follow entities that are added later, or removed and added again.
    - Prefabs are skipped. Output is capped at 2000 rows.
  - **Views:** "By entity" and "Side by side", plus a filter box.
    - Stable order: rule order first, then hand-made pins.
    - Long names are elided from the left.
    - The property column is resizable; its share of the width is kept.
  - **Rule dialog:** add, remove, reorder, restore defaults, JSON export/import.
    - `setDefaultAutoPins()` lets the host supply defaults.
  - **Property grid menu:** "Pin on every entity (auto-pin)" and "Remove
    auto-pin (every entity)".
  - **Persistence:** rules, view and column split.
    - Group `rpe/PinnedProperties`.
    - Store, in order: `setSettingsFile(path)` if given; else the default
      `QSettings` if an organization name is set; else
      `<AppConfigLocation>/rpe-pinned-properties.ini`.
    - The last fallback exists because Windows writes nothing without an
      organization name. That was the user's "rules gone after restart" report.
    - `settingsLocation()` shows where it saves. Hand-made pins are not saved
      (entity ids change between runs).
- **Sanitizer fixes** (`e897301`):
  - `PropertyModel::_refreshNode`: null pointer field.
  - `review_fixes_test` and `struct_summary_test`: lambda lifetimes.
  - ASan+UBSan is clean on the suite.
- **reflectgen on flecs 4.2** (`6354fc7`, on `reflectgen`).
  - The generated code calls `reflect::flecs_member()` because 4.2 swapped the
    order of `member(name, &T::m)`.
  - reflectgen tests pass on 4.2.0 and 4.1.5.

## Done on branch `reflectgen` (2026-12-25): `reflect/`

The user wants one reflection / code generation tool for the whole project (plugins,
RTTR, flecs, rpe metadata, later the settings), not a feature of the property editor,
and to be able to add generators of their own. Agreed plan, steps 1–5 done:

1. **C++23 on MSVC 14.52.** RTTR master stopped compiling there
   (`type_converter_base` deleted while incomplete). Fixed from outside in
   `reflect/RttrCompat.h`, no RTTR fork. Clang refuses RTTR's headers from C++20 on, so
   errors inside included headers are warnings now.
2. **`reflect/` instead of `tools/reflectgen`.** Source split into parse → model →
   outputs: registration code, JSON (`--model`), the project's own inja templates
   (`reflect_add_rule`), which list the keys they read and can raise errors at the
   source line. Independent of rpe; RTTR, flecs and rpe are each optional.
3. **CMake.** Linking `reflect::module` is the whole integration: the target's folder
   is scanned, new headers and first `REFLECT`s are picked up by the build. One owner
   per header; a header with `REFLECT` that no target owns is an error
   (`REFLECT_CHECK_OWNERS`). Works with Ninja (also Multi-Config), Makefiles, Visual
   Studio.
4. **RTTR complete:** methods, constructors, free functions, base classes without a
   vtable (`REFLECT_BASES`), units / category / element label / enumerator labels,
   `meta.<name>`; flecs traits (`add =`); `QString`, `QColor`, `QVector`, `QList` in
   flecs meta.

5. **Settings** ([reflect/docs/settings.md](../reflect/docs/settings.md)). The user's
   generated `get_metadata_map<T>()` only served to hand metadata to the settings window;
   with everything in RTTR it isn't needed. `reflect::metadata(item, "label")`,
   `reflect::types()`, `REFLECT(editable)`. The user doesn't want their
   `// @SETTING(...)` comments read: they will use the macros.

Asked for on the way:
- **Windows needs no LLVM install** ([visual-studio.md](../reflect/docs/visual-studio.md)).
  Only `libclang.dll` is needed now (the API headers and an import list are in
  `reflect/third_party/clang-c`): Visual Studio's own, an installed LLVM's, or
  downloaded from nuget.org with a fixed hash. LLVM 16 to 23 give identical output.
- **Unloading plugins** ([plugins.md](../reflect/docs/plugins.md)).
  `unregister_world()` finds what a world holds of a module by address
  (`reflect/Module.h`): systems, observers, hooks, components that aren't reflected. It
  refuses (`false`, `[[nodiscard]]`) while others use the types or the world is running.
  Tried under ASan with 35 cases, flecs with and without asserts.
- **A bug of rpe found with that:** `EcsMirror` kept a query on the component the entity
  list is filtered by; deleting that component (a plugin going) aborted the app when flecs
  has its asserts on. The query lives for one scan now.
- **RTTR frees shared types with the module that asked first.** `register_std_types()`
  makes the host their owner; `reflect::own_types<...>()` for others.
- **flecs** gets `min` + `max` as value range and `units` as a unit.
- **New errors:** a key given twice, `PROP` in a type without `REFLECT`.
- **A guide for the user's project** (Turkish, asked for on 2026-12-25; the user integrates
  from scratch): [integration.md](../reflect/docs/integration.md). Its steps were carried
  out on a small project that used PropertyEditor by hand before. That showed:
  - `METHOD` is a macro of Qt's, too; it is `FUNC` now (`test/macros.cpp` compiles all of
    them next to Qt's and Windows' headers).
  - RTTR silently keeps the first of two registrations, so a hand-written one that was
    forgotten wins over the annotations. `register_types()` says so in the log.
  - Types of headers that can't be edited (written by another tool) can be reflected
    through an alias, enums and structs inside of structs included.
  - Arrays, which such structs are full of: RTTR does not compile for one of more than 8
    bytes with MSVC 14.44 in C++23 mode (`RttrCompat.h`), matrices did not compile for
    flecs with any compiler, and RTTR can't hold arrays of C strings (left out).
  - Messages go to rpe's log, category `reflect`.
  - CI builds at `/W4` and fails on a warning from reflect's headers or generated code.

**Coming from `tools/reflectgen`:** `add_subdirectory(<PropertyEditor>/reflect)` instead
of `.../tools/reflectgen`, and look at what `unregister_world()` returns. The macros,
`reflect_generate()` and its options are the same; without `HEADERS` it now takes the
target's whole folder, and `SCAN BUILD` is the default.

`RPE_WITH_REFLECT=ON` adds it to a build that has PropertyEditor as a subproject.
Docs: [../reflect/README.md](../reflect/README.md) and `reflect/docs/`.

Worth knowing:
- Every property is registered by a call that isn't inlined, not by RTTR's chain: 400
  fields compile in 5 s instead of 33 s (GCC `-O2`).
- `create` (the default constructor in RTTR) is opt-in: about 0.6 s per type.
- The new hints use the key values of `rpe::hint`. rpe shows units, sections and
  enumerator labels once `claude/vigilant-knuth-x82dhh` is merged (tried: `12.5 kN`);
  `reflect/docs/annotations.md` says "not yet" about them until then.
- Vendored: inja 3.5.0, nlohmann/json 3.11.3 (`reflect/third_party`, unmodified).
- Lines of only `{% %}` tags are dropped by our own code (`dropTagLines`), because
  inja's trimming also eats blanks in the middle of a line.
- In `Reflect.cmake`, `if()` doesn't short-circuit: a regular expression on file
  contents needs an `if()` of its own (it cost 11 s per 20 000 headers).

Tested: Linux GCC 13, C++17 + RTTR 0.9.6 (Release and Debug) and C++23 + RTTR master,
flecs 4.2.0: 14/14; the rpe suite in Debug, with flecs' asserts: 81/81. Windows CI
(`reflect-windows.yml`): Visual Studio 2022 and 2026, Release and Debug, plus the sample
project with the Visual Studio generator and every way to get a `libclang.dll`.
IntelliSense itself can't be tried there.

## Done: pin list redesign (2026-12-10)

Plan and decisions: [pin-list-plan.md](pin-list-plan.md); user docs:
[pinned-properties.md](pinned-properties.md). Replaces the auto-pin rules,
their dialog, JSON and rule persistence described above.
- A plain-text **pin list file** (`Component.field | Display name | min=… max=…`,
  `[Title]` groups, `#` comments), file order = screen order, live reload,
  "N lines not found" footer with the reasons. The app never writes it.
- **Similar-name matching** per entity (exact name first, else same first and
  last name part with the field present, closest name wins) in
  `EcsMirror::_resolveAutoPins`.
- Display name / limits from the file, else the RTTR `Label/Min/Max/Step/Decimals`
  hints; out-of-range values red; the cell editor keeps to the limits.
- **Groups** in both views; "Session" last.
- **Session pins** follow a replacement entity (watch-only rules; rule lists
  carry a generation, `MirrorChannel::setAutoPins` returns it).
- **Menus:** grid — Copy value/name/"name = value", Freeze value / Back to live
  value, Pin / Unpin, Copy line for pin list, Unfreeze all (also the toolbar
  button). Widget — the copies, Unpin (session pins), Copy line for pin list,
  Unpin all session pins. `PropertyEditor::autoPinRequested/autoUnpinRequested/
  setAutoPinningEnabled` removed; `setAutoPinnedPaths` → `setListPinnedPaths`;
  new `copyPinLineRequested`.
- `EntityComponentBrowser::Settings::pinListFile`; the widget's "⋯" menu (Open
  in editor, Choose file…, Reload, Use default); a chosen file is saved as
  `rpe/PinnedProperties/pinListFile` and wins.
- Built and tested on the Windows machine (MSVC 14.44, Qt 5.15.2 msvc2019_64):
  `rpe_auto_pin_test` 148/148; the rest of the suite unchanged against `master`
  (see below).

**Not yet tried in the real app:** the plugin swap (remove one plane, insert
another) with file rows and session pins.

**Windows build caveats found on that machine** (not caused by the pin list work;
unmodified `master` behaves the same):
- RTTR 0.9.6 doesn't compile with this MSVC STL (`std::string` not declared in
  `variant.h`). Worked around locally with
  `-DCMAKE_CXX_FLAGS="/DWIN32 /D_WINDOWS /GR /EHsc /FIstring"` and
  `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` (CMake 4 refuses RTTR's old minimum).
- With that Release build 40 of 80 tests fail, the same 40 on `master`
  (`rpe_pinned_test` and `rpe_plugin_reload_test` crash there too).
  Cause found: `rttr::type::get<double>()` in a test executable doesn't
  compare equal to the one in the library, so `TypeRenderer::toDisplayString`
  shows the type name ("double") instead of the value. The mirror deduplicates
  pinned values by that text, so on this build **pinned values stop updating
  after the first one**. Probably the RTTR/MSVC combination (type identity
  across modules); not fixed. Value checks in the tests that compare against
  `TypeRenderer::toDisplayString` pass vacuously on this build.
- The offscreen platform needs `QT_QPA_FONTDIR=C:/Windows/Fonts` for text in
  screenshots.

## Done: pin list format additions (2026-12-15, on `master`)

Asked for by the user after converting their TOML filter files: most fields of a
page are in one component, every line needed a name to reach the limits, and
`combobox` values should be a list.
- `@ Component` line: the component of the lines below, up to the next `@`
  (`[Title]` doesn't end it; wildcards work; a bare `@` ends it). Under it a
  line names only the field; a line whose first part matches the `@` pattern
  (pasted from "Copy line for pin list") keeps its component; under `@ *` every
  line is a field. A malformed `@` is reported and ends the block.
- Two columns: the second is the options when every word is `key=value`.
- `precision=` = `decimals=`; `combo=0,1,2` (numbers only, comma-separated, no
  decimal comma there): the cell editor is a QComboBox of those values (popup
  opens at once, choosing commits), a live value not in the list shows red
  ("Not one of …"). Works on arithmetic, bool (0/1) and enums (their integer);
  values compare with a 1e-6 relative tolerance (a float 0.1 is the combo's 0.1).
- `field[0]` reads as `field.[0]` (pin list parser only).
- `tools/toml2pins/toml2pins.py` (+ Turkish README, unittest): one-time
  conversion of the old `[[filters]]` TOML; warns about everything it can't
  carry over; `--fix-arrays` renames mistyped array names (similar, never the
  same index). `rpe_auto_pin_test` parses its sample output with the real
  parser (`RPE_SOURCE_DIR` compile definition).
- `rpe_pinned_shot` now uses `@` and a combo row and writes `<prefix>_combo.png`.
- Linux (GCC 13, Qt 5.15.13): 80/80; `python -m unittest discover -s tools/toml2pins/test` OK.
- Considered and dropped: reading TOML or YAML directly (Notepad users, a new
  dependency, the TOML has no component either); a `rpe_pinlist_check` CLI for
  VS Code (the widget's footer already reports errors on save).

## Done on branch `logger` (2026-12-15): `rpe::setLogHandler`

The user wants rpe's messages in their own spdlog-based logger. See
[logging.md](logging.md).
- `rpe/core/Log.h` in `rpe_core` (shared, so one handler for the app and its
  plugins): `setLogHandler`, `hasLogHandler`, `log`, `logf`, `logToQt`,
  `logLevelName`. `LogLevel` has spdlog's numbers (trace 0 … critical 5).
  Default: Info and up to Qt's log as "category: message", Trace/Debug dropped
  (so the old `qWarning`s still reach Qt and the tests that capture them).
  Thread-safe (handler held by `shared_ptr` under a mutex, called outside it);
  a throwing handler is caught; re-entrant logging goes to Qt.
- The seven `qWarning`s now go through it: `rpe.mirror` (5), `rpe.browser`,
  `rpe.settings`.
- `rpe.pinlist`: the widget logs its state (path, readable, content, lines
  that show nothing) once it has been stable for 1 s (`pinListLogTimer`), only
  what changed: file in use (info), unreadable (warning once) / readable again
  (info), lines read (info), malformed lines (warning each, max 20), lines that
  show nothing (debug only: at startup every line is one). New
  `pinListFileOk()`.
- `rpe_log_test` (+ `rpe_test_log_plugin` MODULE): API, default, throwing and
  re-entrant handlers, 8 threads x 2000 messages while swapping the handler, a
  handler replaced mid-call, a plugin sharing the handler, the mirror's warning
  from the simulation thread, every pin list case (transient delete during a
  save, ten quick saves, cap, startup before entities), settings save failure.
- Fix (user report: the exe crashed while closing once a plugin had set the
  handler): the handler slot was a static `shared_ptr` destroyed at exit,
  after the plugin was unloaded, calling into its unmapped code. The slot and
  its mutex are now never destroyed; `ScopedLogHandler` (RAII, restores the
  previous handler) for plugins. `rpe_log_unload_test` crashes (139) without
  the fix, passes with it.
- Fix (user report, next crash at exit, inside Qt5Core): the pinned
  properties' settings gave QSettings a `QStringLiteral` value. Qt keeps an INI
  file's contents in a cache until the process exits; the literal's text stays
  in the module that made it, so once the host unloaded its editor plugin, Qt
  read unmapped memory while cleaning up (`~QVariant` in Qt5Core's exit
  handlers). Every string given to QSettings is now a heap copy.
  `rpe_editor_unload_test` (rpe_gui inside a module that really unloads; on
  Linux that needs `-fno-gnu-unique` and exporting only the test's functions)
  crashes without the fix.
- Pinned properties after the user tried it: one-line pin list log, trace for
  lines no entity has, nothing logged while hidden (the change logged when
  shown); dim footer for "not found", "N malformed lines" apart; the "more"
  button's dots drawn; "…" (no value yet) dimmed with a tooltip; elided
  values whole in the tooltip; hidden widgets poll at 4 Hz (pinned properties
  and browser; a pinned widget never shown too).
- Review fixes (an agent's read-only review, each verified, regression tests
  in `testReviewFixes` / `rpe_log_test`): the producer resends values after
  any setPins / setAutoPins (a row made again stayed "…" forever); a value that
  arrives during an edit shows when the editor closes; a refused pin edit is
  echoed back; orphan values kept until their row comes; watch-only rules
  don't count toward the 2000-target cap (and the cap is warned once); tabs
  between options; nan/inf rejected; `decimals=` shown in the cell and used for
  the producer's dedup (`AutoPinRule::decimals`, `TypeRenderer::floatingText`);
  combo items labelled as the cell shows them (enum names); the footer keeps
  "not found" while the rules are on their way; tooltip capped at 25 lines;
  file watcher no longer postpones the reload while a folder stays busy;
  another file with the same content updates footer and log.
- **Big `@` blocks** (the user's list: ~350–400 lines under one `@`). Measured
  by `rpe_pin_scale_test` (400 lines × 2 entities = 800 rows, every value
  changing every frame, 150 other components; Release, 4 cores):
  - Before: sim-thread frame median 4.1 ms, max 10.4 ms. After: median
    ~1.2 ms, max ~6–7 ms (the 250 ms re-resolve). Callgrind of the pump:
    1987M → ~400M instructions for 40 frames.
  - `_resolveAutoPins`: rule → components (name match + field check) is
    cached in `_autoRuleComps`, rebuilt only when the rules or the component
    set / bridge registry change; a name shared by many lines is matched once.
    A resolve only walks entities (labels made once per entity).
  - Pin loop: dedup keys and RTTR property chains are kept per watched pin
    (`_watchedKeys`, `_watchedPaths`; `_readPinPath`), so a plain dotted path
    doesn't search properties by name each pump. `[i]` / `{name}` paths use
    `getValueByPath` as before. The channel takes the keys as made.
  - What is left: the value text (`summaryString` / number formatting) for the
    dedup, and the GUI poll (~3 ms for 800 changed values).
  - `RPE_SCALE_FRAMES=<n>` runs the test for a fixed number of frames
    (profiling).
- Not done (perf): the producer still mirrors pins while the widget is hidden
  (a channel pause flag); any target change rebuilds the whole tree
  (selection lost).
- Linux (GCC 13): 84/84. `rpe_log_test` clean under ThreadSanitizer;
  `rpe_log_test`, `rpe_log_unload_test`, `rpe_auto_pin_test`, `rpe_pinned_test`
  clean under ASan+UBSan (LSan: only Qt's offscreen plugin); after the
  perf change also `rpe_pin_scale_test`, `rpe_array_pin_test`,
  `rpe_named_element_test`, `rpe_plugin_reload_test`. Not built on Windows yet.
- The user fast-forwards `logger` onto `master` locally.

## Open / waiting on the user

1. **Try the pin list in the real app** (Windows): the host passes its file
   through `Settings::pinListFile`; check a plugin swap with file rows and
   session pins; convert the real TOML files with `toml2pins.py`. (The old "auto-pin rules gone after restart" report is moot:
   the rules are the file now.)
2. The RTTR type-identity problem on the MSVC 14.44 build (above), if the
   real app shows "double" too.
3. Delete the two merged branches (above) if the user confirms.
4. `reflect/`: the user integrates it from scratch, by
   [integration.md](../reflect/docs/integration.md). When it has settled, a **repository of its own (step 6)**:
   `git subtree split --prefix=reflect`.

5. The property grid shows the rows of a raw matrix (`double m[2][3]`) without their
   values, however it was registered; `double[3]` and `vector<vector<double>>` are fine.

## Working notes

- **Language and strings.**
  - The user writes in Turkish: reply in Turkish.
  - Library UI strings stay English.
  - Non-ASCII characters in C++ string literals must be `\uXXXX` escapes (MSVC).
- **Build and tests.**
  - Configure with CMake and pick flecs/rttr through FetchContent
    (`-DFETCHCONTENT_SOURCE_DIR_FLECS=…` for a local flecs checkout).
  - Every `rpe_*` executable is a test, except `*_shot` and `rpe_demo`.
  - Run the tests with `QT_QPA_PLATFORM=offscreen`. The suite is 84
    executables and should all pass.
  - Tests must not write to the user's settings. They point QSettings and
    `XDG_CONFIG_HOME` at temp directories; see `test/auto_pin_test.cpp`.
- **reflect tests:**
  `cmake -S reflect/test -B build-reflect -G Ninja -DCMAKE_PREFIX_PATH=<rttr install> -DFLECS_ROOT=<flecs> -DRPE_ROOT=$PWD && ninja -C build-reflect && ctest --test-dir build-reflect -j4`
  - This needs `libclang-dev` and an installed RTTR. Also run it with
    `-DCMAKE_BUILD_TYPE=Debug`: flecs only checks things like deleting a component in use
    without `NDEBUG`.
- **Screenshots:** `rpe_pinned_shot <prefix>` writes real renders of the
  watch list. Use `QT_SCALE_FACTOR=2` for crisp images.
- **Known pre-existing sanitizer note:** none left.
