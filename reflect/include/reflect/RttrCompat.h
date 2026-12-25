#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  RttrCompat.h — include before (or instead of) RTTR's own headers.
//
//  RTTR is not maintained any more (last commit 2021) and newer MSVC toolsets
//  break its headers. Everything needed to use an UNPATCHED RTTR is here, so no
//  fork is necessary. reflect/Runtime.h includes it; a source that includes
//  <rttr/...> without it can get it as a forced include (/FI, CMake
//  PRECOMPILE_HEADERS).
//
//  * <string>: RTTR 0.9.6's variant.h uses std::string without including it.
//  * MSVC 14.52+ in C++23 mode: "can't delete an incomplete type" (C2338) for
//    rttr::detail::type_converter_base. unique_ptr's destructor is constexpr in
//    C++23 and this toolset instantiates it inside registration_manager, before
//    RTTR has defined the struct. Declaring the deleter up front and defining it
//    once the struct is complete is what the class needed all along.
//  * MSVC 14.44 (Visual Studio 2022) in C++23 mode: "ambiguous call" to operator
//    new[] (C2668) for a property that is an array too big to fit into a variant
//    itself, such as double[3]. RTTR allocates its copy with `new T`, T being the
//    array type; naming the elements instead does the same and compiles everywhere.
// ─────────────────────────────────────────────────────────────────────────────

#include <memory>
#include <string>

#if defined(_MSC_VER) && !defined(__clang__) && _MSC_VER >= 1952 && defined(_MSVC_LANG) && _MSVC_LANG > 202002L
#define REFLECT_RTTR_FIX_CONVERTER_DELETE 1
#endif

#ifdef REFLECT_RTTR_FIX_CONVERTER_DELETE
namespace rttr
{
    namespace detail
    {
        struct type_converter_base;
    }
} // namespace rttr

template <>
struct std::default_delete<rttr::detail::type_converter_base>
{
    constexpr default_delete() noexcept = default;
    template <class U, std::enable_if_t<std::is_convertible_v<U*, rttr::detail::type_converter_base*>, int> = 0>
    constexpr default_delete(const std::default_delete<U>&) noexcept
    {
    }
    void operator()(rttr::detail::type_converter_base* p) const noexcept; // defined below
};
#endif

#include <rttr/type>

#if defined(_MSC_VER) && !defined(__clang__) && !defined(REFLECT_RTTR_FIX_ARRAYS)
#define REFLECT_RTTR_FIX_ARRAYS 1
#endif

#if REFLECT_RTTR_FIX_ARRAYS + 0
#include <rttr/variant.h>

namespace rttr
{
    namespace detail
    {
        template <class E, std::size_t N>
        struct variant_data_policy_array_big<E[N]> : variant_data_base_policy<E[N], variant_data_policy_array_big<E[N]>>
        {
            using Array = E[N];

            static E*& elements(variant_data& data) { return reinterpret_cast<E*&>(data); }
            static const Array& get_value(const variant_data& data)
            {
                return *reinterpret_cast<const Array*>(reinterpret_cast<E* const&>(data));
            }
            static void destroy(Array& value) { delete[] &value[0]; }
            static void clone(const Array& value, variant_data& dest)
            {
                elements(dest) = new E[N];
                copy_array(value, *reinterpret_cast<Array*>(elements(dest)));
            }
            static void swap(Array& value, variant_data& dest) { elements(dest) = &value[0]; }
            template <class U>
            static void create(U&& value, variant_data& dest)
            {
                clone(value, dest);
            }
        };
    } // namespace detail
} // namespace rttr
#endif

#ifdef REFLECT_RTTR_FIX_CONVERTER_DELETE
#include <rttr/detail/type/type_converter.h>

inline void std::default_delete<rttr::detail::type_converter_base>::operator()(
    rttr::detail::type_converter_base* p) const noexcept
{
    delete p;
}
#endif
