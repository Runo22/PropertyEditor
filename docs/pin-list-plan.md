# Pin list redesign — agreed plan

Status: **design agreed with the user on 2026-12-10. Steps 1–7 implemented and
tested on Windows the same day** (plus display names and limits in the file,
see "Added after the plan"). What's left: trying it in the real app.
The user-facing description is [pinned-properties.md](pinned-properties.md).
Work on it on the user's Windows machine (real app, MSVC, real plugin swap); see
"Windows notes" at the end.

## Why

The current auto-pin design (see [pinned-properties.md](pinned-properties.md)) has
several problems:

- The rule order is set with ▲▼ in a dialog and kept in QSettings. A technician
  can't fill that in from a list.
- Export and import use JSON, which people find hard to read and edit.
- The menu shows four different pin entries, plus "Local edit (freeze live
  value)". The user finds them confusing.
- Version changes in component names hide fields. A `*` pattern needs
  hand-written rules.

No editor inside the app: the user and I agree that's the wrong tool for this.

## 1. The pin list file (permanent pins)

The file is plain text and the technician edits it in Notepad. Its order is the
order shown on screen.

```
# Pinned properties: one per line, shown in this order.
# Lines starting with # are comments. [Title] starts a group.

[Flight]
FlightData.altitude
FlightData.mach
FlightData.calibrated_airspeed

[Controls]
ControlOutputs_V1_12.aileron_left_deg
ControlOutputs_V1_12.aileron_right_deg
*.trim_deg
```

- **Syntax:** one line is `Component.field`.
  - The component is the text before the first `.`.
  - The field is the rest, using property-grid path syntax: `gear.[0].load`
    works.
  - A scoped component name uses `::`, as in `sim::FlightData.altitude`. The
    leaf name alone is normally enough.
- **Comments and groups:** `#` starts a comment. `[Title]` starts a group; the
  group header is shown in the widget. Blank lines are ignored.
- **Matching is entity-independent.** Whichever entity has the component and
  field shows it; lines that match nothing are **not shown**. There is no
  per-line entity filter (decided: not needed).
- **Not-found feedback:** a small footer reads "N lines not found". Its tooltip
  lists the line numbers and text, so typos can be found.
- **Live reload:** the file reloads by itself when it is saved. Use
  `QFileSystemWatcher`, and re-add the path after each change: editors often
  save by replacing the file.
- **JSON goes away.** Export/import, the rule dialog and `autoPinsToJson` /
  `autoPinsFromJson` are all removed. QSettings keeps only the view mode, the
  column split and the file path chosen in the widget.

### Version-tolerant component matching (the "ortak payda")

Model and version parts of component names change between builds, and **letters
change too**, not only digits. Example shape: `ExtU_<model>_<version>_T` stays
`ExtU_…_T`. Digit-blind matching is therefore not enough. Rule, applied **per
entity**:

1. **Exact:** the component's leaf, full path or C++ name equals the written
   name. If found on this entity, use it and stop.
2. **Similar name:** only among this entity's components **whose type has the
   field**:
   - Split names on `_`, `.` and `::`.
   - A candidate must have the **same first token and the same last token** as
     the written name (`ExtU…T` matches `ExtU…T`, never `ExtY…T`).
   - If more than one candidate is left, take the one with the longest common
     prefix plus suffix.
   - If there is still a tie, show all of them.
3. **Explicit `*` / `?`** wildcards keep working as they do today. They are
   still matched by `MirrorChannel::AutoPinRule::matches`.

Because the field must exist in the candidate, step 2 is safe. Because step 1
wins, `Engine1` never picks up `Engine2`. Resolution stays on the producer side
in `EcsMirror::_resolveAutoPins`; extend it with step 2. The type field check is
already there (`hasField`).

### Where the file comes from

- **Widget API:** `PinnedPropertiesWidget::setPinListFile(path)`, plus a
  `pinListFile()` getter.
- **Host settings:** add `EntityComponentBrowser::Settings::pinListFile`. The
  user feeds their own settings struct through this. The browser forwards it to
  the attached widget.
- **In the widget, not prominent:** a small "⋯" toolbar button with a menu:
  - **Open in editor**: `QDesktopServices::openUrl`, so Notepad.
  - **Choose file…**
  - **Reload**
  - **Use default**: back to the host's path.
- **Precedence:** the path chosen in the widget is saved in QSettings
  (`rpe/PinnedProperties/pinListFile`) and wins over the host's path. The host's
  path is the default.

## 2. Session pins (this run only)

- **Pin:** right-click → **Pin** pins the field on the **clicked entity**. The
  pin is kept until the app closes and is shown in a "Session" group at the
  bottom, in pinning order.
- **Follow a replacement:** when the pinned entity is deleted and another one
  comes in its place, the pin moves to it. This happens on a plugin "remove and
  insert another plane": the new entity has a different name and model number
  but the same kind of components. Proposal:
  - Keep a dead pin as "waiting" (hidden).
  - The first entity created after that which has the component (same matching
    as above, steps 1–2) and the field takes the pin over.
  - Today dead pins are just unpinned (`MirrorChannel` dead-pin reporting), so
    this needs a waiting list. The producer could resolve a waiting pin like a
    one-shot rule. "Newest entity wins" picks the replacement.
- **Copy line for pin list:** copies `Leaf.field`. The technician pastes it
  into the file. **The app never writes the file.**

## 3. Menu cleanup (property grid and widget)

```
Copy value
Copy name
Copy "name = value"
─────────
Freeze value              (was "Local edit (freeze live value)")
Back to live value        (was "Reset to live")
─────────
Pin / Unpin               (replaces: Pin to watch list, Unpin from watch list,
                                     Pin on every entity (auto-pin),
                                     Remove auto-pin (every entity))
Copy line for pin list
─────────
Unfreeze all              (was "Reset All"; also the toolbar's "Reset" button)
```

- **Rows that come from the file:** no Unpin. Show a tooltip saying the row
  comes from the pin list file, line N.
- **UI strings stay English.**

## 4. Layout

- **Groups:** `[Title]` groups replace the component headers. The component
  name moves to the row tooltip.
- **By entity:** entity → group → field.
- **Side by side:** group → field, with one value column per entity.
- **Order:** the file order. A field with no group goes before the first
  `[Title]`. "Session" comes last.
- **Unchanged:** the existing teal diamond, left-elision, column split and
  filter.

## 5. Cleanup that comes with it

- **No real project or model names** (e.g. aircraft model names) in examples,
  docs, tests, screenshots or UI text. Removed from all of them.
- **Docs and tests:**
  - Update `docs/pinned-properties.md`.
  - Rewrite the persistence tests: the file and its path are kept, not rules.
  - Add tests for the parser, not-found reporting, live reload, similar-name
    matching (letters and digits changing) and the session pin following a
    replacement entity.

## Added after the plan (agreed 2026-12-10)

- **Display name and limits in the file:** `Component.field | Display name |
  min=… max=… step=… decimals=…`. Both columns optional. The editor keeps to
  the limits; a live value outside min/max shows red. A decimal comma works.
- **RTTR metadata as fallback:** `rpe::hint::Label / Min / Max / Step /
  Decimals` on the property are used where the line says nothing (the user
  has none today, may add them later). The file wins.
- **`#` comments** only at a line start or after a space and followed by a
  space, so `Engine #1` can be a name.

## Steps (all done)

1. File format and parser, `setPinListFile`, live reload, not-found footer.
   Remove the dialog and JSON. **Done.**
   The grid's "Pin on every entity" / "Remove auto-pin" entries are switched
   off by `EntityComponentBrowser`; a field the file shows offers no pin entry.
2. Similar-name matching in `_resolveAutoPins`. **Done.**
3. Group headers and order in both views. **Done.**
4. Session pins with replacement-following. **Done** (watch-only "family"
   rules; rule lists carry a generation so stale answers are ignored).
5. Menu cleanup, plus "Copy line for pin list". **Done.**
6. The `Settings::pinListFile` hook, the "⋯" menu, and QSettings for the
   chosen path. **Done.**
7. Docs, tests and screenshots; remove the real model names. **Done.**

## Windows notes

- **Build:** MSVC plus Qt 5.15 (msvc2019_64). With FetchContent, CMake fetches
  RTTR and flecs (4.2.0 by default). Non-ASCII characters in C++ literals must
  be written as `\uXXXX`.
- **Tests:** every `rpe_*.exe` except `*_shot` and `rpe_demo`. Run them with
  `QT_QPA_PLATFORM=offscreen` (the qoffscreen plugin ships with Qt5). Expect
  80/80. Tests point QSettings at a temp directory; keep it that way.
- **Real-app check (still to do):** the plugin swap — remove one plane and
  insert another, and check that file pins and session pins follow.
