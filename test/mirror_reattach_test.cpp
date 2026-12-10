// Re-binding an EcsMirror to a world it was already attached to, and letting the
// world go before the mirror. flecs 4.2 changed two behaviours this relies on:
//  - creating a system over an existing one (same name) is refused — older flecs
//    replaced its callback — so a re-attach left the old, dead system in place and
//    the mirror never pumped again (a flecs assert in debug builds);
//  - overwriting a query handle finalises the query — a world call — so detach()
//    after the world was destroyed read freed memory.
#include <rpe/core/TypeBridge.h>
#include <rpe/ecs/EcsMirror.h>

#include <rttr/registration.h>

#include <cstdio>
#include <memory>

struct Comp
{
    double mass = 1.0;
};

RTTR_REGISTRATION
{
    rttr::registration::class_<Comp>("Comp").property("mass", &Comp::mass);
}

static int g_fails = 0;
static void check(const char* name, bool ok)
{
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        ++g_fails;
}

// Changes the mass every frame and runs a few frames; returns the mass values the
// mirror published meanwhile (0 = the mirror is not pumping).
static int framesWithValues(flecs::world& w, flecs::entity e, rpe::EcsMirror& m, bool manual = false)
{
    int got = 0;
    for (int i = 0; i < 6; ++i)
    {
        e.get_mut<Comp>().mass += 1.0;
        w.progress(0.016f);
        if (manual)
            m.pump();
        for (const auto& u : m.pollValues())
            if (u.path == "mass")
                ++got;
    }
    return got;
}

static int systemsNamedMirror(flecs::world& w)
{
    int n = 0;
    w.query_builder().with(flecs::System).build().each([&](flecs::entity s) {
        if (s.name() == "EcsMirror")
            ++n;
    });
    return n;
}

int main()
{
    rpe::TypeBridge::registerType<Comp>();

    // ── 1. attach → detach → attach on the same world ─────────────────────────
    {
        flecs::world w;
        auto e = w.entity("E").set<Comp>({});
        const auto id = static_cast<qulonglong>(e.id());
        rpe::EcsMirror m;

        m.attach(&w);
        m.setInterest(id, "Comp", { "mass" });
        check("first attach pumps", framesWithValues(w, e, m) > 0);

        m.detach();
        m.attach(&w);
        m.setInterest(id, "Comp", { "mass" });
        check("re-attach to the same world pumps again", framesWithValues(w, e, m) > 0);

        m.attach(&w); // attach() without an explicit detach() in between
        m.setInterest(id, "Comp", { "mass" });
        check("a second re-attach pumps too", framesWithValues(w, e, m) > 0);
        check("only one mirror system exists in the world", systemsNamedMirror(w) == 1);

        // Manual mode has no system; switching back installs it again.
        m.attach(&w, rpe::EcsMirror::PumpMode::Manual);
        m.setInterest(id, "Comp", { "mass" });
        check("re-attach in Manual mode pumps", framesWithValues(w, e, m, true) > 0);
        m.attach(&w);
        m.setInterest(id, "Comp", { "mass" });
        check("back to System mode pumps", framesWithValues(w, e, m) > 0);
        m.detach();
    }

    // ── 2. re-attach from INSIDE progress() (deferred install) ────────────────
    {
        flecs::world w;
        auto e = w.entity("E").set<Comp>({});
        const auto id = static_cast<qulonglong>(e.id());
        rpe::EcsMirror m;
        m.attach(&w);
        m.setInterest(id, "Comp", { "mass" });
        framesWithValues(w, e, m);

        bool reattach = true;
        w.system("reloader").kind(flecs::OnUpdate).run([&](flecs::iter& it) {
            while (it.next())
            {
            }
            if (reattach)
            {
                reattach = false;
                m.attach(&w); // world is readonly here → install deferred to frame end
                m.setInterest(id, "Comp", { "mass" });
            }
        });
        w.progress(0.016f); // runs the in-frame attach
        check("in-frame re-attach on a world that already has the system pumps",
              framesWithValues(w, e, m) > 0);
        check("still only one mirror system", systemsNamedMirror(w) == 1);
        m.detach();
    }

    // ── 3. the world goes first, the mirror after ─────────────────────────────
    {
        auto m = std::make_unique<rpe::EcsMirror>();
        {
            flecs::world w;
            auto e = w.entity("E").set<Comp>({});
            m->attach(&w);
            m->setInterest(static_cast<qulonglong>(e.id()), "Comp", { "mass" });
            framesWithValues(w, e, *m);
        } // world destroyed while still attached
        m->detach(); // must not touch the dead world
        check("detach() after the world was destroyed is safe", true);

        // The same mirror then binds a fresh world and works.
        flecs::world w2;
        auto e2 = w2.entity("E").set<Comp>({});
        m->attach(&w2);
        m->setInterest(static_cast<qulonglong>(e2.id()), "Comp", { "mass" });
        check("the mirror works on a new world afterwards", framesWithValues(w2, e2, *m) > 0);
        m.reset(); // destroyed while attached to a live world
        w2.progress(0.016f); // the inert system left behind is harmless
        check("destroying an attached mirror leaves the world usable", true);
    }
    {
        auto m = std::make_unique<rpe::EcsMirror>();
        {
            flecs::world w;
            w.entity("E").set<Comp>({});
            m->attach(&w);
            w.progress(0.016f);
        }
        m.reset(); // destructor after the world is gone
        check("destroying the mirror after the world is safe", true);
    }

    std::printf(g_fails ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
