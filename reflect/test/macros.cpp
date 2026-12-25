// The macros next to those of Qt and Windows, whichever comes first: Qt has a METHOD of its
// own, for one. Compiled only.
#ifdef REFLECT_FIRST
#include <reflect/Reflect.h>
#endif
#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <ole2.h>
#endif
#include <QObject>
#include <QColor>
#include <QMetaMethod>
#ifndef REFLECT_FIRST
#include <reflect/Reflect.h>
#endif

enum class REFLECT(flags) Bits { One PROP(label = "one") = 1, Last NOPROP };

struct REFLECT(component) Thing : QObject
{
    CTOR() Thing() = default;
    PROP(min = 0, max = 1) double value = 0;
    NOPROP int cache = 0;
    FUNC(tooltip = "goes") void go(double by) { value += by; }
    PROP(setter = setX) int getX() const { return x; }
    void setX(int v) { x = v; }

private:
    int x = 0;
    REFLECT_FRIEND
};

REFLECT() int add(int a, int b) { return a + b; }
