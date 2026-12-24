// Float display formatting: fixed-point (never scientific notation), trailing
// zeros trimmed, configurable decimals (default 3) — more of them for a value too
// small for those, so it doesn't read as zero; float noise below that is "0".
#include <rpe/core/TypeRenderer.h>

#include <cstdio>

static int g_fails = 0;
static void check(const char* name, const QString& got, const char* want)
{
    const bool ok = got == QLatin1String(want);
    printf("[%s] %-28s got=\"%s\" want=\"%s\"\n", ok ? "PASS" : "FAIL", name,
           got.toUtf8().constData(), want);
    if (!ok)
        ++g_fails;
}

int main()
{
    using rpe::TypeRenderer;
    auto s = [](double v) { return TypeRenderer::toDisplayString(rttr::variant(v)); };

    check("small: more digits (not 2.5e-05)", s(2.5e-05), "0.000025");
    check("negative small", s(-2.5e-05), "-0.000025");
    check("just below the last digit", s(0.0002), "0.0002");
    check("...with what it has", s(0.000256789), "0.000257");
    check("rounding up to the last digit", s(0.0009999999), "0.001");
    check("e-3 boundary", s(1e-3), "0.001");
    check("above it: 3 decimals as ever", s(0.0014), "0.001");
    check("noise -> 0", s(5.6e-17), "0");
    check("negative noise -> 0 (not -0)", s(-8.7e-8), "0");
    check("plain half", s(0.5), "0.5");
    check("trailing zeros trimmed", s(1.50), "1.5");
    check("3-decimal truncation", s(1.23456), "1.235");
    check("integer-valued double", s(42.0), "42");
    check("negative value", s(-3.25), "-3.25");
    check("zero", s(0.0), "0");
    check("float type too", TypeRenderer::toDisplayString(rttr::variant(0.0001f)), "0.0001");
    check("decimals asked for are kept to", TypeRenderer::floatingText(0.0002, 3), "0");

    // Configurable decimals.
    TypeRenderer::setFloatDecimals(5);
    check("5 decimals shows 2.5e-05", s(2.5e-05), "0.00003");
    check("...and more for a smaller one", s(2.5e-06), "0.000003");
    TypeRenderer::setFloatDecimals(8);
    check("8 decimals", s(2.6e-08), "0.00000003");
    TypeRenderer::setFloatDecimals(0);
    check("0 decimals: whole numbers", s(0.4), "0");
    TypeRenderer::setFloatDecimals(3);

    // Integer types RTTR's converter doesn't know (which ones depends on the platform)
    // used to show their type's name.
    check("long", TypeRenderer::toDisplayString(rttr::variant(-7l)), "-7");
    check("unsigned long", TypeRenderer::toDisplayString(rttr::variant(7ul)), "7");
    check("long long", TypeRenderer::toDisplayString(rttr::variant(-5000000000ll)), "-5000000000");
    check("unsigned long long", TypeRenderer::toDisplayString(rttr::variant(18446744073709551615ull)), "18446744073709551615");
    check("long double", TypeRenderer::toDisplayString(rttr::variant(2.5l)), "2.5");
    bool ok = false;
    check("...as numbers", QString::number(TypeRenderer::toDouble(rttr::variant(12ll), &ok) + TypeRenderer::toDouble(rttr::variant(3l))), "15");
    check("text isn't one", (TypeRenderer::toDouble(rttr::variant(std::string("x")), &ok), ok ? "ok" : "not ok"), "not ok");

    printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
