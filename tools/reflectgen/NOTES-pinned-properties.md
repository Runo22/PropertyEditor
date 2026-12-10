# reflectgen — follow-ups for Pinned Properties

Notes for later, from the Pinned Properties rework on
`claude/focused-maxwell-79oa1e`
(auto-pins, views, persistence). Nothing here is implemented yet.

## 1. Default auto-pins from annotations

The watch list has entity-independent **auto-pin rules**
(`{component glob, field path, entity glob}`) and a host hook for defaults:
`PinnedPropertiesWidget::setDefaultAutoPins(QVector<AutoPinRule>)` — used until
the user edits the list, never written to the settings.

Idea: let a field declare itself as a default watch:

```cpp
struct REFLECT(component) FlightData {
    PROP(pin) double altitude;           // default auto-pin on every entity
    PROP(pin = "Hurjet*") double mach;   // optional entity pattern
};
```

- reflectgen emits a list of `{component path, field path, entity pattern}`
  per module (e.g. an `rpe::reflect::defaultPins()` registry the module fills
  in its init, cleared on unload like the other registrations).
- The host (or the browser, when a widget is attached) calls
  `setDefaultAutoPins(collectDefaultPins())`.
- The component string should be the flecs dot path (`sim.FlightData`); the
  rule matcher accepts dot path, `::` path and the leaf name.
- Order: declaration order within a component, components in module order —
  the widget orders rows by rule order.

## 2. Display names (labels) for fields

Pinned rows (and the property grid) show raw field names
(`dFlaperonR_deg`). A reflected label would read better:

```cpp
PROP(label = "Right flaperon", unit = "deg") double dFlaperonR_deg;
```

- Emit it as an rpe metadata hint (the grid already reads hints for
  read-only/min/max) so both the grid and the watch list can show it.
- The watch list's `Row` already separates `field` (shown) from the key path,
  so showing a label is a display-only change there; filters should match both
  the label and the raw name, and the tooltip should keep the raw path.
- Not wanted right now — only once reflection provides it.

## 3. flecs 4.2 check

The rework branch builds against flecs 4.2.0 (and still 4.1.5). `Runtime.h` uses
`ecs_cpp_get_symbol_name`, `ecs_lookup_symbol` and `flecs::opaque`; their
declarations are unchanged in 4.2.0 (`addons/flecs_cpp.h`), but this branch
hasn't been built against 4.2.0 yet — rebuild + run the reflectgen tests there
when merging (note the 4.2 module/system re-registration fixes in `EcsMirror`
on that branch).
