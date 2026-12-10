# Development status / handoff

_Last updated: 2026-12-10 (pin list plan added)._ Read this first when picking the work up in a new
session.

## Branches

| Branch | State |
|---|---|
| `master` | Default and integration branch (`main` no longer exists). Has everything below. |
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

## Next: pin list redesign (agreed, not started)

Full plan and decisions: **[pin-list-plan.md](pin-list-plan.md)**. In short:
- a plain-text, technician-editable pin list file whose order is the display
  order, with `[Group]` headers and live reload;
- version-tolerant component matching that handles letters changing too;
- session pins that follow a replacement entity after a plugin swap;
- a menu cleanup; JSON and the rule dialog go away.

The user prefers to continue this on their **Windows** machine, with Claude Code
running there.

## Open / waiting on the user

1. **Auto-pin persistence fix in the real app (Windows).** Not confirmed yet.
   - The user should import their exported rules once with the new build, then
     restart.
   - If the rules still don't come back, ask for
     `pinWidget.settingsLocation()` and any
     `PinnedPropertiesWidget: could not save…` warning.
   - The host app does its own save/restore. It isn't known yet whether that
     goes through QSettings or its own file. If it uses its own INI,
     `setSettingsFile(thatIni)` keeps everything in one file.
   - If it uses neither, offer `saveState()` / `restoreState()` together with
     `setSettingsGroup("")`.
2. Possibly saving **hand-made pins** too. Offered, not decided.
3. Delete the two merged branches (above) if the user confirms.
4. On `reflectgen`, later (see `tools/reflectgen/NOTES-pinned-properties.md`):
   - `PROP(pin)` → default auto-pins fed to `setDefaultAutoPins`.
   - `PROP(label=…)` → display names in the grid and the watch list. Not wanted
     until reflection provides them.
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
  - Every `rpe_*` executable is a test, except `*_shot` and `rpe_demo`.
  - Run the tests with `QT_QPA_PLATFORM=offscreen`. The suite is 80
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
