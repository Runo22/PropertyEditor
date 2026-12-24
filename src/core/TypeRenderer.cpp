#include "rpe/core/TypeRenderer.h"

#include "rpe/core/OptionalSupport.h"

#include <QColor>
#include <QDateTime>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string_view>

#include <rttr/enumeration.h>
#include <rttr/variant_associative_view.h>
#include <rttr/variant_sequential_view.h>

namespace rpe
{

    namespace
    {
        std::atomic<int> g_floatDecimals { 3 };

        // Fixed-point float display: no scientific notation for ordinary magnitudes.
        // Trailing zeros (and a bare trailing dot) are trimmed, so 0.5 stays "0.5" and
        // anything smaller than the last shown digit collapses to "0" (not "2.5e-05",
        // not "-0"). Values >= 1e15 are the one exception — printing them fixed-point
        // would be an unreadable 15+ digit run, so they fall back to compact form.
        QString formatFloating(double v, int decimals)
        {
            if (std::isnan(v) || std::isinf(v))
            {
                return QString::number(v); // "nan" / "inf"
            }
            // Magnitudes this large are unreadable as fixed-point anyway; fall back
            // to the compact form rather than printing a 15+ digit run.
            if (std::abs(v) >= 1e15)
            {
                return QString::number(v, 'g', 8);
            }
            QString s = QString::number(v, 'f', decimals);
            if (s.contains(QLatin1Char('.')))
            {
                while (s.endsWith(QLatin1Char('0')))
                {
                    s.chop(1);
                }
                if (s.endsWith(QLatin1Char('.')))
                {
                    s.chop(1);
                }
            }
            if (s == QLatin1String("-0"))
            {
                s = QStringLiteral("0");
            }
            return s;
        }

        // Render a string_view-like (pointer, length) pair defensively.
        //
        // A view does not own its bytes, so its pointer and length are only as
        // trustworthy as the object they were read from. An inspector reads FOREIGN
        // memory by design, and if a component is ever decoded through the wrong type
        // — a mis-resolved component, a stale layout after a reload — the bytes where
        // that type expects a view are arbitrary: a garbage pointer with a garbage
        // length. Handing that straight to fromUtf8 walks off into unmapped memory and
        // takes the whole inspector down.
        //
        // So: reject a null pointer, and reject a length no real string would have.
        // A wrong length is the reliable tell (a bogus pointer usually comes with
        // one), and a cell can't show 64K of text anyway. Degrading to "<invalid>"
        // keeps the inspector alive and makes the bad decode visible instead of fatal.
        template <class CharT, class Fn>
        QString viewToDisplay(const CharT* data, size_t size, Fn make)
        {
            constexpr size_t kMaxViewChars = 64 * 1024;
            if (!data)
            {
                return QString();
            }
            if (size > kMaxViewChars)
            {
                return QStringLiteral("<invalid>");
            }
            return make(data, static_cast<int>(size));
        }
    } // namespace

    void TypeRenderer::setFloatDecimals(int decimals)
    {
        g_floatDecimals.store(decimals < 0 ? 0 : decimals, std::memory_order_relaxed);
    }

    int TypeRenderer::floatDecimals()
    {
        return g_floatDecimals.load(std::memory_order_relaxed);
    }

    rttr::type TypeRenderer::rawType(rttr::type t)
    {
        rttr::type r = t.is_wrapper() ? t.get_wrapped_type() : t;
        // A wrapper may unwrap to a POINTER (std::shared_ptr<T> → T*): resolve on
        // to the pointee class so schema/editor decisions see T, not T*.
        if (r.is_pointer())
        {
            r = r.get_raw_type();
        }
        return r;
    }

    rttr::variant TypeRenderer::unwrap(const rttr::variant& v)
    {
        if (!v.get_type().is_wrapper())
        {
            return v;
        }
        // Registered std::optional<T> is a wrapper too, but we keep it INTACT so its
        // engaged/empty state survives to the display/editor layer (extracting would
        // silently turn an empty optional into a default value). Everything else
        // (smart pointers, reference_wrapper) unwraps to the pointee.
        if (OptionalBridge::isOptional(v.get_type()))
        {
            return v;
        }
        // An array's element comes as a reference_wrapper: for one that is itself a
        // smart pointer, that's two wrappers (isNullPointer must see the pointer).
        rttr::variant inner = v.extract_wrapped_value();
        while (inner.is_valid() && inner.get_type().is_wrapper() && !OptionalBridge::isOptional(inner.get_type()))
        {
            rttr::variant next = inner.extract_wrapped_value();
            inner = std::move(next);
        }
        return inner;
    }

    // RTTR has no public null test that works without the pointee type (can_convert
    // and rttr::instance dereference it); a pointer variant stores the pointer itself,
    // so its bits are read as void*.
    bool TypeRenderer::isNullPointer(const rttr::variant& v)
    {
        return v.get_type().is_pointer() && v.get_value<void*>() == nullptr;
    }

    bool TypeRenderer::isIndirect(rttr::type t)
    {
        return t.is_pointer() || (t.is_wrapper() && !OptionalBridge::isOptional(t));
    }

    bool TypeRenderer::isSequential(rttr::type t)
    {
        return rawType(t).is_sequential_container();
    }

    bool TypeRenderer::isAssociative(rttr::type t)
    {
        return rawType(t).is_associative_container();
    }

    bool TypeRenderer::isExpandable(rttr::type t)
    {
        const rttr::type r = rawType(t);
        return r.is_sequential_container() || r.is_associative_container()
            || !r.get_properties().empty();
    }

    bool TypeRenderer::isInlineEditable(rttr::type t)
    {
        const rttr::type r = rawType(t);
        if (r.is_arithmetic())
        {
            return true;
        }
        if (r.is_enumeration())
        {
            return true;
        }
        if (r == rttr::type::get<std::string>())
        {
            return true;
        }
        if (r == rttr::type::get<std::wstring>())
        {
            return true;
        }
        if (r == rttr::type::get<std::u16string>() || r == rttr::type::get<std::u32string>())
        {
            return true;
        }
        if (r == rttr::type::get<QString>())
        {
            return true;
        }
        if (r == rttr::type::get<bool>())
        {
            return true;
        }
        if (r == rttr::type::get<QColor>())
        {
            return true;
        }
        if (r == rttr::type::get<QDateTime>())
        {
            return true;
        }
        if (isChronoDuration(r))
        {
            return true;
        }
        if (isFilePath(r))
        {
            return true;
        }
        return false;
    }

    // ── std::chrono durations ────────────────────────────────────────────────────

    bool TypeRenderer::isChronoDuration(rttr::type tIn)
    {
        const rttr::type t = rawType(tIn);
        return t == rttr::type::get<std::chrono::nanoseconds>()
            || t == rttr::type::get<std::chrono::microseconds>()
            || t == rttr::type::get<std::chrono::milliseconds>()
            || t == rttr::type::get<std::chrono::seconds>()
            || t == rttr::type::get<std::chrono::minutes>()
            || t == rttr::type::get<std::chrono::hours>();
    }

    QString TypeRenderer::chronoSuffix(rttr::type tIn)
    {
        const rttr::type t = rawType(tIn);
        if (t == rttr::type::get<std::chrono::nanoseconds>())
        {
            return QStringLiteral("ns");
        }
        if (t == rttr::type::get<std::chrono::microseconds>())
        {
            return QStringLiteral("us");
        }
        if (t == rttr::type::get<std::chrono::milliseconds>())
        {
            return QStringLiteral("ms");
        }
        if (t == rttr::type::get<std::chrono::seconds>())
        {
            return QStringLiteral("s");
        }
        if (t == rttr::type::get<std::chrono::minutes>())
        {
            return QStringLiteral("min");
        }
        if (t == rttr::type::get<std::chrono::hours>())
        {
            return QStringLiteral("h");
        }
        return {};
    }

    qint64 TypeRenderer::chronoCount(const rttr::variant& vIn)
    {
        const rttr::variant v = unwrap(vIn);
        const rttr::type t = v.get_type();
        if (t == rttr::type::get<std::chrono::nanoseconds>())
        {
            return static_cast<qint64>(v.get_value<std::chrono::nanoseconds>().count());
        }
        if (t == rttr::type::get<std::chrono::microseconds>())
        {
            return static_cast<qint64>(v.get_value<std::chrono::microseconds>().count());
        }
        if (t == rttr::type::get<std::chrono::milliseconds>())
        {
            return static_cast<qint64>(v.get_value<std::chrono::milliseconds>().count());
        }
        if (t == rttr::type::get<std::chrono::seconds>())
        {
            return static_cast<qint64>(v.get_value<std::chrono::seconds>().count());
        }
        if (t == rttr::type::get<std::chrono::minutes>())
        {
            return static_cast<qint64>(v.get_value<std::chrono::minutes>().count());
        }
        if (t == rttr::type::get<std::chrono::hours>())
        {
            return static_cast<qint64>(v.get_value<std::chrono::hours>().count());
        }
        return 0;
    }

    rttr::variant TypeRenderer::makeChronoDuration(rttr::type tIn, qint64 count)
    {
        const rttr::type t = rawType(tIn);
        if (t == rttr::type::get<std::chrono::nanoseconds>())
        {
            return rttr::variant(std::chrono::nanoseconds(count));
        }
        if (t == rttr::type::get<std::chrono::microseconds>())
        {
            return rttr::variant(std::chrono::microseconds(count));
        }
        if (t == rttr::type::get<std::chrono::milliseconds>())
        {
            return rttr::variant(std::chrono::milliseconds(count));
        }
        if (t == rttr::type::get<std::chrono::seconds>())
        {
            return rttr::variant(std::chrono::seconds(count));
        }
        if (t == rttr::type::get<std::chrono::minutes>())
        {
            return rttr::variant(std::chrono::minutes(static_cast<std::chrono::minutes::rep>(count)));
        }
        if (t == rttr::type::get<std::chrono::hours>())
        {
            return rttr::variant(std::chrono::hours(static_cast<std::chrono::hours::rep>(count)));
        }
        return {};
    }

    bool TypeRenderer::isFilePath(rttr::type t)
    {
        return rawType(t) == rttr::type::get<std::filesystem::path>();
    }

    qint64 TypeRenderer::enumBits(const rttr::variant& enumValue)
    {
        rttr::variant v = unwrap(enumValue);
        if (!v.get_type().is_enumeration())
        {
            return 0;
        }
        return v.convert(rttr::type::get<int64_t>()) ? v.get_value<int64_t>() : 0;
    }

    QString TypeRenderer::flagsToDisplayString(const rttr::variant& vIn)
    {
        const rttr::variant v = unwrap(vIn);
        const rttr::type t = v.get_type();
        if (!t.is_enumeration())
        {
            return toDisplayString(vIn);
        }
        const rttr::enumeration en = t.get_enumeration();

        // A value with its own name (single flag, or a named combination) shows as-is.
        const rttr::string_view exact = en.value_to_name(v);
        if (!exact.empty())
        {
            return QString::fromUtf8(exact.data(), static_cast<int>(exact.size()));
        }

        const qint64 bits = enumBits(v);

        // Collect (name, bits) for the named values, then greedily match, largest
        // masks first, so an "All = 7" umbrella wins over its individual bits and a
        // value only contributes when it adds bits not already covered.
        struct Flag
        {
            QString name;
            qint64 bits;
        };
        QVector<Flag> flags;
        for (const auto& nm : en.get_names())
        {
            const rttr::variant nv = en.name_to_value(nm);
            const qint64 nb = enumBits(nv);
            flags.append({ QString::fromUtf8(nm.data(), static_cast<int>(nm.size())), nb });
        }

        if (bits == 0)
        {
            // Prefer a name explicitly bound to 0 (e.g. "None"), else literal "0".
            for (const auto& f : flags)
            {
                if (f.bits == 0)
                {
                    return f.name;
                }
            }
            return QStringLiteral("0");
        }

        // Largest masks first (an umbrella like "All" wins over its bits), then by
        // bit value ascending so equal-width flags list in a stable, readable order.
        std::sort(flags.begin(), flags.end(), [](const Flag& a, const Flag& b) {
            const int pa = qPopulationCount(static_cast<quint64>(a.bits));
            const int pb = qPopulationCount(static_cast<quint64>(b.bits));
            return pa != pb ? pa > pb : a.bits < b.bits;
        });

        QStringList parts;
        qint64 covered = 0;
        for (const auto& f : flags)
        {
            if (f.bits != 0 && (bits & f.bits) == f.bits && (f.bits & ~covered) != 0)
            {
                parts << f.name;
                covered |= f.bits;
            }
        }
        const qint64 leftover = bits & ~covered;
        if (leftover != 0)
        {
            parts << (QStringLiteral("0x") + QString::number(static_cast<quint64>(leftover), 16));
        }
        return parts.isEmpty() ? QStringLiteral("0") : parts.join(QStringLiteral(" | "));
    }

    QString TypeRenderer::toDisplayString(const rttr::variant& vIn)
    {
        if (!vIn.is_valid())
        {
            return QStringLiteral("<invalid>");
        }

        // Registered std::optional<T>: show "(none)" when empty, else the inner value.
        if (OptionalBridge::isOptional(vIn.get_type()))
        {
            return OptionalBridge::hasValue(vIn) ? toDisplayString(vIn.extract_wrapped_value())
                                                 : QStringLiteral("(none)");
        }

        const rttr::variant v = unwrap(vIn);
        const rttr::type t = v.get_type();

        if (t == rttr::type::get<bool>())
        {
            return v.get_value<bool>() ? QStringLiteral("true") : QStringLiteral("false");
        }
        if (t == rttr::type::get<float>())
        {
            return formatFloating(static_cast<double>(v.get_value<float>()), floatDecimals());
        }
        if (t == rttr::type::get<double>())
        {
            return formatFloating(v.get_value<double>(), floatDecimals());
        }
        if (t == rttr::type::get<std::string>())
        {
            return QString::fromStdString(v.get_value<std::string>());
        }
        if (t == rttr::type::get<std::wstring>())
        {
            return QString::fromStdWString(v.get_value<std::wstring>());
        }
        if (t == rttr::type::get<std::u16string>())
        {
            return QString::fromStdU16String(v.get_value<std::u16string>());
        }
        if (t == rttr::type::get<std::u32string>())
        {
            return QString::fromStdU32String(v.get_value<std::u32string>());
        }
        if (t == rttr::type::get<QString>())
        {
            return v.get_value<QString>();
        }
        if (t == rttr::type::get<QColor>())
        {
            return v.get_value<QColor>().name(QColor::HexArgb);
        }
        if (t == rttr::type::get<QDateTime>())
        {
            return v.get_value<QDateTime>().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        }
        if (isChronoDuration(t))
        {
            return QStringLiteral("%1 %2").arg(chronoCount(v)).arg(chronoSuffix(t));
        }
        if (t == rttr::type::get<std::string_view>())
        {
            // Read-only display: a view points into memory the OBJECT owns — showing
            // it is safe, editing it is not (and it is deliberately not editable).
            const std::string_view sv = v.get_value<std::string_view>();
            return viewToDisplay(sv.data(), sv.size(), [](const char* p, int n) {
                return QString::fromUtf8(p, n);
            });
        }
        if (t == rttr::type::get<std::wstring_view>())
        {
            // Same read-only rule as string_view.
            const std::wstring_view wv = v.get_value<std::wstring_view>();
            return viewToDisplay(wv.data(), wv.size(), [](const wchar_t* p, int n) {
                return QString::fromWCharArray(p, n);
            });
        }
        if (t == rttr::type::get<const char*>() || t == rttr::type::get<char*>())
        {
            // A C string a struct points at (a name — often a literal): its text. It
            // is foreign memory like a view's (see viewToDisplay), so the scan for
            // the terminator stops at the same 64K.
            const char* p = t == rttr::type::get<const char*>() ? v.get_value<const char*>() : v.get_value<char*>();
            size_t n = 0;
            constexpr size_t kMaxChars = 64 * 1024;
            while (p && n <= kMaxChars && p[n] != '\0')
            {
                ++n;
            }
            return viewToDisplay(p, n, [](const char* d, int len) { return QString::fromUtf8(d, len); });
        }
        if (t == rttr::type::get<std::filesystem::path>())
        {
            // RTTR can't stringify a path; use its UTF-16 form (path::string() is
            // lossy — and can throw — for non-ASCII paths on Windows).
            return QString::fromStdU16String(v.get_value<std::filesystem::path>().u16string());
        }

        if (t.is_arithmetic())
        {
            // Signed / unsigned integers of any width go through string conversion.
            rttr::variant conv = v;
            if (conv.convert(rttr::type::get<int64_t>()))
            {
                return QString::number(conv.get_value<int64_t>());
            }
            if (conv.convert(rttr::type::get<uint64_t>()))
            {
                return QString::number(conv.get_value<uint64_t>());
            }
        }

        if (t.is_enumeration())
        {
            const rttr::string_view name = t.get_enumeration().value_to_name(v);
            if (!name.empty())
            {
                return QString::fromUtf8(name.data(), static_cast<int>(name.size()));
            }
        }

        if (t.is_sequential_container())
        {
            auto view = v.create_sequential_view();
            return QStringLiteral("[%1 %2]")
                .arg(view.get_size())
                .arg(view.get_size() == 1 ? QStringLiteral("item") : QStringLiteral("items"));
        }

        if (t.is_associative_container())
        {
            auto view = v.create_associative_view();
            return QStringLiteral("[%1 %2]")
                .arg(view.get_size())
                .arg(view.get_size() == 1 ? QStringLiteral("item") : QStringLiteral("items"));
        }

        if (!t.get_properties().empty())
        {
            return QStringLiteral("{%1}").arg(QString::fromStdString(t.get_name().to_string()));
        }

        // Best-effort textual conversion, then fall back to the type name.
        bool ok = false;
        const std::string s = v.to_string(&ok);
        if (ok && !s.empty())
        {
            return QString::fromStdString(s);
        }

        return QString::fromStdString(t.get_name().to_string());
    }

    namespace
    {
        void appendSummary(QString& out, const rttr::variant& in, int maxChars, int depth)
        {
            const rttr::variant v = TypeRenderer::unwrap(in);
            if (!v.is_valid() || TypeRenderer::isNullPointer(v) || OptionalBridge::isOptional(v.get_type()))
            {
                out += TypeRenderer::toDisplayString(in); // null pointer, optional: as shown
                return;
            }
            const auto full = [&] { return out.size() >= maxChars; };
            if (v.is_sequential_container() || v.is_associative_container())
            {
                if (depth > 3)
                {
                    out += QStringLiteral("[\u2026]");
                    return;
                }
                const bool seq = v.is_sequential_container();
                out += seq ? QLatin1Char('[') : QLatin1Char('{');
                const auto sep = [&](size_t i) {
                    if (i > 0)
                    {
                        out += QStringLiteral(", ");
                    }
                };
                const auto rest = [&](size_t shown, size_t n) {
                    out += QStringLiteral("\u2026 +%1").arg(static_cast<qulonglong>(n - shown));
                };
                size_t i = 0;
                if (seq)
                {
                    const rttr::variant_sequential_view view = v.create_sequential_view();
                    const size_t n = view.get_size();
                    for (const rttr::variant& item : view)
                    {
                        sep(i);
                        if (full())
                        {
                            rest(i, n);
                            break;
                        }
                        appendSummary(out, item, maxChars, depth + 1);
                        ++i;
                    }
                }
                else
                {
                    const rttr::variant_associative_view view = v.create_associative_view();
                    const size_t n = view.get_size();
                    for (const auto& kv : view)
                    {
                        sep(i);
                        if (full())
                        {
                            rest(i, n);
                            break;
                        }
                        appendSummary(out, kv.first, maxChars, depth + 1);
                        if (view.is_key_only_type())
                        {
                            ++i;
                            continue;
                        }
                        out += QStringLiteral(": ");
                        appendSummary(out, kv.second, maxChars, depth + 1);
                        ++i;
                    }
                }
                out += seq ? QLatin1Char(']') : QLatin1Char('}');
                return;
            }
            const rttr::type t = TypeRenderer::rawType(v.get_type());
            const auto props = t.get_properties();
            if (props.empty())
            {
                out += TypeRenderer::toDisplayString(v);
                return;
            }
            if (depth > 3)
            {
                out += QStringLiteral("{\u2026}");
                return;
            }
            out += QLatin1Char('{');
            const rttr::instance obj(v);
            int i = 0;
            for (const rttr::property& p : props)
            {
                if (i++ > 0)
                {
                    out += QStringLiteral(", ");
                }
                if (full())
                {
                    out += QStringLiteral("\u2026");
                    break;
                }
                appendSummary(out, p.get_value(obj), maxChars, depth + 1);
            }
            out += QLatin1Char('}');
        }
    } // namespace

    QString TypeRenderer::floatingText(double v, int decimals)
    {
        return formatFloating(v, std::clamp(decimals, 0, 15));
    }

    QString TypeRenderer::summaryString(const rttr::variant& v, int maxChars)
    {
        QString out;
        appendSummary(out, v, maxChars, 0);
        return out;
    }

} // namespace rpe
