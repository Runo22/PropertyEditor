# Logging — where rpe's messages go

rpe tells the host about things it should know: a pin list file it can't read,
malformed lines in it, a required component that isn't in the world, settings
it couldn't save. All of it goes through one function, `rpe::log`
(`rpe/core/Log.h`).

## Default

Without a handler, messages go to Qt's message log as `category: message`:
Info → `qInfo`, Warning → `qWarning`, Error / Critical → `qCritical`. Trace and
Debug are dropped. (This is what rpe did before: its warnings were `qWarning`s.)

## Your own logger

```cpp
#include <rpe/core/Log.h>

rpe::setLogHandler([](rpe::LogLevel level, const char* category, const QString& message) {
    const auto lvl = static_cast<spdlog::level::level_enum>(level);   // same numbers
    MY_LOG(my_logger, lvl, "[{}] {}", category, message);
});
```

- `rpe::LogLevel` has spdlog's numbers: Trace 0, Debug 1, Info 2, Warning 3,
  Error 4, Critical 5. A cast is the whole mapping. rpe itself uses Debug,
  Info and Warning.
- An empty handler (`rpe::setLogHandler({})`) restores the default;
  `rpe::hasLogHandler()` tells whether one is set. `rpe::logToQt(…)` is the
  default, for a handler that wants to fall back to it.
- **One handler per process.** It lives in `rpe_core`, a shared library, so the
  application and every plugin that links rpe share it. Set it once, early —
  before `EcsMirror::attach`.
- **Threads.** The handler is called on the thread that logs: the simulation
  thread for `rpe.mirror`, the GUI thread for the rest. It must be thread-safe
  (spdlog is). Setting or clearing the handler is thread-safe too, also while a
  call is running in the old one (that call finishes in the old handler, which
  is released afterwards).
- A handler that **throws**: the exception is caught, that message goes to
  Qt's log with a note, and the handler stays set.
- A handler that logs through `rpe::log` itself: the inner message goes to
  Qt's log (no recursion).
- `rpe::logf(level, category, "printf %s", …)` is the printf-style form.

## From a plugin

If the handler is set by a **plugin** (a DLL the host loads), its code lives
in that plugin. Take it away before the plugin is unloaded. `ScopedLogHandler`
does it when it is destroyed; keep it in the plugin's main object, declared
**before** the mirror and the widgets so it is destroyed **after** them:

```cpp
struct MyPlugin
{
    rpe::ScopedLogHandler log{ [](rpe::LogLevel l, const char* c, const QString& m) {
        MY_LOG(my_logger, static_cast<spdlog::level::level_enum>(l), "[{}] {}", c, m);
    } };
    rpe::EcsMirror mirror;                       // declared after `log`:
    std::unique_ptr<rpe::PinnedPropertiesWidget> pins; // destroyed before it
};
```

Shutting the plugin down, in this order:

1. stop the runtime (simulation) thread and `mirror.detach()`;
2. delete the rpe widgets (browser, pinned properties) on the Qt thread;
3. take the handler away: the `ScopedLogHandler` goes, or `rpe::setLogHandler({})`;
4. shut the plugin's logger down (`spdlog::drop`, `spdlog::shutdown`);
5. unload the plugin.

Which thread sets it doesn't matter (it's thread-safe); set it before the
runtime thread creates the mirror, so the mirror's first messages reach it.

- A handler left set when the **process exits** is fine: rpe never destroys
  it. (Before this it was destroyed at exit, after the plugin was gone, and
  the program crashed while closing.)
- A message logged **after** the plugin is unloaded, while its handler is
  still set, calls into code that is gone. Steps 1–3 make sure nothing logs
  then.
- The handler must not use the logger after step 4: if the runtime thread can
  still log, stop it first.

## Categories and messages

| Category | Level | When |
|---|---|---|
| `rpe.pinlist` | Info | one line: `pin list file C:\…\pins.txt: 12 lines read` when a file is set or another chosen; `pins.txt: 12 lines read` when the host's file changed (another file: its whole path); "no pin list file" when it's taken away |
| | Warning | `can't read the pin list file C:\…\pins.txt: …` once when it becomes unreadable (missing, locked); Info `the pin list file can be read again: C:\…\pins.txt: 12 lines read` when it's back |
| | Warning | the same line with `, 2 malformed (they show nothing)`, then one `pins.txt:7: <line> (<reason>)` per malformed line, at most 20 (then `…and N more malformed`) — when the content changed |
| | Trace | `pins.txt:9: <line> shows nothing (no entity has it now)` for a line that became unmatched |
| `rpe.mirror` | Warning | a required component not found / ambiguous; a prefab group tag not found / on no prefab; a pair that couldn't be added. Each once per name, not per frame. Also once when the pin list matches more than 2000 fields (the lines after that show nothing) |
| `rpe.browser` | Warning | a pair the browser couldn't add |
| | Error | RTTR is linked statically, so the application and `rpe_core` have separate type registries — once, when the first browser is made |
| `rpe.bridge` | Warning | a component is larger than the type its name leads to, so it isn't bound to it (it would show wrong values). Once per component |
| `rpe.settings` | Warning | `PinnedPropertiesWidget could not save its settings to …`, once per widget |

**Why a line that shows nothing is only Trace:** at startup, before the
simulation has made its entities, every line shows nothing; the same while
entities come and go. As a warning that would be a false alarm every time. The
footer still shows it, dimmed.

**When the pin list is logged.** Its state (file, readable, content, lines
that show nothing) is logged once it has stayed the same for 1 second, and
only what changed since the last time:

- a file an editor removes and writes again while saving logs nothing;
- ten quick saves log only where the file ended up;
- reloads, the 250 ms re-checks and frames log nothing while nothing changed;
- nothing while the widget is hidden (a closed dock, another tab): when it's
  shown, what changed since the last time — nothing if it's back where it was,
  so opening and closing the dock logs nothing.

`PinnedPropertiesWidget::pinListFileOk()` gives the readable state directly.
