#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  rpe::log — where the library's messages go.
//
//  rpe reports what the host should know about — a pin list file it can't
//  read, a malformed line in it, a required component that isn't in the world,
//  settings it couldn't save — through one function. By default they go to
//  Qt's message log (qInfo / qWarning / qCritical; Trace and Debug are
//  dropped). A host with its own logger hands rpe a function instead:
//
//      rpe::setLogHandler([](rpe::LogLevel level, const char* category, const QString& message) {
//          MY_LOG(static_cast<spdlog::level::level_enum>(level), "[{}] {}", category, message);
//      });
//
//  - The levels have spdlog's numbers (trace 0 … critical 5), so a cast is the
//    whole mapping. rpe itself uses Debug, Info, Warning and Error.
//  - category names the source: "rpe.pinlist", "rpe.mirror", "rpe.settings",
//    "rpe.browser". A static string; it outlives the call.
//  - Called from the thread that logs: the simulation thread for "rpe.mirror".
//    The handler must be thread-safe (spdlog is).
//  - One handler per process: it lives in rpe_core (a shared library), so the
//    application and every plugin share it. Set it before attaching a mirror.
//  - Messages are rare by design: a state is reported when it CHANGES (a file
//    that becomes unreadable, a pin list whose content changed), never per
//    frame or per reload.
//  - A handler that throws is caught: that message goes to Qt's log instead.
//    A handler that logs through rpe::log itself gets Qt's log for that inner
//    message (no recursion).
// ─────────────────────────────────────────────────────────────────────────────

#include <QString>

#include <functional>

namespace rpe
{
    enum class LogLevel : int
    {
        Trace = 0, // spdlog::level::trace
        Debug = 1, // spdlog::level::debug
        Info = 2,  // spdlog::level::info
        Warning = 3, // spdlog::level::warn
        Error = 4, // spdlog::level::err
        Critical = 5, // spdlog::level::critical
    };

    using LogHandler = std::function<void(LogLevel level, const char* category, const QString& message)>;

    // The function that receives rpe's messages; an empty one restores the
    // default (Qt's message log). Thread-safe.
    void setLogHandler(LogHandler handler);
    // True if a host handler is set.
    bool hasLogHandler();

    // Send a message (rpe's own code uses this; a host may too). Thread-safe.
    void log(LogLevel level, const char* category, const QString& message);
    // The same with a printf-style format (UTF-8), as qWarning takes it.
    void logf(LogLevel level, const char* category, const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 3, 4)))
#endif
        ;

    // The default: Info and up to Qt's message log as "category: message";
    // Trace and Debug dropped. Public so a handler can fall back to it.
    void logToQt(LogLevel level, const char* category, const QString& message);

    // "warning", "info", …: for a handler that writes the level as text.
    const char* logLevelName(LogLevel level);
} // namespace rpe
