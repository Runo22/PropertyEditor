#pragma once

#include "rpe/core/rttr_prelude.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <vector>

#include "rpe/ecs/flecs_prelude.h"
#include "rpe/ecs/MirrorChannel.h"

namespace rpe
{

    // Shared control block coordinating the per-frame pump (runs on the simulation
    // thread, inside progress()) with teardown (may run on another thread). It
    // outlives the EcsMirror: the pump system captures a shared_ptr to it, so the
    // system left installed after the mirror is gone reads only valid memory and
    // simply no-ops.
    struct MirrorLiveToken
    {
        // Held for the whole duration of a pump AND while teardown marks the mirror
        // dead, so the two never overlap: an in-flight pump can't touch a
        // half-destroyed mirror, and teardown waits for any running pump to finish.
        std::mutex pumpMutex;
        // Cleared when the mirror is destroyed / detached: the pump then no-ops
        // (checked under pumpMutex) instead of dereferencing a dead `this`.
        std::atomic<bool> alive { true };
    };

    // ─────────────────────────────────────────────────────────────────────────────
    //  EcsMirror — thread separation between a flecs world (advanced by a simulation
    //  thread) and the Qt GUI, WITHOUT locking the simulation loop.
    //
    //  attach() registers a once-per-frame flecs system, so all world access happens
    //  *inside the caller's existing world.progress()* on the simulation thread —
    //  you don't change your loop. Each frame the system:
    //    • snapshots the entity list — every entity carrying at least one bridged
    //      component, labelled by name / prefab name / id (optionally filtered to
    //      those carrying a required component),
    //    • enumerates the bridged components of the "interest" entity,
    //    • reads the interest leaf values into self-contained value copies, and
    //    • applies any edits the GUI queued.
    //  The GUI thread only ever reads those copies (poll*) and pushes intent
    //  (setInterest / queueEdit) — it never touches the world, so no data race.
    //
    //  Costs: one value-copy per watched leaf per frame (only the *open* fields the
    //  GUI asks for), and ~1 frame of latency. See README threading section.
    //
    //  All public methods are safe to call from the GUI thread except pump(), which
    //  the registered system calls on the simulation thread (you may also call it
    //  yourself from the sim thread if you prefer not to register a system).
    // ─────────────────────────────────────────────────────────────────────────────
    class EcsMirror
    {
    public:
        // The shared data channel carries these (re-exported for convenience).
        using EntityEntry = MirrorChannel::EntityEntry;
        using ValueUpdate = MirrorChannel::ValueUpdate;
        using PinKey = MirrorChannel::PinKey;
        using PinValue = MirrorChannel::PinValue;

        EcsMirror();
        ~EcsMirror();

        EcsMirror(const EcsMirror&) = delete;
        EcsMirror& operator=(const EcsMirror&) = delete;

        // ── simulation thread ─────────────────────────────────────────────────────
        // attach() MUST be called on the thread that runs world.progress()
        // (structural world changes are not thread-safe). attach() may be called
        // even from *inside* progress() — e.g. a system that loads a plugin at
        // runtime: when the world is readonly it auto-defers the install to
        // frame-end (ecs_run_post_frame), so it is always safe on the sim thread.
        //
        // detach() and ~EcsMirror() are safe to call from ANY thread, in ANY world
        // state (even while the sim thread is mid-progress(), or after the world has
        // already been destroyed): they NEVER touch the world. They wait out any
        // in-flight pump, mark the mirror dead so the pump no-ops from then on, and
        // drop their flecs handles (a no-op on the world). The now-inert system is
        // left installed; it costs nothing per frame and is reaped at world fini (or
        // reused if you attach() again). This is what makes "the runtime owning the
        // world tears down before the editor owning the mirror" safe.
        // How the per-frame snapshot/apply is driven:
        enum class PumpMode
        {
            // Registers a once-per-frame flecs task (default; zero integration —
            // you don't change your loop). The task itself never touches the world
            // (no sync barrier under world.set_threads()); it defers the snapshot to
            // frame-end via ecs_run_post_frame, which runs on the sim thread after
            // the pipeline merged and the workers went idle — race-free, barrier-free.
            System,
            // No system is registered; YOU call pump() once per loop, right AFTER
            // world.progress() returns (world merged, workers idle). Equivalent
            // safety/cost to System — use it when you want explicit control of when
            // the snapshot runs.
            Manual,
        };
        // Only the UNDERLYING world must stay alive — the flecs::world wrapper you
        // pass may be a temporary (e.g. a stack wrapper around an engine-provided
        // ecs_world_t* in a plugin); the mirror stores the raw world pointer, never
        // the wrapper's address.
        void attach(flecs::world* world, PumpMode mode = PumpMode::System);
        void detach();
        void pump(); // one snapshot/apply cycle (sim thread); uses the bound world
        bool isAttached() const
        {
            return _world != nullptr;
        }

        // Cap how often the snapshot/apply actually runs, in wall-clock terms,
        // regardless of how fast the sim ticks (or how often you call pump()). The
        // GUI only needs ~30–60 Hz, so on a fast sim this avoids doing the work
        // thousands of times per second. 0 = run every time (default). Set e.g. 60.
        void setMaxPumpRateHz(double hz);

        // Lightweight pump diagnostics, updated on the simulation thread. Read them
        // from anywhere for logging (plain fields — a torn read is harmless for
        // diagnostics). Answers "is the rate cap active?" (skipped grows) and "how
        // expensive is a pump / an entity scan HERE?" (…Ms fields), which is the
        // data needed to tell mirror cost apart from everything else in a build.
        struct PumpStats
        {
            quint64 pumps = 0;          // pumps actually executed since attach()
            quint64 skipped = 0;        // pumps skipped by the rate cap since attach()
            double lastPumpMs = 0.0;    // duration of the most recent pump
            double maxPumpMs = 0.0;     // worst pump since attach()
            double lastScanMs = 0.0;    // TOTAL work of the last completed scan cycle
                                        // (spread over pumps by the scan budget)
            double maxScanMs = 0.0;     // worst completed scan cycle since attach()
            double lastCatalogMs = 0.0; // duration of the most recent catalog scan
            quint64 catalogScans = 0;   // add-component catalog rescans since attach()
        };
        PumpStats pumpStats() const
        {
            return _stats;
        }

        // Per-pump wall-clock budget (ms) for the INCREMENTAL entity scan. A scan
        // cycle snapshots the matched entity ids quickly (table-wise), then labels
        // and filters them in slices of at most this much work per pump, publishing
        // when the cycle completes — the per-frame spike of a monolithic scan
        // becomes a flat, bounded cost. Default 1.0 ms; <= 0 restores the old
        // single-shot scan (everything in one pump). GUI-thread safe.
        void setScanBudgetMsPerPump(double ms)
        {
            _scanBudgetMs.store(ms, std::memory_order_relaxed);
        }

        // Wall-clock intervals for the periodic scans the pump performs on the
        // simulation thread: the entity list (every entity + its components), and the
        // spawnable-prefab list for the add-entity picker. Running them per-N-pumps
        // (the old behaviour) tied their cost to the frame rate and produced periodic
        // frame-time spikes.
        // Defaults: entity list 500 ms, prefabs 2000 ms. 0 = scan every pump.
        // Structural changes and filter changes force an immediate rescan regardless.
        //
        // The add-COMPONENT catalog is not on a timer at all: it is rescanned only
        // when a component type is registered or a bridge registration lands, since
        // nothing else can change it. (The parameter keeps its old name for source
        // compatibility.)
        void setScanIntervalsMs(int entityListMs, int catalogMs);

        // ── GUI thread: intent ───────────────────────────────────────────────────
        void setRequiredComponent(const QString& componentName); // entity-list filter
        void setInterest(qulonglong entity, const QString& componentName,
                         const QStringList& leafPaths); // what to mirror
        void clearInterest();
        void queueEdit(const QString& path, rttr::variant value); // applied next frame

        // Structural component edits. Queued here (GUI thread) and applied on the
        // simulation thread inside the per-frame system — structural world changes
        // are never safe from another thread. `component` is the flecs component
        // name as listed (its full path). A leaf name works while it fits a single
        // component; to remove one, it must be the only one the ENTITY has by that
        // name. Adding a component the entity already has, or removing one it lacks,
        // is a harmless no-op.
        void addComponent(qulonglong entity, const QString& component);
        void removeComponent(qulonglong entity, const QString& component);

        // ── Prefab spawning (add entity) ─────────────────────────────────────────
        // Called on the SIMULATION thread right after a spawned entity gets is_a(prefab),
        // so the host can set/override components on the new instance (setting after
        // is_a overrides the prefab's shared value — the flecs idiom). Runs where the
        // world is owned; safe to touch the entity directly. Thread-safe to set.
        void setSpawnConfigurator(std::function<void(flecs::entity)> fn);

        // ── GUI thread: pinned watches ───────────────────────────────────────────
        // Pins are mirrored EVERY pump, independent of the selected entity — the
        // backing of a watch widget that shows properties from several entities at
        // once. setPins replaces the whole set; queuePinEdit writes a pinned value
        // back on the sim thread (like queueEdit, but explicitly addressed).
        void setPins(const QVector<PinKey>& pins);
        void queuePinEdit(const PinKey& key, rttr::variant value);
        std::vector<PinValue> pollPinValues();

        // ── GUI thread: results (poll on a timer) ────────────────────────────────
        bool pollEntities(QVector<EntityEntry>& out); // true if changed since last poll
        bool pollComponents(QStringList& out);        // true if changed since last poll
        std::vector<ValueUpdate> pollValues();        // leaf values that changed
        bool pollCatalog(QStringList& out); // bridged component names available to add

        // The shared channel. The GUI (EntityComponentBrowser) keeps its own
        // shared_ptr to this, so it stays valid even if this EcsMirror is
        // destroyed first (see MirrorChannel).
        std::shared_ptr<MirrorChannel> channel() const
        {
            return _ch;
        }

    private:
        void _install();
        // Core of pump(). Always runs on the sim thread with the world merged and
        // the workers idle (frame-end trampoline, or manual pump() after progress()).
        void _pumpImpl(const flecs::world& world);
        // Resolve a queued edit's target (entity + component selection key) to a live
        // component pointer, its RTTR type and flecs id. False if it no longer exists.
        bool _resolveEditTarget(const flecs::world& world, qulonglong entity, const QString& compKey,
                                void*& ptr, rttr::type& type, uint64_t& compId);
        static void _installTrampoline(ecs_world_t* world, void* ctx);
        // Frame-end pump (System mode): scheduled by the per-frame task via
        // ecs_run_post_frame; runs on the sim thread with the world merged.
        static void _pumpTrampoline(ecs_world_t* world, void* ctx);
        // Wall-clock rate limiter: true (and stamps the clock) if enough time has
        // passed since the last pump; false to skip this one. Sim-thread only.
        bool _rateAllows();

        std::shared_ptr<MirrorChannel> _ch; // shared with the GUI consumer

        std::mutex _spawnMutex;                       // guards _spawnConfig (GUI set / sim read)
        std::function<void(flecs::entity)> _spawnConfig;
        QVector<MirrorChannel::PrefabEntry> _lastPrefabs; // publish dedup (sim thread)
        // Group tags the host configured that the world does not (yet) know, so the
        // warning is emitted once per name instead of on every scan (sim thread).
        QSet<QString> _unresolvedGroups;
        // Last group-tag set seen from the intent queue: a change forces a prefab
        // rescan (the resync path only re-publishes the cached list).
        QStringList _lastPrefabGroups;
        // Catalog is rescanned when the component set changes, not on a timer.
        bool _catalogScanned = false;
        int _catalogCompCount = -1;
        uint64_t _catalogBridgeGen = 0;
        std::chrono::steady_clock::time_point _lastCatalogFullScan {}; // safety rescan clock
        // "tags resolve but no prefab carries them" is diagnosed once per tag set.
        bool _warnedNoPrefabMatch = false;

        // Liveness/synchronisation token shared with the system callback and any
        // deferred install, so they no-op safely if this EcsMirror is destroyed
        // before they run, and so an in-flight pump never overlaps teardown. A
        // fresh token is created per attach() (see attach()).
        std::shared_ptr<MirrorLiveToken> _alive;

        // The UNDERLYING world (ecs_world_t*), not the caller's flecs::world wrapper
        // object: the wrapper passed to attach() may be a temporary/stack object
        // (common in plugins that wrap an engine-provided pointer) and can die right
        // after attach() returns. The raw pointer stays valid for the world's whole
        // life; scoped flecs::world wrappers are built from it where needed.
        ecs_world_t* _world = nullptr;
        PumpMode _mode = PumpMode::System;
        // Minimum wall-clock gap between pumps, seconds (0 = every pump). Atomic:
        // setMaxPumpRateHz is called from the GUI thread, _rateAllows reads on the
        // sim thread. See setMaxPumpRateHz.
        std::atomic<double> _minPumpGapSec { 0.0 };
        std::chrono::steady_clock::time_point _lastPump {};
        PumpStats _stats; // sim-thread writes; see pumpStats()
        flecs::system _system {};
        flecs::query<> _entityQuery {};    // cached: built once at attach, never in pump()
        flecs::query<> _componentQuery {}; // cached: all components, for the bridged-id set
        // flecs ids of the components that resolve to a bridged RTTR type. Refreshed
        // during the (throttled) entity scan so the per-entity check is an O(1) hash
        // lookup instead of a resolveByName() registry scan per component.
        std::unordered_set<uint64_t> _bridgedIds;
        uint64_t _reqId = 0;          // resolved required-component id (with _bridgedIds)
        int _lastComponentCount = -1; // skip the bridged-id rebuild when unchanged...
        uint64_t _bridgeGen = 0;      // ...unless the TypeBridge registry changed
        bool _haveSystem = false;
        bool _haveQuery = false;

        // Simulation-thread-only state (no lock needed).
        QVector<EntityEntry> _lastEntities;
        QVector<MirrorChannel::ComponentRow> _lastCompRows; // published dedup
        QHash<QString, QString> _lastValueStr; // path -> last display, for dedup
        qulonglong _lastInterestEntity = 0;
        QString _lastInterestComponent;
        QString _lastRequired;    // entity-list filter, to detect changes
        QVector<MirrorChannel::CatalogEntry> _lastCatalog; // published catalog (dedup)
        QVector<MirrorChannel::TargetEntry> _lastTargets;  // published pair-target candidates
        bool _resendLists = false; // attach(): send the lists of the new world even if empty

        // Wall-clock throttles for the full-world scans (see setScanIntervalsMs).
        // Epoch-initialised so the FIRST pump after attach() always scans.
        // (Seconds; atomic because the setter is called from the GUI thread.)
        std::atomic<double> _entityScanGapSec { 0.5 };
        std::atomic<double> _catalogScanGapSec { 2.0 };
        std::chrono::steady_clock::time_point _lastEntityScan {};
        std::chrono::steady_clock::time_point _lastCatalogScan {};

        // Incremental entity-scan cycle (sim thread). A cycle = fast id snapshot →
        // budgeted label/filter slices → publish on completion. The per-TABLE
        // verdict cache collapses the bridged/required check to O(tables) instead
        // of O(entities × components).
        std::atomic<double> _scanBudgetMs { 1.0 };
        std::vector<uint64_t> _scanIds; // id snapshot for the current cycle
        size_t _scanPos = 0;
        QVector<EntityEntry> _scanStaging;
        QHash<const void*, quint8> _scanVerdict; // table → bit0 bridged, bit1 required
        bool _scanActive = false;
        bool _scanTruncated = false; // this cycle hit the list cap
        uint64_t _queryReqId = 0;    // required id the entity query is narrowed to
        bool _queryBuilt = false;    // _entityQuery reflects _queryReqId
        QString _warnedRequired;     // last required name a warning was emitted for
        // Pin component names findComponentEntity couldn't find, with the world state
        // (component count, bridge generation) at the time — see the pins block.
        QHash<QString, QPair<int, uint64_t>> _pinMissing;
        double _scanWorkMs = 0.0;
        QString _scanReqShort; // required-filter leaf, frozen for the cycle

        // Selected-entity component list, rebuilt only when the entity or its
        // archetype (flecs table) changes — NOT every pump. Building it walks the
        // entity's components doing string allocation + a registry lookup each, so
        // per-pump rebuilds were a constant drag at high frame rates.
        qulonglong _compsEntity = 0;
        const void* _compsTable = nullptr; // opaque ecs_table_t*
        uint64_t _compsGen = 0;            // TypeBridge generation the list was built at
        QStringList _selComps;             // DATA rows: full scoped names, ∥ _selCompIds
        QVector<uint64_t> _selCompIds;
        QVector<MirrorChannel::ComponentRow> _selRows; // full composition (data+tag+pair)

        // Pinned-watch state (sim thread). Component id + RTTR type are cached by
        // name (a findComponentEntity walk / registry lookup otherwise — per pump);
        // the display-string dedup is cleared whenever the pin set changes so new
        // pins publish immediately.
        // Search all components (see MirrorChannel::setSearch): one round is a list
        // of the entity's components, worked through a slice per pump under a time
        // budget, its hits published when the last component is done.
        struct SearchComp
        {
            QString key;
            uint64_t id = 0;
            rttr::type type = rttr::type::get<void>();
        };
        struct SearchState
        {
            qulonglong entity = 0;
            QString text;
            bool running = false;
            size_t next = 0;
            std::vector<SearchComp> comps;
            std::vector<MirrorChannel::SearchHit> hits;
            std::chrono::steady_clock::time_point due {};
        };
        SearchState _search;
        int _releaseHandle = 0; // rpe/core/TypeRelease.h
        void _pumpSearch(const flecs::world& world, const MirrorChannel::Intent& in);

        struct PinResolve
        {
            uint64_t compId = 0;
            rttr::type rtype = rttr::type::get<void>();
        };
        QHash<QString, PinResolve> _pinRt;
        uint64_t _pinGen = 0;                // TypeBridge generation the pin cache was resolved at
        QHash<QString, QString> _lastPinStr; // "e|comp|path" -> last display
        QVector<MirrorChannel::PinKey> _lastPins;
        // Per watched pin (parallel to _lastPins): its dedup key, and the RTTR
        // properties its path walks — remembered per hop for the type met there, so a
        // pin list of hundreds of fields doesn't look each one up by name (a linear
        // search) every pump. Paths with [index] / {name} go the general way.
        struct PinPathCache
        {
            bool built = false;
            bool plain = false; // only property names: the cached walk applies
            QStringList segs;
            std::vector<std::string> names;
            std::vector<std::optional<rttr::type>> types; // the type each hop was looked up on
            std::vector<std::optional<rttr::property>> props;
        };
        QVector<QString> _watchedKeys;
        std::vector<PinPathCache> _watchedPaths;
        static rttr::variant _readPinPath(const rttr::instance& root, PinPathCache& c, const QString& path);

        // Auto-pin rules (sim thread): resolved to concrete targets on change and a
        // few times a second (entities come and go), their values mirrored like pins.
        struct AutoPinComp
        {
            uint64_t id = 0;
            QString path;  // "game.FlightData" — the key pins use
            QString scoped; // "game::FlightData"
            QString leaf;  // "FlightData"
            rttr::type type = rttr::type::get<void>();
        };
        QVector<MirrorChannel::AutoPinRule> _autoRules;
        quint64 _autoGeneration = 0;
        QVector<MirrorChannel::AutoPinTarget> _autoTargets;
        std::vector<AutoPinComp> _autoComps; // bridged data components, cached by:
        QPair<int, uint64_t> _autoCompsState { -2, 0 }; // (component count, bridge generation)
        std::chrono::steady_clock::time_point _autoNext {};
        QVector<MirrorChannel::AutoPinTarget> _resolveAutoPins(const flecs::world& world);
        bool _autoPinsCapped = false; // the last resolve hit the target cap (warned once)
        // Per rule: the components (indexes into _autoComps) its component name and
        // field fit — the part of a resolve that only changes with the rules or the
        // component set. A resolve then only walks entities.
        struct AutoRuleComps
        {
            bool wildcard = false;
            std::vector<int> exact;                   // or every match, for a wildcard
            std::vector<std::pair<int, int>> similar; // (likeness, component), most alike first
        };
        std::vector<AutoRuleComps> _autoRuleComps;
        bool _autoRuleCompsValid = false;
        void _buildAutoRuleComps();

        // Per-pump hot-path caches (sim thread): RTTR types are resolved once per
        // listing rebuild (parallel to _selComps/_selCompIds — resolveByName takes a
        // registry mutex + string work), and the watched paths are pre-split
        // (splitPath allocates per read otherwise).
        std::vector<rttr::type> _selTypes;
        QStringList _lastPathList;
        std::vector<QStringList> _splitPaths;
    };

} // namespace rpe
