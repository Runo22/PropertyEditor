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

#ifdef REFLECT_RTTR_FIX_CONVERTER_DELETE
#include <rttr/detail/type/type_converter.h>

inline void std::default_delete<rttr::detail::type_converter_base>::operator()(
    rttr::detail::type_converter_base* p) const noexcept
{
    delete p;
}
#endif
