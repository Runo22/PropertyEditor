#pragma once
// What reflectgen knows about one header after parsing it. The registration code
// (emit_registration.cpp), the JSON model (model_json.cpp) and through it every
// template are written from these structs only.

#include "common.h"

#include <optional>
#include <string>
#include <vector>

namespace reflectgen
{
    // One entry of REFLECT(...) / PROP(...) / ...: `min = 0` or a bare `slider`.
    // Values stay C++ source text ("\"Icon\"", "kMaxSpeed").
    struct Opt
    {
        std::string key, value; // value empty for bare flags
        bool hasValue = false;
    };
    using Opts = std::vector<Opt>;

    struct Scope
    {
        std::string qualified;            // "game::Outer::Light" (no leading ::)
        std::vector<std::string> nsParts; // namespaces only, for `using namespace`
        bool ok = true;
    };

    struct Param
    {
        std::string name;
        std::string type;          // fully qualified, as written
        std::string canonicalType; // with every alias resolved
    };

    // A data member, or a property made of a getter (+ setter).
    struct Field
    {
        std::string name; // the member's (or accessor property's) name
        Loc loc;
        Opts attrs; // PROP(...)
        std::string doc; // brief text of its documentation comment
        std::string typeSpelling;  // fully qualified, as written ("std::string", "game::Vec3")
        std::string canonicalType; // with every alias resolved ("std::basic_string<char>")
        std::string kind;    // bool int float enum string color vector array optional map struct pointer other
        std::string element; // element type of vector / array / optional
        std::string access;  // public protected private
        std::string from;    // the REFLECT base it is inherited from; empty for own members
        bool rttrInherited = false; // RTTR shows it through that base (Record::rttrBases)
        bool isConst = false;       // a const data member: read-only, and not for flecs to write
        std::string notInRttr;      // why RTTR cannot hold it: a std::mutex, a vector of unique_ptr ...; else empty
        bool flagsEnum = false;            // type is a REFLECT(flags) enum
        std::optional<std::string> optionalInner; // std::optional<X> → X
        bool flecsMeta = false;            // flecs knows how to describe the type
        std::string metaDep;               // embedded meta struct ("::ns::Vec3"), if any
        // A data member: "&::ns::T::x", or for a base class's member
        // "::reflect::as_member<::ns::T>(&::ns::T::x)". Empty for an accessor.
        std::string memberExpr;
        // An accessor property: getter (and setter; empty → read-only).
        std::string getter, setter; // names
        std::string getterExpr, setterExpr;
        // A string / vector member in flecs meta:
        //   "shared" — the host registers the type (register_std_types / register_qt_types),
        //   "owned"  — a vector of one of the module's own types.
        std::string stdUse;  // "", "shared", "owned"
        std::string stdType; // "::std::string", "::std::vector<int>", ...
        bool usesQt = false; // stdType needs reflect/Qt.h
    };

    // FUNC(...) inside a type, or REFLECT(...) on a free function.
    struct Method
    {
        Scope scope;            // free functions only
        bool registered = true; // free functions only: REFLECT(noregister)
        std::string name;
        Loc loc;
        Opts attrs;
        std::string doc;
        std::string from; // as for Field
        bool rttrInherited = false;
        std::string returnType;
        std::vector<Param> params;
        bool isConst = false, isStatic = false;
        std::string pointerExpr; // cast to its exact signature, so overloads work
    };

    struct Constructor
    {
        Loc loc;
        Opts attrs;
        std::vector<Param> params;
    };

    struct Base
    {
        std::string name; // "game::Base"
        std::string access;
        bool reflected = false;
    };

    struct Record
    {
        Scope scope;
        Loc loc;
        Opts attrs; // REFLECT(...)
        std::string doc;
        std::string kind;      // struct class alias
        std::string rttrName;  // C++ string literal
        std::string flecsName; // C++ expression (string literal) or "nullptr"
        bool component = false;
        bool meta = false;
        bool isTag = false;
        bool readOnly = false;  // REFLECT(readonly): the editor shows it but never edits it
        bool editable = false;  // REFLECT(editable): the editor can edit an object of it in place, like a component
        bool registered = true; // REFLECT(noregister): only templates see it
        bool rttrBases = false; // the class tells RTTR its bases itself (RTTR_ENABLE / REFLECT_BASES)
        std::vector<Base> bases;
        std::vector<Field> fields;
        std::vector<Method> methods;
        std::vector<Constructor> constructors;
    };

    struct Enumerator
    {
        std::string name;
        long long value = 0;
        Opts attrs;
        std::string doc;
    };

    struct Enum
    {
        Scope scope;
        Loc loc;
        Opts attrs;
        std::string doc;
        std::string rttrName;
        std::string flecsName;
        std::string underlying;
        bool isUnsigned = false; // read Enumerator::value as unsigned
        bool flags = false;
        bool component = false;
        bool registered = true;
        std::vector<Enumerator> values;
    };

    // In declaration order: exactly one of the three.
    struct Item
    {
        std::optional<Record> rec;
        std::optional<Enum> en;
        std::optional<Method> fn;
    };

    struct Module
    {
        std::string header;  // absolute path
        std::string include; // how generated files #include it, with quotes
        std::vector<Item> items;
    };
} // namespace reflectgen
