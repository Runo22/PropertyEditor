# The model

What templates see, and what `--model` and `COMMAND` rules get as JSON. A key is only
renamed or removed together with `schema`; new ones may appear at any time.

```jsonc
{
  "schema": 1,
  "name": "Engine",                 // the header's name; per target: the target
  "filename": "Engine.h",           // empty per target
  "target": "engine_plugin",
  "headers":  ["/src/Engine.h"],
  "includes": ["\"/src/Engine.h\""],  // ready for #include
  "records": [ ... ], "enums": [ ... ], "functions": [ ... ],
  "vars": { ... }                   // templates only: VARS of the rule
}
```

Every item has `file`, `line`, `column`, `doc` (the brief text of its documentation
comment) and `attrs`: `{"min": "0", "slider": true}`. Values are C++ source text, `true`
for a bare key, a list for a repeated one.

## `records` — structs, classes, template aliases

| Key | |
|---|---|
| `name`, `qualified`, `namespace` | `Engine`, `game::Engine`, `game` |
| `kind` | `struct`, `class`, `alias` |
| `component`, `tag` | flecs component; has no members |
| `bases` | `{name, access, reflected}` |
| `fields`, `methods`, `constructors` | below; those of `REFLECT` bases included |

### `fields` — also getters with `PROP`

| Key | |
|---|---|
| `name` | |
| `type` | fully qualified, as written: `std::string`, `std::vector<game::Vec2f>` |
| `canonical` | with aliases resolved: `std::basic_string<char>` |
| `kind` | `bool` `int` `float` `enum` `string` `color` `vector` `array` `optional` `map` `struct` `pointer` `other` |
| `element` | element type of a vector, array or optional |
| `access` | `public`, `protected`, `private` |
| `from` | the base it is inherited from, or empty |
| `accessor`, `writable`, `getter`, `setter` | is it a getter; can it be set; the names |

### `methods`

`name`, `returns`, `params` (`{name, type, canonical}`), `const`, `static`, `from`.

### `constructors`

`params`.

## `enums`

`name`, `qualified`, `namespace`, `underlying`, `flags`, `component`, and `values`:
`{name, value, doc, attrs}`.

## `functions`

As methods, with `qualified` and `namespace`.
