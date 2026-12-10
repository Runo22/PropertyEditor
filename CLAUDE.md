# PropertyEditor — notes for Claude

- Current state, open items and how to build/test: **[docs/STATUS.md](docs/STATUS.md)**. Read it first and keep it updated.
- The user writes in Turkish; reply in Turkish. Library UI strings stay English.
- Non-ASCII characters in C++ string literals: `\uXXXX` escapes (MSVC).
- `master` is the default branch; `reflectgen` is kept in sync by merging `master` into it.
- Feature docs live in `docs/` (index: `docs/README.md`).
- Never use real project/model names (e.g. aircraft model names) in examples, docs, tests or UI text; use generic ones.
- The pin list redesign is implemented ([docs/pin-list-plan.md](docs/pin-list-plan.md)); next: trying it in the real app (see STATUS.md).
