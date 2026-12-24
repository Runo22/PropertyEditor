# Development status / handoff

_Last updated: 2026-12-24 (review of the whole repo on branch `claude/vigilant-knuth-x82dhh`: value safety, component identity, mirror handover, shared RTTR; then units, sections, enum labels, paused hidden pins)._ Read this first when picking the work up in a new
session.

## Branches

| Branch | State |
|---|---|
| `master` | Default and integration branch (`main` no longer exists). Has everything below. |
| `claude/vigilant-knuth-x82dhh` | `master` + the 2026-12-24 review and the display hints (below). Not merged yet; the user builds it on Windows first. |
| `reflectgen` | `master` + the reflection generator (`tools/reflectgen`). Kept in sync by merging `master` into it. |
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
  **Cause: RTTR was linked statically**, see "Shared RTTR" in the 2026-12-24
  section; to be confirmed on Windows.
  Cause found: `rttr::type::get<double>()` in a test executable doesn't
  compare equal to the one in the library, so `TypeRenderer::toDisplayString`
  shows the type name ("double") instead of the value. The mirror deduplicates
  pinned values by that text, so on this build **pinned values stop updating
  after the first one**. Value checks in the tests that compare against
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
- Not done (perf): any target change rebuilds the whole tree (the selected row
  is selected again). (The producer mirroring pins for a hidden widget: done
  2026-12-24, below.)
- Linux (GCC 13): 84/84. `rpe_log_test` clean under ThreadSanitizer;
  `rpe_log_test`, `rpe_log_unload_test`, `rpe_auto_pin_test`, `rpe_pinned_test`
  clean under ASan+UBSan (LSan: only Qt's offscreen plugin); after the
  perf change also `rpe_pin_scale_test`, `rpe_array_pin_test`,
  `rpe_named_element_test`, `rpe_plugin_reload_test`. Not built on Windows yet.
- The user fast-forwards `logger` onto `master` locally.

## Done: review of the whole repo (2026-12-24)

Asked for by the user ("look for what the earlier work missed"). Each bug was
shown by a test that fails on the old code first. New tests:
`rpe_value_safety_test`, `rpe_component_identity_test`,
`rpe_mirror_handover_test`, `rpe_pinned_view_test`.

- **Shared RTTR** (`RPE_RTTR_SHARED`, default `ON`). `rpe_core` is a shared
  library but linked RTTR statically, so on Windows the executable and each DLL
  had a type registry of its own. That explains the 40 failing tests, "double"
  instead of values and the frozen pinned values (above).
  - Reproduced on Linux with Windows-like symbol rules (`-fno-gnu-unique`,
    `-Wl,--exclude-libs,ALL -Wl,-Bsymbolic`): static RTTR crashes the same two
    tests; shared RTTR passes all 85. **Not tried on Windows yet.**
  - `rttr_core.dll` must now be shipped beside `rpe_core.dll`.
  - An RTTR target defined by the host application is used as it is. If that
    one is static, `checkTypeRegistry()` reports `rttr-split` and the browser
    logs an error once.
- **Values.** A number that doesn't fit its field is refused, not wrapped; spin
  boxes stop at the type's range; a flags editor keeps bits it has no name for;
  a type that contains itself (list / tree node) no longer recurses forever;
  a map key with a dot in it is one step of a path; null pointers are safe.
- **Which component.** Two components with the same short name: remove, delete
  confirmation, reselect and the required-component filter go by the full path.
  A component larger than the type its name leads to isn't bound (it would be
  read past its end); logged once as `rpe.bridge`.
- **Mirror.** `setMirror()` with a mirror that is then destroyed no longer
  crashes; switching to another mirror / world / none clears the panels and
  stops the old producer's work; a re-attached mirror sends its lists again; a
  value that can't be read any more (null pointer, map key gone) blanks its row.
- **Grid and lists.** Clearing the property filter puts every row back as it
  was; a named element's other fields stay live while filtering; the component
  filter finds a namespace, the entity filter an `#id`; the trash icon is
  readable on the selected row; "Unfreeze all" in the menu is enabled only when
  something is frozen.
- **Pinned properties.** The selected row survives a rebuild; the filter opens
  closed groups that have a match and closes them again after.
- **Log.** `ScopedLogHandler`s that end out of order never bring back an
  unloaded plugin's handler.
- Sample names in `rpe_pinned_shot` and the docs made generic.
- Checked on Linux (GCC 13, Qt 5.15): 85/85 in Release and under ASan+UBSan; the
  mirror, pin, search and log tests under ThreadSanitizer report nothing in rpe
  (two reports are inside flecs 4.2.0, `flecs_worker` against
  `flecs_suspend_readonly`, when a component is registered right after
  `set_threads`). Not checked: Windows, the real app.

## Done: units, sections, enum labels, small numbers, paused pins (2026-12-24)

The three questions left by the review, all approved by the user. User docs:
[editor-hints.md](editor-hints.md#units). New tests: `rpe_display_hints_test`,
`rpe_hidden_pins_test`; `rpe_feature_shot` writes `<prefix>_hints.png` and
`_hints_dark.png`.

- **`hint::Units`, `hint::Category`, `"<Enumerator>.DisplayName"` / `".Tooltip"`**
  (EXPANSION.md §2.1–2.3). Decisions:
  - All display only. Paths, pins, the pin list and "Copy value" don't change; the
    filter searches the number without its unit. `TypeRenderer::keyString` is the
    text that identifies a value (map keys, element names), `toDisplayString` the
    one people read.
  - A section is a synthetic `PropertyNode` (`isCategory()`); its path (with a
    `0x1E` character) only identifies the row for expand / collapse. Code that
    walks a struct's fields uses `PropertyNode::eachField`, which looks through
    sections. A type without categories has exactly the tree it had.
  - The enum keys are string literals on purpose: RTTR compares those by text (a
    probe confirmed it), only `const char*` constants by address.
- **Small numbers.** `0.0002` showed as `0`. A value below the last shown digit gets
  up to 6 decimals, in the grid, the pinned properties and the spin boxes (which
  round to what they show, so Enter without a change writes nothing).
  `floatingText` / `decimals=` / a `Decimals` hint are kept to exactly.
- **Hidden pinned properties** pause the values (`MirrorChannel::setPinValuesPaused`,
  tied to the `setPins` generation): the producer reads none, but still follows
  rules, replacements and pin edits. Shown again, all of them are sent; what isn't
  confirmed within 1 s (simulation standing still) becomes "…".
- **Found on the way:** `long` / `unsigned long` fields on Windows (`long long` on
  Linux) showed their type's name instead of the value, since RTTR's converter
  knows only one of the two 64-bit spellings, and an edit of such a field was
  dropped as "unchanged" — `TypeRenderer::toDouble`, `bridge::coerce`; also
  `long double`. An enum value no enumerator has showed the
  type's name too, the same for each, so the mirror missed changes between them:
  now its number.
  And a pinned-properties window destroyed while visible touched its own members
  after their destruction (found by UBSan).
- `rpe_demo` shows units, sections and enum labels.
- Checked on Linux (GCC 13, Qt 5.15): 87/87 in Release and under ASan+UBSan; the
  pin, mirror, hints and log tests clean under ThreadSanitizer. Not checked:
  Windows, the real app.

## Open / waiting on the user

1. **Try the pin list in the real app** (Windows): the host passes its file
   through `Settings::pinListFile`; check a plugin swap with file rows and
   session pins; convert the real TOML files with `toml2pins.py`. (The old "auto-pin rules gone after restart" report is moot:
   the rules are the file now.)
2. **Build on Windows with the shared RTTR** (the new default) and run the
   tests (87): the 40 failures should be gone. If the real app defines its own RTTR
   target, it must be the shared one too.
3. Delete the two merged branches (above) if the user confirms.
4. On `reflectgen`, later (see `tools/reflectgen/NOTES-pinned-properties.md`):
   - `PROP(pin)` was to feed `setDefaultAutoPins`, which is gone: the pin list
     file replaces it.
   - `PROP(label=…)` / min / max → RTTR hint metadata, which the grid and now
     the watch list already read. Not wanted until reflection provides them.
   - The Windows/MSVC reflectgen workflow hasn't been re-run since the flecs
     4.2 change.

## Working notes

- **Language and strings.**
  - The user writes in Turkish: reply in Turkish.
  - Library UI strings stay English.
  - Non-ASCII characters in C++ string literals must be `\uXXXX` escapes (MSVC).
- **Build and tests.**
  - Configure with CMake and pick flecs/rttr through FetchContent
    (`-DFETCHCONTENT_SOURCE_DIR_FLECS=…` for a local flecs checkout).
  - Every `rpe_*` executable is a test, except `*_shot`, `rpe_demo`,
    `rpe_makeicons`, `rpe_screenshot` and `rpe_mirror_bench`.
  - Run the tests with `QT_QPA_PLATFORM=offscreen`. The suite is 87
    executables and should all pass.
  - Tests must not write to the user's settings. They point QSettings and
    `XDG_CONFIG_HOME` at temp directories; see `test/auto_pin_test.cpp`.
- **reflectgen tests:**
  `cmake -S tools/reflectgen/test -B build-rg -G Ninja -DCMAKE_PREFIX_PATH=<rttr install> -DFLECS_ROOT=<flecs> -DRPE_ROOT=$PWD && ninja -C build-rg && ctest --test-dir build-rg`
  - This needs the libclang dev headers (`libclang-18-dev`) and an installed
    RTTR.
- **Screenshots:** `rpe_pinned_shot <prefix>` writes real renders of the
  watch list. Use `QT_SCALE_FACTOR=2` for crisp images.
- **Known pre-existing sanitizer note:** none left.
