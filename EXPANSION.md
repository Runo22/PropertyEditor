# PropertyEditor — Expansion Plan

> Now living on `new-features`. Two axes of expansion:
>   - **C++ TYPE support** — which value types the grid can display/edit.
>     Substantially advanced (see §0 below); this is the "türler" axis.
>   - **METADATA support** — richer producer metadata the grid reads (units,
>     categories, pretty enum labels, type-level labels). Units, categories and
>     enum labels (§2.1–2.3) are implemented, see
>     [docs/editor-hints.md](docs/editor-hints.md#units); type-level labels
>     (§2.4) are still a design.

---

## 0. C++ type support — status & feasibility

### Implemented

| Type | Editing | Notes / registration |
| --- | --- | --- |
| arithmetic (all widths, incl. 64-bit) | ✅ | wide ints use a validated line edit, never clamped through `int` |
| `bool` | ✅ | checkbox |
| `enum` (single choice) | ✅ | combo |
| **`enum` bitmask / flags** | ✅ | `hint::Flags` + `RPE_REGISTER_FLAGS(T)` for combined writes |
| `std::string`, `QString` | ✅ | |
| **`std::wstring`, `std::u16string`, `std::u32string`** | ✅ | share the string editors |
| **`std::string_view` / `std::wstring_view`** | display only | read-only by design (view into owned memory) |
| `QColor` | ✅ | swatch + picker |
| `std::filesystem::path` | ✅ | auto file/folder editor |
| **`QDateTime`** | ✅ | calendar popup |
| **`std::chrono` durations** (6 aliases) | ✅ | shown as `250 ms`; unit-suffixed spin |
| sequential containers (`vector`/`array`/`list`) | ✅ | per-element rows |
| **`std::map` / `std::unordered_map`** | ✅ | one row per key (`scores.[alice]`), sorted |
| nested structs | ✅ | expand into sub-rows; ≤4-field structs get a collapsed `[a, b]` summary |
| **`std::pair<A,B>`** | ✅ | plain RTTR reg, or `rpe::registerPair<A,B>()` |
| **`std::optional<T>`** | ✅ | `RPE_REGISTER_OPTIONAL(T)`; shows `(none)` |
| **`std::shared_ptr<T>`** | ✅ | expands to pointee, edits in place; null → blank (safe) |
| raw `T*` | display/edit via pointee | falls out of the shared_ptr `rawType` deref |

### Candidates — feasibility (RTTR 0.9.6)

Effort is gauged against the constraints already probed: RTTR can turn an enum
**into** an int but not the reverse; its associative view has no `set_value`
(edit = erase+insert); smart pointers unwrap to a raw pointer; and it reflects
none of the std wrapper/tuple templates on its own.

| Type | Feasibility | Effort | Verdict |
| --- | --- | --- | --- |
| `std::set` / `std::unordered_set` | element rows are read-only (keys aren't editable); already show a count | Low | Do if a component uses one |
| `std::tuple<...>` | a `registerTuple<Ts...>()` capturing element accessors, mirroring `registerPair` | Medium | Only when actually used |
| `QVector` / `QStringList` / `QMap` / `QHash` | need RTTR container-trait registration for the Qt types; then reuse the seq/assoc paths | Medium | Prefer std containers; skip unless required |
| Qt value types (`QPointF`, `QSize`, `QRectF`, `QVector3D`) | register as plain structs (x/y/…); collapsed summary already covers them | Low | Easy win if needed |
| `std::weak_ptr<T>` | display-only via a `.lock()` snapshot; editing is unsafe | Low–Med | Read-only, if used |
| `std::chrono::time_point` | render as a date via the QDateTime path; needs an epoch decision | Medium | If timestamps appear |
| `std::unique_ptr<T>` | move-only ⇒ can't round-trip through `rttr::variant`; **needs a probe** | Unknown | Investigate before promising |
| `std::variant<...>` | type-switching row + a discriminator editor; RTTR has no support | High | Not recommended |
| `std::function` / callables | not meaningfully editable | — | Out of scope |

---

## Why this exists

Today the editor reads exactly **8 property-level metadata keys** (see
`include/rpe/core/EditorHints.h`) and **no type-level or enumerator-level
metadata at all** — `get_metadata` is only ever called on `rttr::property`
(`src/gui/PropertyModel.cpp`). That means a producer can emit rich metadata
(units, categories, friendly enum labels, component display names) and the
editor silently drops all of it.

The goal is to close those gaps generically: each new capability is one
metadata key + one well-scoped hook, so a new producer or a new editor type is
a small, local addition — never a rewrite.

---

## 1. Current contract (what the editor reads today)

### Property-level keys — `rpe::hint::*` (`EditorHints.h`)

| Key | Constant | Type | Consumed in |
| --- | --- | --- | --- |
| `rpe.min` | `hint::Min` | double | `PropertyModel::data` → `MinRole`; spin range |
| `rpe.max` | `hint::Max` | double | `PropertyModel::data` → `MaxRole`; spin range |
| `rpe.step` | `hint::Step` | double | `StepRole`; spin single-step |
| `rpe.decimals` | `hint::Decimals` | int | `DecimalsRole`; double-spin decimals |
| `rpe.label` | `hint::Label` | string | `_buildTree` → `PropertyNode::displayName` |
| `rpe.tooltip` | `hint::Tooltip` | string | `_buildTree` → `PropertyNode::tooltip` |
| `rpe.editor` | `hint::Editor` | string (`editor::*`) | `EditorHintRole`; delegate editor pick |
| `rpe.readOnly` | `hint::ReadOnly` | bool | `PropertyModel::flags` (forces non-editable) |
| `rpe.units` | `hint::Units` | string | `PropertyModel` (value text, `UnitsRole`); spin suffix; pinned properties |
| `rpe.category` | `hint::Category` | string | `PropertyModel::_buildTree` → section rows; filter and search |

### Editor types — `rpe::editor::*`

| Value | Constant | Widget | Trigger |
| --- | --- | --- | --- |
| `default` | `editor::Default` | auto by type | (no hint) |
| `file` | `editor::FilePath` | `FilePathEditor(OpenFile)` | hint, or `std::filesystem::path` (auto) |
| `savefile` | `editor::SaveFile` | `FilePathEditor(SaveFile)` | hint |
| `dir` | `editor::Directory` | `FilePathEditor(Directory)` | hint |
| `color` | `editor::Color` | `ColorEditor` | hint, or `QColor` (auto) |
| `text` | `editor::Multiline` | `QPlainTextEdit` | hint (string types) |
| `slider` | `editor::Slider` | slider + spin | hint (needs Min/Max) |

All picking happens in `PropertyDelegate::_makeEditor` from the node's **declared
type** + the `rpe.editor` hint.

---

## 2. Supports to add (2.1–2.3 done)

Each item below lists: the new metadata key, its value type and level, the
rationale, and the concrete code hook.

### 2.1 Units suffix — `rpe.units` (string, property-level) — ✅ done

`12.5 kN` in the grid, its spin boxes and the pinned properties; display only. A
unit on a struct or an array covers the numbers inside it. `UnitsRole`,
`TypeRenderer::unitSuffix` / `unitsApplyTo` / `withUnits`.

### 2.2 Category grouping — `rpe.category` (string, property-level) — ✅ done

Synthetic section rows (`PropertyNode::isCategory`, `IsCategoryRole`): bold,
collapsible, first-seen order, properties without a category first. Paths don't
change, and a type without categories has the tree it always had.

### 2.3 Pretty enum labels (enumeration metadata) — ✅ done

RTTR 0.9.6 has no per-enumerator metadata, so it sits on the **enumeration** as
`"<Enumerator>.DisplayName"` / `"<Enumerator>.Tooltip"` — e.g.
`rttr::metadata("AutoLand.DisplayName", "Automatic landing")`. Display only
(`TypeRenderer::enumLabel`); what identifies a value in a path stays the name
(`TypeRenderer::keyString`).

### 2.4 Type-level label & tooltip — `rpe.label` / `rpe.tooltip` on the **type**

**Gap.** The editor reads only *property* metadata; component/type display uses
raw C++ type paths (e.g. `sim::propulsion::TurbofanEngine`). Producers already
put a friendly name on the type (`registration::class_<T>(...)( metadata(...) )`).

**Behaviour.** Show the type's `rpe.label` in the component list and as the
editor's title/root, with `rpe.tooltip` as its tooltip.

**Hooks.**
- Reuse the same keys at type level: `rttr::type::get_metadata(hint::Label)`.
- `ComponentListWidget` / `EntityComponentBrowser`: item text from the type
  label when present.
- `PropertyEditor` / `VariantEditor`: optional title label from the bound type.

---

## 3. Target metadata contract (after expansion)

| Key | Level | Type | Meaning |
| --- | --- | --- | --- |
| `rpe.label` | property **and type** | string | display name (falls back to name) |
| `rpe.tooltip` | property **and type** | string | tooltip / description |
| `rpe.min` / `rpe.max` | property | double | numeric bounds |
| `rpe.step` | property | double | spin step |
| `rpe.decimals` | property | int | float precision |
| `rpe.editor` | property | `editor::*` | explicit editor selection |
| `rpe.readOnly` | property | bool | force non-editable |
| `rpe.units` | property | string | unit suffix (done) |
| `rpe.category` | property | string | grouping section (done) |
| `<Enumerator>.DisplayName` / `.Tooltip` | enumeration | string | pretty enumerator label (done) |

Editor types (`editor::*`) are unchanged — full coverage already exists; this
plan makes the editor *feed* them from richer metadata.

---

## 4. Optional / future (not yet modeled)

- **EditCondition** — enable/grey-out a row based on another property's value.
- **Advanced** — rows collapsed by default under an "Advanced" disclosure.
- **ClampMin/Max vs UIMin/Max** — hard value clamp vs. slider-range-only.
- **Secret/password masking** — `QLineEdit::Password` echo mode for a hint.

These need new keys *and* new widget behaviour; defer until a producer models
them.

UI behaviour to evaluate (no new key):

- **Filter: a struct matching by NAME shows its fields.** Today a match inside an
  ARRAY ELEMENT brings the whole element along (`[0] ▸ name = speed` with its
  `value`), but a struct row matching by its own name (`position`) shows without
  its `x / y / z` unless they match too. Same rule for any struct? Name matches
  only (a value match like an array's `[3]` would open far too much), and watch
  how much a short needle opens up before deciding.

---

## 5. Design rules

- **Opt-in / backward compatible.** A missing key must leave current behaviour
  unchanged. New roles return an invalid `QVariant` when unset; grouping is a
  no-op when no `rpe.category` is present.
- **One key, one hook.** Every capability is a single metadata key plus a
  scoped read site — keeps the surface generic and easy to extend.
- **Read via the existing helpers.** Use `metaString` / `metaNumber` /
  `metaBool` in `PropertyModel.cpp`; add type-level and enumeration-level twins
  where needed rather than sprinkling raw `get_metadata` calls.
