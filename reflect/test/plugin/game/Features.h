#pragma once
// Methods, constructors, base classes known to RTTR, enumerator labels, the newer
// hints, flecs traits.
#include <reflect/Bases.h>
#include <reflect/Reflect.h>

#include <string>

namespace game
{
    inline constexpr const char* kForce = "kN";

    enum class REFLECT(meta.group = "flight") Phase
    {
        Ground PROP(label = "On the ground"),
        Flight PROP(label = "In flight", tooltip = "Wheels up") = 5,
        Hidden NOPROP
    };

    struct REFLECT() Part
    {
        PROP(min = 0) int serial = 1;
        METHOD() int twiceSerial() const { return serial * 2; }

    private:
        PROP() int batch = 3; // Engine cannot reach it, RTTR shows it through Part
        REFLECT_FRIEND
        REFLECT_BASES()
    };

    // Known to RTTR as a Part; instances inherit it from their prefab, stored sparsely.
    struct REFLECT(component, create, add = (flecs::OnInstantiate, flecs::Inherit), add = flecs::Sparse) Engine : Part
    {
        CTOR() Engine() = default;
        CTOR(tooltip = "With a thrust") explicit Engine(double thrustNow) : thrust(thrustNow) {}

        PROP(units = kForce, category = "Output", label = "Thrust", meta.network = "udp") double thrust = 10;
        PROP() Phase phase = Phase::Ground;

        METHOD(tooltip = "Adds to the thrust") double boost(double by, int times)
        {
            thrust += by * times;
            return thrust;
        }
        METHOD(name = "boostOnce") double boost(double by) noexcept
        {
            thrust += by;
            return thrust;
        }
        METHOD() static std::string describe(const std::string& prefix) { return prefix + "engine"; }

        REFLECT_BASES(Part)
    };

    // The usual way: RTTR doesn't know about Part2, its members are registered on both.
    struct REFLECT() Part2
    {
        PROP(setter = setWear) int getWear() const { return wear_; }
        void setWear(int w) { wear_ = w; }
        METHOD() bool worn() const { return wear_ > 5; }

    private:
        int wear_ = 0;
    };
    struct REFLECT() Pump : Part2
    {
        METHOD() void reset() { setWear(0); }
    };

    struct REFLECT(element_label = "name", element_value = "value") NamedValue
    {
        PROP() std::string name;
        PROP() double value = 0;
    };

    REFLECT(tooltip = "Adds two numbers") inline int addNumbers(int first, int second) { return first + second; }
}
