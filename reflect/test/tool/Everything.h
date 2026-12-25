#pragma once
// One of each: what the model says about it is in Everything.expected.txt.
#include <reflect/Reflect.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace demo
{
    inline constexpr int kMax = 9;

    /// How it moves.
    enum class REFLECT() Mode : std::uint8_t
    {
        Idle,
        /// Follows the path.
        Auto PROP(label = "Automatic", tooltip = "a, b") = 4,
        Count NOPROP
    };

    namespace math
    {
        template <class T>
        struct Vec2T
        {
            PROP(step = 0.5) T x{};
            PROP() T y{};
            METHOD() T length() const { return x; }
        };
        using Vec2 REFLECT(meta) = Vec2T<float>;
    }

    /// A base.
    struct REFLECT() Base
    {
        PROP(min = 0) int id = 0;
        PROP(name = "kind") const std::string& getKind() const { return kind_; }
        METHOD() void reset() {}

    protected:
        PROP() bool hidden = false;
        std::string kind_;
        REFLECT_FRIEND
    };

    struct Other
    {
    };

    // An alias template: its arguments are not those of the type it names.
    template <class T>
    using ByName = std::map<std::string, T>;

    /// The whole thing.
    /// With a second line.
    class REFLECT(component, name = "demo::All", meta.network = "tcp", meta.flag) Everything : public Base, private Other
    {
    public:
        CTOR() Everything() = default;
        CTOR(policy = object, tooltip = "with a size") explicit Everything(int size, std::string name = {});

        /// In metres.
        PROP(min = -1.5, max = kMax, units = "m", category = "Size", label = "Width, total") double width = 1;
        PROP() Mode mode = Mode::Idle;
        PROP() std::string text;
        PROP() std::vector<math::Vec2> path;
        PROP() std::array<float, 3> color{};
        PROP() int grid[2][3]{};
        PROP() std::optional<float> maybe;
        PROP() std::map<std::string, int> table;
        PROP() ByName<bool> flags;
        PROP() std::shared_ptr<Other> shared;
        PROP() const Other* pointer = nullptr;
        PROP() math::Vec2 at;
        PROP(setter = setSpeed, meta.unit = kMax) float getSpeed() const { return 0; }
        void setSpeed(float) {}

        /// Goes there.
        METHOD(label = "Move") bool moveTo(const math::Vec2& target, float speed = 1) noexcept;
        METHOD() static int count(std::vector<std::string> names);
        METHOD() void over(int a);
        METHOD(name = "over2") void over(double a) const;

    private:
        PROP(readonly) int secret = 0;
        REFLECT_FRIEND
    };

    /// Runs it.
    REFLECT(label = "Run") int run(const Everything& what, unsigned times);
    REFLECT(noregister) inline void silent() {}

    struct REFLECT(component) Tag
    {
    };
}
