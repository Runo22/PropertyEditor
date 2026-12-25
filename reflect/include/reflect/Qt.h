#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  Qt.h — Qt value types in flecs meta: QString, QColor and QVector / QList of
//  numbers or QString, so components with such members are shown, serialised and
//  kept across a plugin reload like any other.
//
//  The HOST registers them once, before any plugin, for the same reason as
//  register_std_types(): flecs calls code of the module that registered a type.
//
//      reflect::register_std_types(world);
//      reflect::register_qt_types(world);
//
//  Generated code includes this header by itself when a member needs it. QColor
//  needs QtGui; without it only the other types are registered.
//
//  It also tells RTTR that QVector and QList are sequences, so the property editor
//  shows their elements. RTTR asks this when it first meets the type: a source that
//  uses rttr::type::get<QVector<...>>() itself should include this header as well.
// ─────────────────────────────────────────────────────────────────────────────

#include "reflect/Runtime.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QVector>
#if __has_include(<QColor>)
#include <QColor>
#define REFLECT_WITH_QTGUI 1
#else
#define REFLECT_WITH_QTGUI 0
#endif

#if REFLECT_WITH_RTTR
namespace reflect
{
    namespace detail
    {
        // What RTTR's own mapper does for std::vector. Sizes are int in Qt 5, QList has
        // no resize() there, and one function serves both kinds of iterator: they are
        // plain pointers for QVector, and MSVC cannot choose between two overloads then.
        template <class C>
        struct QtSequence : ::rttr::detail::sequential_container_base_dynamic_direct_access<C>
        {
            using value_t = typename C::value_type;
            using itr_t = typename C::iterator;
            using const_itr_t = typename C::const_iterator;
            using index_t = decltype(std::declval<const C&>().size());

            template <class Itr>
            static auto get_data(const Itr& itr) -> decltype(*itr)
            {
                return *itr;
            }
            static value_t& get_value(C& c, std::size_t i) { return c[static_cast<index_t>(i)]; }
            static const value_t& get_value(const C& c, std::size_t i) { return c[static_cast<index_t>(i)]; }

            static std::size_t get_size(const C& c) { return static_cast<std::size_t>(c.size()); }
            static bool set_size(C& c, std::size_t size)
            {
                while (get_size(c) > size)
                    c.pop_back();
                while (get_size(c) < size)
                    c.push_back(value_t());
                return true;
            }
            template <class Itr>
            static itr_t erase(C& c, const Itr& itr)
            {
                return c.erase(at(c, itr));
            }
            template <class Itr>
            static itr_t insert(C& c, const value_t& value, const Itr& itr)
            {
                return c.insert(at(c, itr), value);
            }

        private:
            template <class Itr>
            static itr_t at(C& c, const Itr& itr)
            {
                const auto offset = const_itr_t(itr) - c.constBegin(); // before begin() may detach
                return c.begin() + offset;
            }
        };
    } // namespace detail
} // namespace reflect

namespace rttr
{
    template <class T>
    struct sequential_container_mapper<QList<T>> : ::reflect::detail::QtSequence<QList<T>>
    {
    };
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0) // from Qt 6 on QVector is QList
    template <class T>
    struct sequential_container_mapper<QVector<T>> : ::reflect::detail::QtSequence<QVector<T>>
    {
    };
#endif
} // namespace rttr
#endif

#if REFLECT_WITH_FLECS && defined(FLECS_META)

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility push(hidden)
#endif

namespace reflect
{
    namespace detail
    {
        template <>
        struct StdName<QString>
        {
            static std::string get() { return "reflect::std::QString"; }
        };
        template <>
        inline std::string stdElemName<QString>()
        {
            return "QString";
        }
        template <class E>
        struct StdName<QList<E>>
        {
            static std::string get() { return "reflect::std::QList<" + stdElemName<E>() + ">"; }
        };
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0) // from Qt 6 on QVector is QList
        template <class E>
        struct StdName<QVector<E>>
        {
            static std::string get() { return "reflect::std::QVector<" + stdElemName<E>() + ">"; }
        };
#endif
#if REFLECT_WITH_QTGUI
        template <>
        struct StdName<QColor>
        {
            static std::string get() { return "reflect::std::QColor"; }
        };
#endif

        // A type flecs sees as text.
        template <class T, class ToText, class FromText>
        void registerSharedText(flecs::world& w, ToText, FromText)
        {
#if REFLECT_WITH_RTTR
            own_types<T>();
#endif
            if (findStdType<T>(w))
                return;
            flecs::component<T> c = w.component<T>();
            if (!c.has(ecs_id(EcsType)))
                c.opaque(flecs::String)
                    .serialize([](const flecs::serializer* s, const T* data) {
                        const QByteArray utf8 = ToText()(*data).toUtf8();
                        const char* str = utf8.constData();
                        return s->value(flecs::String, &str);
                    })
                    .assign_string([](T* data, const char* value) { *data = FromText()(QString::fromUtf8(value ? value : "")); });
            markStdType<T>(w, c.id());
        }

        struct QStringText
        {
            QString operator()(const QString& s) const { return s; }
        };
#if REFLECT_WITH_QTGUI
        struct QColorToText // "#AARRGGBB"; an invalid colour is empty text
        {
            QString operator()(const QColor& c) const { return c.isValid() ? c.name(QColor::HexArgb) : QString(); }
        };
        struct QColorFromText
        {
            QColor operator()(const QString& s) const { return QColor(s); }
        };
#endif

        template <class E>
        void registerSharedQtVectors(flecs::world& w)
        {
            registerSharedVector<QVector<E>>(w);
            registerSharedVector<QList<E>>(w); // the same type from Qt 6 on: done already
        }
    } // namespace detail

    inline void register_qt_types(flecs::world& w)
    {
        detail::registerSharedText<QString>(w, detail::QStringText(), detail::QStringText());
#if REFLECT_WITH_QTGUI
        detail::registerSharedText<QColor>(w, detail::QColorToText(), detail::QColorFromText());
#endif
        detail::registerSharedQtVectors<std::int8_t>(w);
        detail::registerSharedQtVectors<std::int16_t>(w);
        detail::registerSharedQtVectors<std::int32_t>(w);
        detail::registerSharedQtVectors<std::int64_t>(w);
        detail::registerSharedQtVectors<std::uint8_t>(w);
        detail::registerSharedQtVectors<std::uint16_t>(w);
        detail::registerSharedQtVectors<std::uint32_t>(w);
        detail::registerSharedQtVectors<std::uint64_t>(w);
        detail::registerSharedQtVectors<float>(w);
        detail::registerSharedQtVectors<double>(w);
        detail::registerSharedQtVectors<QString>(w);
    }
} // namespace reflect

#if defined(__GNUC__) && !defined(_WIN32)
#pragma GCC visibility pop
#endif

#endif
