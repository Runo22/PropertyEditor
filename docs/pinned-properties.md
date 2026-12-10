# PinnedPropertiesWidget — the cross-entity watch list

A pin is a **watch, not a local edit**: pinned properties keep following the
simulation and are shown together in one standalone widget, across any number
of entities and components, grouped by entity and component. The Value cell is
editable in place.

Two kinds of pin:

- **The pin list file** — a plain text file, one `Component.field` per line,
  that a technician edits in Notepad. Each line shows the field on **every
  entity that has it**, so it follows entities that are added later or removed
  and added again. The file reloads by itself when it is saved; the app never
  writes it (see [The pin list file](#the-pin-list-file)).
- **Hand-made pins** — one field of one entity, made from the property grid.
  They last for the session (entity ids aren't stable across runs).

Requires **mirror mode** — pinned values flow through the `EcsMirror` channel
(there is no producer to feed them in direct mode).

## Wiring

```cpp
rpe::PinnedPropertiesWidget pinWidget;        // standalone QWidget — host-owned
browser.setPinnedPropertiesWidget(&pinWidget);
pinWidget.setPinListFile(mySettings.pinListFile); // e.g. "C:/MyApp/pins.txt"
myDock->addPage(&pinWidget);                  // put it anywhere (own dock page…)
pinWidget.setTitleVisible(false);             // the dock tab already titles it
```

`setPinnedPropertiesWidget` wires the rest:

- the property tree's context menu gains **"Pin to watch list"** /
  **"Unpin from watch list"** — on values, and on whole arrays, structs and
  array elements too (see below). A field that the pin list file already shows
  offers neither: it goes away by deleting its line in the file,
- pinned rows of the current entity+component are tinted **teal** in the main
  tree (a local-edit draft's amber wins if both apply),
- the widget receives the mirror channel: values flow at ~30 Hz, edits go back
  to the simulation thread.

## Layout

A toolbar on top: a **filter** box (matches entity, component and field names;
a match on a group shows the whole group) and the **view** selector.

- **By entity** (default): entity header (`label` with its `#id` on the right)
  → component header → field rows with the value right next to the name. With
  one entity this costs a single header line; with two you just get two blocks.
- **Side by side**: one value column per entity, component header → field rows.
  Handy to compare two aircraft; entities without the field show nothing in
  that cell.

Order is stable: rows from the file follow the **file order**, hand-made pins
come after them in the order they were made, entities are sorted by name then
id. Collapsed groups stay collapsed across updates.

Long names are shortened **from the left** (`…_1_12_FCS_16_1_T`) so the
distinguishing tail stays visible; the full name is in the tooltip. The
property column is resizable by dragging the header; its share of the width is
remembered (per view) and kept when the dock is resized. Rows from the file
carry a small teal diamond, and their tooltip names the file line.

A footer under the list reads **"N lines not found"** when lines match nothing
(a typo, a component no entity has, a field the component doesn't have, or a
line that isn't `Component.field`); its tooltip lists the line numbers and
text. It reads **"Pin list file not found"** when the file can't be read.

## The pin list file

```
# Pinned properties: one per line, shown in this order.
# Lines starting with # are comments. [Title] starts a group.

[Flight]
FlightData.altitude
FlightData.mach
FlightData.calibrated_airspeed

[Controls]
ControlOutputs_V1_12.aileron_left_deg
ExtU_ModelA_*_T.flap_deg
```

| | |
|---|---|
| `Component.field` | the component is the text before the first `.`; the field is the rest, in property-grid path syntax (`gear.[0].load`) |
| component name | the leaf (`FlightData`) is normally enough; a scoped name uses `::` (`sim::FlightData.altitude`); `*` and `?` wildcards, case-insensitive |
| `[Title]` | starts a group (shown as group headers in a later version) |
| `#` | a comment, also after an entry |
| blank lines | ignored |

A line shows the field on **every** entity that has a matching component whose
type has that field (prefabs are skipped). Lines are re-checked on the
simulation side four times a second, so new entities show up within ~250 ms; a
removed entity's rows simply go away (and come back when it does). At most 2000
rows are produced. The same field written twice shows once.

The file is read when `setPinListFile(path)` is called and again whenever it
changes on disk — also when an editor saves by writing a new file and renaming
it over the old one, and when the file is created after the call. Deleting the
file removes its rows. `reloadPinList()` forces a read.

```cpp
pinWidget.setPinListFile("C:/MyApp/pins.txt");
pinWidget.pinListFile();
pinWidget.pinListEntries();          // QVector<PinListEntry>: line, text, group, component, field
pinWidget.unmatchedPinListLines();   // the lines the footer reports
rpe::PinnedPropertiesWidget::parsePinList(text);  // the parser on its own
connect(&pinWidget, &rpe::PinnedPropertiesWidget::pinListChanged, …);
```

## Persistence

The widget saves its view itself — no wiring. Kept under the group
**`rpe/PinnedProperties`**: the view mode and the property-column share. The
pinned fields are not kept here: the pin list file is the list.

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
- **Unpin**: right-click → *Unpin*, or *Unpin all* (removes hand-made pins;
  the pin list file's rows stay). A row from the file has no *Unpin*: delete
  its line in the file.
- While you are editing a cell, the live echo won't overwrite your typing.

## Host API

```cpp
pinWidget.pin(entityId, "EntityLabel", "game.Transform", "position.x");
pinWidget.unpin(entityId, "game.Transform", "position.x");
pinWidget.clearPins();
pinWidget.pins();                              // hand-made: QVector<MirrorChannel::PinKey>
pinWidget.pinnedPaths(entityId, component);    // QSet<QString>, both kinds — for tinting
pinWidget.pinListPaths(entityId, component);   // only the file's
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
path is published once (`PinValue::missing`), not every pump. The pin list
file's lines are sent to the producer as rules (`MirrorChannel::AutoPinRule`)
and resolved to concrete pins producer-side (on a rule change, a resync and
every 250 ms; the component list is cached), then mirrored like hand-made pins.
Pin edits are
addressed explicitly (entity + component + path), so they work for entities
that are not selected anywhere.
