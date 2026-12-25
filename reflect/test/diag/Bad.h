#pragma once
#include <reflect/Reflect.h>
// Every REFLECT misuse here must be a reflectgen error (see diag/expect.cmake).
struct REFLECT(component, bogus) A
{
    PROP(slider, max = 10) float a;
    PROP(colour) int b;
    PROP(setter = setB) int c;
private:
    PROP() int d;
};
template <class T> struct REFLECT() Tpl { T v; };
struct REFLECT() PBase { private: PROP() int secret = 0; };
struct REFLECT() PDerived : PBase { REFLECT_FRIEND };
struct REFLECT() Acc
{
    PROP(setter = set) int get() const { return 0; }
    void set(int) {}
    void set(float) {}
    PROP() int notConst() { return 0; }
};
struct REFLECT() Methods2
{
    template <class T> FUNC() void generic(T);
    PROP() FUNC() int both() const { return 0; }
    REFLECT() void wrong() {}
};
class REFLECT() Ctors
{
    CTOR() Ctors(int);

public:
    CTOR(policy = unique) Ctors() = default;
};
struct REFLECT(add = 1) NoComponent {};
struct REFLECT(component, noregister) Contradiction {};
template <class T> REFLECT() void freeTemplate(T);
enum class REFLECT() Labels { A PROP(lable = "x") };
struct REFLECT() Listed { using base_class_list = void; };
struct REFLECT() Forgot : Listed { PROP() int a = 0; };
struct REFLECT() Members { PROP() int& ref; PROP() static int shared; };
namespace std { class mutex {}; }
struct REFLECT() Holds { PROP() std::mutex lock; };
class Keeper { struct REFLECT() Inner { PROP() int a = 0; }; };
struct REFLECT() Twice { PROP(min = 0, min = 1) int a = 0; };
struct Unmarked { PROP() int a = 0; };
struct REFLECT() CStrings { PROP() const char* names[4]; };
struct Unmarked2 { FUNC() void f(); };
struct REFLECT(editable, noregister) Contradiction2 { PROP() int a = 0; };
