#pragma once

// ─────────────────────────────────────────────────────────────────────────────
//  Reflect.h — source annotations read by `reflectgen`.
//
//  The macros expand to NOTHING for the real compiler (MSVC, GCC, Clang): they
//  only become [[clang::annotate]] attributes while reflectgen parses the header
//  (it defines REFLECT_PARSE). The generator keys on the annotation TEXT, not on
//  the macro names, so rename the macros freely if they clash with your code.
//
//      struct REFLECT(component) Light            // a flecs component
//      {
//          PROP(min = 0, max = 100, slider) float intensity = 1.f;
//          PROP(color)                      Color tint;
//          PROP(file, label = "Icon")       std::string iconPath;
//          float cache;                     // not a PROP → skipped (explicit mode)
//      };
//
//      struct REFLECT(component, all) Stats    // `all`: every public field
//      {
//          PROP(min = 0) int hp = 100;          // still takes per-field hints
//          NOPROP int debugCounter = 0;        // opt one field out
//      };
//
//      enum class REFLECT(flags) Damage : uint32_t { Fire PROP(label = "Burning") = 1, Poison = 2, Count NOPROP };
//
//      struct REFLECT(component) Door
//      {
//          CTOR() explicit Door(float width);   // rttr: create
//          METHOD() void open(float speed);     // rttr: invoke
//          PROP(setter = setAngle) float getAngle() const; // a property "angle"
//      };
//
//      REFLECT() void spawnWave(int count);     // a free function (rttr: global method)
//
//  Hint values are copied verbatim into the generated C++ (inside the type's
//  namespace), so constants work: PROP(max = kMaxSpeed).
// ─────────────────────────────────────────────────────────────────────────────

#if defined(REFLECT_PARSE)
#define REFLECT(...) [[clang::annotate("reflect:" #__VA_ARGS__)]]
#define REFLECT_PROP(...) [[clang::annotate("prop:" #__VA_ARGS__)]]
#define REFLECT_NOPROP [[clang::annotate("noprop:")]]
#define REFLECT_METHOD(...) [[clang::annotate("method:" #__VA_ARGS__)]]
#define REFLECT_CTOR(...) [[clang::annotate("ctor:" #__VA_ARGS__)]]
#else
// struct REFLECT(...) T, enum class REFLECT(...) E, REFLECT() void function();
//   types: component | meta | editable, all | explicit, readonly, create, nometa, noregister,
//          name =, rttr_name =, add =, element_label =, element_value =, meta.<yours> =
//   enums: flags, component, name =, rttr_name =, noregister, meta.<yours> =
#define REFLECT(...)
#define REFLECT_PROP(...)
#define REFLECT_NOPROP
#define REFLECT_METHOD(...)
#define REFLECT_CTOR(...)
#endif

// The short names. Define REFLECT_NO_SHORT_MACROS if one clashes with your code.
// (Not aliases of the long ones: that would expand macros in the arguments.)
#ifndef REFLECT_NO_SHORT_MACROS
#if defined(REFLECT_PARSE)
#define PROP(...) [[clang::annotate("prop:" #__VA_ARGS__)]]
#define NOPROP [[clang::annotate("noprop:")]]
#define METHOD(...) [[clang::annotate("method:" #__VA_ARGS__)]]
#define CTOR(...) [[clang::annotate("ctor:" #__VA_ARGS__)]]
#else
// PROP(...) type member;   PROP(...) type getX() const;   Enumerator PROP(...) = 1,
//   min =, max =, step =, decimals =, units =, label =, tooltip =, category =, name =,
//   readonly, slider, color, file, savefile, dir, text, flags, meta.<yours> =
//   getters: setter =      enumerators: label =, tooltip =
#define PROP(...)
// NOPROP type member;   Enumerator NOPROP
//   left out of a type with REFLECT(all), or of an enum
#define NOPROP
// METHOD(...) type method(...);
//   name =, label =, tooltip =, meta.<yours> =
#define METHOD(...)
// CTOR(...) T(...);
//   policy = shared | object | raw
#define CTOR(...)
#endif
#endif

namespace reflect
{
    // Generated registration code lives in specialisations of this template.
    template <class T>
    struct Access;
} // namespace reflect

// Put inside a class to let the generated code reach private/protected fields.
// Deliberately NOT RTTR_ENABLE(): that adds a vtable, which a flecs component
// (moved around with memcpy-like semantics, size-sensitive) must not get.
#define REFLECT_FRIEND        \
    template <class>          \
    friend struct ::reflect::Access;
