#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  Bases.h — REFLECT_BASES(Base...): tells RTTR the base classes of a type.
//
//      struct REFLECT() Shape
//      {
//          PROP() int id = 0;
//          REFLECT_BASES()                 // the root of a hierarchy: no bases
//      };
//      struct REFLECT(component) Circle : Shape
//      {
//          PROP() float radius = 1;
//          REFLECT_BASES(Shape)            // last in the class: what follows is public
//      };
//
//  Then type::get<Circle>().is_derived_from<Shape>() holds, and Shape's properties
//  and methods come to Circle through RTTR.
//
//  Usually you don't need it: reflectgen registers the members of REFLECT bases on
//  every derived type anyway. Use it when code asks RTTR about the relation, or
//  casts with rttr_cast.
//
//  It does what RTTR_ENABLE does without making the class polymorphic: a component
//  must not get a vtable (its size and its memcpy-like moves would change). The
//  price: through a Shape* RTTR sees a Shape, not the Circle behind it. A class that
//  is polymorphic already can use RTTR_ENABLE; reflectgen understands both.
// ─────────────────────────────────────────────────────────────────────────────

#include "reflect/RttrCompat.h"

#define REFLECT_BASES(...)                                                                                         \
public:                                                                                                            \
    ::rttr::type get_type() const { return ::rttr::detail::get_type_from_instance(this); }                         \
    void* get_ptr() { return reinterpret_cast<void*>(this); }                                                      \
    ::rttr::detail::derived_info get_derived_info()                                                                \
    {                                                                                                              \
        return { reinterpret_cast<void*>(this), ::rttr::detail::get_type_from_instance(this) };                    \
    }                                                                                                              \
    using base_class_list = TYPE_LIST(__VA_ARGS__);
