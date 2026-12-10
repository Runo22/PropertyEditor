# PinnedPropertiesWidget — the cross-entity watch list

A pin is a **watch, not a local edit**: pinned properties keep following the
simulation and are shown together in one standalone widget, across any number
of entities and components, grouped by entity and component. The Value cell is
editable in place.

Two kinds of pin:

- **Hand-made pins** — one field of one entity, made from the property grid.
  They last for the session (entity ids aren't stable across runs).
- **Auto-pins** — rules like *"`FlightData.altitude` on every entity that has
  it"*. They don't name an entity, so they follow entities that are added later
  or removed and added again, and they are **kept across runs** automatically
  (see [Persistence](#persistence)).

Requires **mirror mode** — pinned values flow through the `EcsMirror` channel
(there is no producer to feed them in direct mode).

## Wiring (one call)

```cpp
rpe::PinnedPropertiesWidget pinWidget;        // standalone QWidget — host-owned
browser.setPinnedPropertiesWidget(&pinWidget);
myDock->addPage(&pinWidget);                  // put it anywhere (own dock page…)
pinWidget.setTitleVisible(false);             // the dock tab already titles it
```

That single call wires everything:

- the property tree's context menu gains **"Pin to watch list"** /
  **"Unpin from watch list"** — on values, and on whole arrays, structs and
  array elements too (see below) — and **"Pin on every entity (auto-pin)"** /
  **"Remove auto-pin (every entity)"** (on a pair component the auto-pin entry
  falls back to a hand-made pin),
- pinned rows of the current entity+component are tinted **teal** in the main
  tree (a local-edit draft's amber wins if both apply),
- the widget receives the mirror channel: values flow at ~30 Hz, edits go back
  to the simulation thread.

## Layout

A toolbar on top: a **filter** box (matches entity, component and field names;
a match on a group shows the whole group), the **view** selector and the
**Auto-pins…** button (the rule editor).

- **By entity** (default): entity header (`label` with its `#id` on the right)
  → component header → field rows with the value right next to the name. With
  one entity this costs a single header line; with two you just get two blocks.
- **Side by side**: one value column per entity, component header → field rows.
  Handy to compare two aircraft; entities without the field show nothing in
  that cell.

Order is stable: auto-pin rows follow the **rule order** (reorder in the rule
editor), hand-made pins come after them in the order they were made, entities
are sorted by name then id. Collapsed groups stay collapsed across updates.

Long names are shortened **from the left** (`…_1_12_FCS_16_1_T`) so the
distinguishing tail stays visible; the full name is in the tooltip. The
property column is resizable by dragging the header; its share of the width is
remembered (per view) and kept when the dock is resized. Rows from auto-pins
carry a small teal diamond.

## Auto-pins

A rule is `{component, field, entities}`:

| | matches | example |
|---|---|---|
| component | the component's name — scoped (`sim.FlightData`), C++ (`sim::FlightData`) or just the leaf (`FlightData`) | `ExtU_HURJET_*_T` |
| field | a field path as in the property grid | `altitude`, `gear.[0].load` |
| entities | the entity's label; empty = every entity | `Hurjet*` |

`*` and `?` wildcards, case-insensitive. A rule pins the field on **every**
entity that has a matching component whose type has that field (prefabs are
skipped). Rules are re-checked on the simulation side four times a second, so
new entities show up within ~250 ms; a removed entity's rows simply go away
(and come back when it does). At most 2000 rows are produced.

Make them from the property grid (*Pin on every entity (auto-pin)*), from a
pinned row's context menu, or in the **Auto-pins…** dialog (add / remove /
reorder, *Export…* / *Import…* to a JSON file to share a set). A field pinned
both by hand and by a rule shows once.

```cpp
pinWidget.setAutoPins({{"FlightData", "altitude", ""},
                       {"ExtU_HURJET_*_T", "dFlaperonR_deg", ""}});
pinWidget.addAutoPin({"Engine", "rpm", "Hurjet*"});
pinWidget.autoPins();                       // QVector<AutoPinRule>
pinWidget.removeAutoPin(0);
connect(&pinWidget, &rpe::PinnedPropertiesWidget::autoPinsChanged, …);
```

### Defaults from the application

`setDefaultAutoPins(rules)` gives the rules used **until the user changes
them** (e.g. fill it from your own settings struct at startup). Defaults are
never written to the settings, so updating them in a new build reaches users
who haven't touched their list; the dialog offers *Restore defaults*.

## Persistence

The widget saves itself — no wiring. Kept under the group
**`rpe/PinnedProperties`**:

- the auto-pin rules (written as soon as they change),
- the view mode and the property-column share.

Where it goes:

| Situation | Store |
|---|---|
| `setSettingsFile(path)` called | that file — e.g. the host's own INI; the host's keys are left alone |
| `QCoreApplication::organizationName()` set | the application's default `QSettings` (registry on Windows) |
| no organization name | an INI file of its own: `<AppConfigLocation>/rpe-pinned-properties.ini` (Windows: `%LOCALAPPDATA%\<app>\`) |

The last row exists because Qt's default `QSettings` can't store anything
without an organization name — on Windows nothing is written at all, silently.
`settingsLocation()` returns the path actually used; a failed save logs one
`qWarning`. The store is chosen when the state is loaded (at construction, or
by `setSettingsGroup` / `setSettingsFile`), and saves go to the same place.

If the host keeps its state in its own INI, one line puts the watch list in the
same file:

```cpp
pinWidget.setSettingsFile(QCoreApplication::applicationDirPath() + "/MyApp.ini");
```

`setSettingsGroup("other/group")` moves the group (e.g. two widgets),
`setSettingsGroup("")` turns it off. `saveState()` / `restoreState()` also give
the same state as a `QByteArray` (JSON) if the host prefers to store it itself.
Hand-made pins are not saved.

## Using the widget

- **Edit**: double-click the Value cell — you get the same type-specific editor
  as in the property grid (check box, spin box, combo, colour, file picker…).
  The editor is chosen from the property's **declared** type, so a pin is
  editable the moment it's created, before its first value arrives. The edit is
  applied sim-side, addressed to that pin's entity + component (with
  `ecs_modified_id`, so observers fire).
- **Read-only** leaves (no setter, `ReadOnly` hint, locked type — see
  [editor-hints](editor-hints.md#read-only-values)) never open an editor here
  either; they show the same faint lock and the reason in the tooltip.
- **Whole arrays / structs / elements** show a one-line summary of their content
  — `[1, 2, 3]`, `{speed, 4}`, `[{speed, 4}, {armor, 7}, … +12]` — that follows
  the content. They're read-only here (pin a field or element to edit it).
- **Array elements and map entries** (`items.[2].value`, `counts.[b]`) watch
  that index / key. When it isn't there any more — the array got shorter, the
  key was erased — the row shows a greyed **—** (no editor) instead of the last
  value, and the value comes back when the index / key does. The row is only
  removed when the component or the entity goes. An index pin follows the
  **slot**: after a reorder it shows whatever element is at that index now.
- **Unpin**: right-click → *Unpin*, *Remove auto-pin (every entity)*, or
  *Unpin all* (removes hand-made pins; auto-pins stay).
- While you are editing a cell, the live echo won't overwrite your typing.

## Host API

```cpp
pinWidget.pin(entityId, "EntityLabel", "game.Transform", "position.x");
pinWidget.unpin(entityId, "game.Transform", "position.x");
pinWidget.clearPins();
pinWidget.pins();                              // hand-made: QVector<MirrorChannel::PinKey>
pinWidget.pinnedPaths(entityId, component);    // QSet<QString>, both kinds — for tinting
pinWidget.autoPinnedPaths(entityId, component);
pinWidget.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
pinWidget.setToolbarVisible(false);
connect(&pinWidget, &rpe::PinnedPropertiesWidget::pinsChanged, …);
```

Driving it without a browser is also possible: `pinWidget.setMirror(&mirror)`
(or `setChannel(mirror.channel())`) plus the `pin()` calls above.

## Producer-side notes

Pins are mirrored every pump independently of the selection, deduplicated per
pin (unchanged values publish nothing), and their component resolution is
cached — a handful of pins adds no measurable per-frame cost. A whole-array pin
reads (copies) its array every pump, like any read of it; it's compared by its
summary, so only changes among the elements it shows are published. A missing
path is published once (`PinValue::missing`), not every pump. Auto-pin rules
are resolved to concrete pins producer-side (on a rule change, a resync and
every 250 ms; the component list is cached), then mirrored like hand-made pins.
Pin edits are
addressed explicitly (entity + component + path), so they work for entities
that are not selected anywhere.
