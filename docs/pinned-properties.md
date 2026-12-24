# PinnedPropertiesWidget — the cross-entity watch list

A pin is a **watch, not a local edit**: pinned properties keep following the
simulation and are shown together in one standalone widget, across any number
of entities and components. The Value cell is editable in place.

Two kinds of pin:

- **The pin list file** — a plain text file, one `Component.field` per line
  (optionally with a display name and a min/max), that a technician edits in
  Notepad. Each line shows the field on **every entity that has it**, so it
  follows entities that are added later or removed and added again, and
  components whose name changed with a model version. The file reloads by
  itself when it is saved; the app never writes it (see
  [The pin list file](#the-pin-list-file)).
- **Session pins** — one field of one entity, pinned from the property grid.
  They last until the app closes, sit in a **Session** group at the bottom,
  and move to a replacement entity when theirs is deleted (see
  [Session pins](#session-pins)).

Requires **mirror mode** — pinned values flow through the `EcsMirror` channel
(there is no producer to feed them in direct mode).

## Wiring

```cpp
rpe::PinnedPropertiesWidget pinWidget;        // standalone QWidget — host-owned
auto s = browser.settings();
s.pinListFile = "C:/MyApp/pins.txt";          // the host's default pin list file
browser.setSettings(s);
browser.setPinnedPropertiesWidget(&pinWidget);
myDock->addPage(&pinWidget);                  // put it anywhere (own dock page…)
pinWidget.setTitleVisible(false);             // the dock tab already titles it
```

(Without a browser: `pinWidget.setPinListFile(path)`.)

`setPinnedPropertiesWidget` wires the rest:

- the property grid's context menu gains **Pin** / **Unpin** — on values, and
  on whole arrays, structs and array elements too — and **Copy line for pin
  list**, which puts `Component.field` on the clipboard, ready to paste into
  the file. A field the pin list file already shows offers neither Pin nor
  Unpin: it goes away by deleting its line in the file,
- pinned rows of the current entity+component are tinted **teal** in the main
  tree (a frozen value's amber wins if both apply),
- the widget receives the mirror channel: values flow at ~30 Hz, edits go back
  to the simulation thread.

The grid's menu, for reference: *Copy value*, *Copy name*, *Copy "name =
value"* · *Freeze value* / *Back to live value* · *Pin* / *Unpin*, *Copy line
for pin list* · *Unfreeze all* (the toolbar's **Unfreeze all** button does the
same; it shows only while something is frozen).

## Layout

A toolbar on top: a **filter** box (matches names, components and entities; a
match on a group shows the whole group), the **view** selector and the **⋯**
pin list file menu.

- **By entity** (default): entity header (`label` with its `#id` on the right)
  → group → field rows with the value right next to the name.
- **Side by side**: group → field rows, one value column per entity. Handy to
  compare two aircraft; entities without the field show nothing in that cell.
  One row per file line, also when the entities have different versions of
  the component.

Groups are the file's `[Title]`s, in file order. Lines before the first
`[Title]` have no group and come first; session pins come last, in **Session**.
Rows follow the **file order**; session pins the order they were made;
entities are sorted by name then id. Collapsed groups stay collapsed; while
filtering, a group with a match opens, and closes again when the filter is
cleared. The selected row stays selected when entities come and go.

The Property column shows the line's display name, else the property's RTTR
`Label` hint, else the field path. The tooltip has the full
`Component.field` and where the row comes from (the file line, or "Session
pin"). Rows from the file carry a small teal diamond. A live value outside its
min/max shows **red**, with the range in the tooltip.

Long names are shortened **from the left** (`…_V_1_12_Unit_1_T`) so the
distinguishing tail stays visible. The property column is resizable; its share
of the width is remembered (per view).

A footer under the list reads **"N malformed lines"** (a line that can't be
read) and **"Pin list file not found"** in the normal text colour: those need
fixing. **"N lines not found"** (a typo, a component no entity has now, a field
the component doesn't have) and "N session pins waiting for their entity" (see
below) are dimmed: with entities coming and going they are often there. The
tooltip lists the lines (at most 25) with, for a malformed line, what's wrong.
The same problems go to the log (`rpe.pinlist`, see [logging](logging.md)):
an unreadable file and malformed lines as warnings, once each time they
change; lines that show nothing only at trace level. `pinListFileOk()` tells
whether the file can be read.

A value cell shows **"…"** (dimmed, "No value yet" in its tooltip) until the
simulation sends the first value, and **"—"** while the field isn't there (an
index past the end). A value cut short by a narrow column shows whole in its
tooltip.

## The pin list file

```
# Pinned properties: one per line, shown in this order.
# Lines starting with # are comments. [Title] starts a group.

[Flight]
FlightData.altitude            | Altitude
FlightData.mach
FlightData.calibrated_airspeed | Airspeed (kt) | min=0 max=450

[Controls]
ExtU_ModelA_V_1_12_T.flap_deg  | Flaps | min=-5 max=40 step=0.5
ExtU_ModelA_V_1_12_T.engine[0].n1 | Engine #1 N1 | max=105 decimals=1
```

Most fields of a page usually live in one component. An `@` line names it
once, and the lines below name only the field:

```
@ ExtU_ModelA_*_T

[Inputs]
master_switch | combo=0,1
sensor_noise  | min=-1e4 max=1e4 step=0.1 precision=1
friction_pct  | Friction | min=0 max=1
enabledFlags
enabledFlags[0] | Hinge | combo=0,1
```

A line is up to three columns separated by `|`:

| Column | |
|---|---|
| `Component.field` | the component is the text before the first `.`; the field is the rest, in property-grid path syntax (`gear.[0].load`; `gear[0].load` reads the same). The leaf name (`FlightData`) is normally enough; a scoped name uses `::` (`sim::FlightData.altitude`); `*` and `?` wildcards; case-insensitive. Under an `@` line: only the field |
| display name | optional: shown instead of the field name (or its RTTR `Label`) |
| options | optional, separated by spaces (or tabs): `min=` `max=` `step=` `decimals=` (`precision=` is the same) and `combo=0,1,2`. Spaces around `=` and a decimal comma (`min=-0,5`) are fine |

With **two** columns, the second is the options when every word in it is
`key=value` (`field | min=0 max=1`), else the name. With three, the second is
always the name (`field | a=b |` keeps `a=b` as a name).

| Option | |
|---|---|
| `min` `max` | the editor keeps to them; a live value outside shows **red**, with the range in the tooltip |
| `step` `decimals` / `precision` | the spin box's step and decimals; `decimals` also how many the cell shows for a float / double (trailing zeros dropped), and a change at that precision is sent even past the display's usual 3 |
| `combo=0,1,2` | the editor is a list of these values (double-click, choose: it's written). Numbers only; a value that isn't one of them shows red ("Not one of 0, 1, 2") and opens with none chosen. Works on numbers, `bool` (0 / 1 = false / true) and enums (their integer); the list shows them as the cell does (`false`, an enum's name). The comma separates the values, so there is no decimal comma here: `combo=0.5,1` |

| Other lines | |
|---|---|
| `@ Component` | the component of the lines below, up to the next `@` line (a `[Title]` doesn't end it). `*` / `?` work: `@ ExtU_ModelA_*_T` follows every model version. A bare `@` ends it |
| `[Title]` | starts a group |
| `#` | a comment: at the start of a line, or after a space and followed by a space — so `Engine #1` stays a name |
| blank lines | ignored |

Under an `@` line:

- a dotted line is a nested field (`gear.load`), *unless* its first part
  matches the `@` component: `ExtU_ModelA_V_1_12_T.flap_deg`, pasted from
  *Copy line for pin list*, keeps its own component. A pasted line of
  **another** component is read as a field and reported as not found: put it
  above the `@`, or after a bare `@`;
- under `@ *` every line is a field (`*` matches any first part);
- a malformed `@` line (a space, `|` or `.` in it) is reported and ends the
  block, so its lines are reported too rather than read with the wrong
  component.

Where the file says nothing, the property's RTTR hints are used
(`rpe::hint::Label`, `Min`, `Max`, `Step`, `Decimals`, and `Units` after the value; see
[editor-hints](editor-hints.md)). The file wins.

A malformed line (not `Component.field`, an unknown option, a number that
isn't one, `min` above `max`, an empty `combo=`, more than three columns)
shows nothing and is reported in the footer with the reason.

**From a TOML filter file:** `tools/toml2pins/toml2pins.py` converts the old
`[[filters]]` layout once (see its README).

**Which entities.** A line shows the field on **every** entity that has a
matching component whose type has that field (prefabs are skipped):

1. an entity with the component **by that name** shows it;
2. an entity without it, but with a component of a **similar name** — the
   same first and last part when split on `_`, `.` and `::`, at least two
   parts, and the field exists — shows that one: the most similar name (most
   characters in common at the start and the end), all of the equally similar
   ones on a tie. So `ExtU_ModelA_V_1_12_T.flap_deg` also shows
   `ExtU_ModelA_V_1_13_T.flap_deg` on an aircraft of the newer model, and the
   file need not change when the model is updated;
3. a line with `*` / `?` matches only by pattern.

Lines are re-checked on the simulation side four times a second, so new
entities show up within ~250 ms; a removed entity's rows go away (and come
back when it does). At most 2000 rows are produced. The same field written
twice shows once (with the first line's name and limits).

**Which file.** The host gives one (`Settings::pinListFile`, or
`setPinListFile`). The **⋯** menu: *Open in editor* (the system's editor for
`.txt`), *Choose file…* (another file — remembered across runs, it wins over
the host's), *Reload*, *Use default* (back to the host's), and the path in
use. The file is read again whenever it changes on disk — also when an editor
saves by writing a new file and renaming it over the old one, and when the
file is created later. Deleting it removes its rows.

```cpp
pinWidget.setPinListFile("C:/MyApp/pins.txt");    // the host's
pinWidget.setUserPinListFile(path);               // "Choose file…" ("" = Use default)
pinWidget.pinListFile();                          // the one in use
pinWidget.pinListEntries();          // QVector<PinListEntry>: line, text, group, component, field, name, min, max, …
pinWidget.unmatchedPinListLines();   // the lines the footer reports
rpe::PinnedPropertiesWidget::parsePinList(text);  // the parser on its own
rpe::PinnedPropertiesWidget::pinListLine(component, path); // "Leaf.path"
connect(&pinWidget, &rpe::PinnedPropertiesWidget::pinListChanged, …);
```

## Session pins

*Pin* in the property grid pins that field of that entity for the session.
When the entity is deleted, the pin isn't dropped: it **waits** (hidden; the
footer counts it) and moves to the next entity **created** with a component of
the same kind (same name or a similar one, as above) that has the field — a
plugin removing one aircraft and inserting another, with another name and
model number, keeps the pin. Entities that already existed when it was pinned
don't take it; if several new ones come at once, the newest does. A pin on a
pair has no name to match and simply goes. *Unpin all session pins* removes
them all, waiting ones included.

## Persistence

The widget saves its state itself — no wiring. Kept under the group
**`rpe/PinnedProperties`**: the view mode, the property-column share and the
file chosen in the ⋯ menu (`pinListFile`, only when one was chosen). The
pinned fields are not kept here: the pin list file is the list, and session
pins last for the session.

Where it goes:

| Situation | Store |
|---|---|
| `setSettingsFile(path)` called | that file — e.g. the host's own INI; the host's keys are left alone |
| `QCoreApplication::organizationName()` set | the application's default `QSettings` (registry on Windows) |
| no organization name | an INI file of its own: `<AppConfigLocation>/rpe-pinned-properties.ini` (Windows: `%LOCALAPPDATA%\<app>\`) |

The last row exists because Qt's default `QSettings` can't store anything
without an organization name — on Windows nothing is written at all, silently.
`settingsLocation()` returns the path actually used; a failed save logs one
`qWarning`. `setSettingsGroup("other/group")` moves the group,
`setSettingsGroup("")` turns it off. `saveState()` / `restoreState()` give the
same state as a `QByteArray` (JSON).

## Using the widget

- **Edit**: double-click the Value cell — the same type-specific editor as in
  the property grid (check box, spin box, combo, colour, file picker…), with
  the line's limits (else the RTTR hints). The editor is chosen from the
  property's **declared** type, so a pin is editable the moment it's created.
  The edit is applied sim-side, addressed to that row's entity + component
  (with `ecs_modified_id`, so observers fire).
- **combo=…** lines open a list of their values instead; choosing one writes
  it at once (choosing the value it opened at writes nothing).
- **Read-only** leaves (no setter, `ReadOnly` hint, locked type — see
  [editor-hints](editor-hints.md#read-only-values)) never open an editor here
  either; they show the same faint lock and the reason in the tooltip.
- **Whole arrays / structs / elements** show a one-line summary of their
  content — `[1, 2, 3]`, `{speed, 4}` — that follows the content. They're
  read-only here (pin a field or element to edit it).
- **Array elements and map entries** (`items.[2].value`, `counts.[b]`) watch
  that index / key. When it isn't there any more the row shows a greyed **—**
  and the value comes back when the index / key does. An index pin follows the
  **slot**.
- **Right-click**: *Copy value*, *Copy name*, *Copy "name = value"* · *Unpin*
  (session pins only — a row from the file goes away by deleting its line),
  *Copy line for pin list* · *Unpin all session pins*.
- While you are editing a cell, the live echo won't overwrite your typing.

## Host API

```cpp
pinWidget.pin(entityId, "EntityLabel", "game.Transform", "position.x");
pinWidget.unpin(entityId, "game.Transform", "position.x");
pinWidget.clearPins();
pinWidget.pins();                              // shown session pins: QVector<MirrorChannel::PinKey>
pinWidget.waitingPinCount();                   // session pins waiting for a replacement
pinWidget.pinnedPaths(entityId, component);    // QSet<QString>, both kinds — for tinting
pinWidget.pinListPaths(entityId, component);   // only the file's
pinWidget.setViewMode(rpe::PinnedPropertiesWidget::ViewMode::SideBySide);
pinWidget.setToolbarVisible(false);
connect(&pinWidget, &rpe::PinnedPropertiesWidget::pinsChanged, …);
```

Driving it without a browser is also possible: `pinWidget.setMirror(&mirror)`
(or `setChannel(mirror.channel())`) plus the `pin()` calls above.

## Producer-side notes

While the widget is **hidden** (a closed dock, another tab) the simulation reads no
pinned values at all; it only keeps following which entities the rows belong to.
Shown again, every value comes with the next frame. If none comes within a second
(the simulation is standing still), the cells show `…` rather than old values.
Host code that uses the channel itself: `MirrorChannel::setPinValuesPaused(gen,
paused)`, `gen` being what `setPins` returned; a new `setPins` starts unpaused.

Pins are mirrored every pump independently of the selection, deduplicated per
pin (unchanged values publish nothing), and their component resolution is
cached. The pin list file's lines are sent to the producer as rules
(`MirrorChannel::AutoPinRule`) and resolved to concrete pins producer-side (on
a rule change, a resync and every 250 ms; the component list is cached), then
mirrored like session pins. Each session pin adds a *watch-only* rule (its
component and field): resolved the same way, but not mirrored — it only tells
the widget which entities could replace the pin's. `setAutoPins` returns a
generation number that comes back with the answer
(`pollAutoPinTargets(out, &generation)`), so an answer to an older rule list is
never taken for the current one. Pin edits are addressed explicitly (entity +
component + path), so they work for entities that are not selected anywhere.
