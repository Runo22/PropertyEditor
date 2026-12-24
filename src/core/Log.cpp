#include "rpe/core/Log.h"

#include <QMessageLogger>

#include <algorithm>
#include <cstdarg>
#include <memory>
#include <mutex>
#include <vector>

namespace rpe
{
    namespace
    {
        // Both are created once and never destroyed. The handler's code usually
        // lives in the host's plugin: destroying it while the process exits — after
        // that plugin was unloaded — would call into code that is gone (the crash at
        // exit this replaced). And a message logged by another static's destructor
        // must still find a working mutex.
        std::mutex& handlerMutex()
        {
            static std::mutex* m = new std::mutex;
            return *m;
        }
        // Swapped whole under the mutex and called through a copy of the pointer, so
        // setLogHandler from one thread never pulls a handler out from under a call
        // running on another.
        std::shared_ptr<const LogHandler>& handlerSlot()
        {
            static std::shared_ptr<const LogHandler>* h = new std::shared_ptr<const LogHandler>;
            return *h;
        }
        // What each living ScopedLogHandler will put back. Two plugins' scopes need
        // not end in reverse order: when the earlier one ends first, the later one
        // must not bring its handler back — that plugin may be unloaded by then.
        using Previous = std::shared_ptr<std::shared_ptr<const LogHandler>>;
        std::vector<Previous>& scopes()
        {
            static std::vector<Previous>* s = new std::vector<Previous>;
            return *s;
        }
        // Set while this thread is inside the host's handler: a message it logs
        // through rpe::log goes to Qt instead of calling the handler again.
        thread_local bool t_inHandler = false;
    } // namespace

    void setLogHandler(LogHandler handler)
    {
        std::shared_ptr<const LogHandler> next = handler ? std::make_shared<const LogHandler>(std::move(handler)) : nullptr;
        std::lock_guard<std::mutex> lock(handlerMutex());
        handlerSlot().swap(next);
        // `next` (the old handler) is released here or by the last call still using it.
    }

    ScopedLogHandler::ScopedLogHandler(LogHandler handler)
    {
        std::shared_ptr<const LogHandler> next = handler ? std::make_shared<const LogHandler>(std::move(handler)) : nullptr;
        _mine = next.get();
        std::lock_guard<std::mutex> lock(handlerMutex());
        _previous = std::make_shared<std::shared_ptr<const LogHandler>>(handlerSlot());
        scopes().push_back(_previous);
        handlerSlot().swap(next);
    }

    ScopedLogHandler::~ScopedLogHandler()
    {
        std::shared_ptr<const LogHandler> old;
        std::lock_guard<std::mutex> lock(handlerMutex());
        auto& all = scopes();
        all.erase(std::remove(all.begin(), all.end(), _previous), all.end());
        if (!_mine)
        {
            // An empty handler was set ("Qt's log for now"): nothing of ours is kept
            // anywhere; put the previous one back if that's still so.
            if (!handlerSlot())
            {
                handlerSlot() = *_previous;
            }
            return;
        }
        if (handlerSlot().get() == _mine) // not replaced since: put the previous one back
        {
            old = handlerSlot();
            handlerSlot() = *_previous;
        }
        for (const Previous& p : all) // a scope begun after ours: skip ours when it ends
        {
            if (p->get() == _mine)
            {
                old = *p;
                *p = *_previous;
            }
        }
        // `old` (ours) is released here, while the module that made it is still loaded.
    }

    bool hasLogHandler()
    {
        std::lock_guard<std::mutex> lock(handlerMutex());
        return handlerSlot() != nullptr;
    }

    void log(LogLevel level, const char* category, const QString& message)
    {
        const char* cat = category ? category : "rpe";
        std::shared_ptr<const LogHandler> h;
        {
            std::lock_guard<std::mutex> lock(handlerMutex());
            h = handlerSlot();
        }
        if (!h || t_inHandler)
        {
            logToQt(level, cat, message);
            return;
        }
        t_inHandler = true;
        try
        {
            (*h)(level, cat, message);
        }
        catch (...)
        {
            t_inHandler = false;
            logToQt(level, cat, message);
            logToQt(LogLevel::Warning, "rpe", QStringLiteral("the log handler threw; the message above went to Qt's log instead"));
            return;
        }
        t_inHandler = false;
    }

    void logf(LogLevel level, const char* category, const char* format, ...)
    {
        va_list args;
        va_start(args, format);
        const QString message = QString::vasprintf(format, args);
        va_end(args);
        log(level, category, message);
    }

    void logToQt(LogLevel level, const char* category, const QString& message)
    {
        const QByteArray text = (QString::fromLatin1(category ? category : "rpe") + QStringLiteral(": ") + message).toUtf8();
        QMessageLogger logger;
        switch (level)
        {
            case LogLevel::Trace:
            case LogLevel::Debug:
                return; // not by default: the host's handler decides
            case LogLevel::Info:
                logger.info("%s", text.constData());
                return;
            case LogLevel::Warning:
                logger.warning("%s", text.constData());
                return;
            case LogLevel::Error:
            case LogLevel::Critical:
                logger.critical("%s", text.constData());
                return;
        }
    }

    const char* logLevelName(LogLevel level)
    {
        switch (level)
        {
            case LogLevel::Trace:
                return "trace";
            case LogLevel::Debug:
                return "debug";
            case LogLevel::Info:
                return "info";
            case LogLevel::Warning:
                return "warning";
            case LogLevel::Error:
                return "error";
            case LogLevel::Critical:
                return "critical";
        }
        return "?";
    }
} // namespace rpe
