// reflect/RttrCompat.h: an unpatched RTTR with what newer compilers choke on. Arrays of all
// sizes as properties; a variant holds a copy of one, inside of itself or on the heap.
#include <reflect/RttrCompat.h>
#include <rttr/registration.h>
#include <cstdio>
#include <string>
#include <utility>

typedef struct
{
    double small[2];
    double big[4];
    double matrix[3][3];
    float bytes[4];
    std::string texts[4];
} Arrays;

RTTR_REGISTRATION
{
    rttr::registration::class_<Arrays>("Arrays")
        .property("small", &Arrays::small)
        .property("big", &Arrays::big)
        .property("matrix", &Arrays::matrix)
        .property("bytes", &Arrays::bytes)
        .property("texts", &Arrays::texts);
}

int main()
{
    Arrays a = { { 1, 2 }, { 1, 2, 3, 4 }, { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 } }, { 1, 2, 3, 4 },
                 { "a text that needs the heap, being longer than a small one", "b", "c", "d" } };
    const rttr::type t = rttr::type::get<Arrays>();
    bool ok = t.get_properties().size() == 5;
    for (const rttr::property& p : t.get_properties())
    {
        rttr::variant value = p.get_value(a), copy = value, moved = std::move(copy), other;
        other.swap(moved);
        rttr::variant_sequential_view view = other.create_sequential_view();
        ok = ok && value.is_valid() && view.is_valid() && view.get_size() == (p.get_name() == "small" ? 2u : p.get_name() == "matrix" ? 3u : 4u);
        Arrays b = {};
        ok = ok && p.set_value(b, other);
        if (p.get_name() == "big")
            ok = ok && b.big[3] == 4 && view.set_value(3, 9.0) && other.get_value<double[4]>()[3] == 9 && value.get_value<double[4]>()[3] == 4;
        if (p.get_name() == "matrix")
            ok = ok && b.matrix[2][1] == 8;
        if (p.get_name() == "texts")
            ok = ok && b.texts[0] == a.texts[0];
    }
    std::puts(ok ? "PASS: arrays as RTTR properties" : "FAIL: arrays as RTTR properties");
    return ok ? 0 : 1;
}
