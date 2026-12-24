#include "rpe/core/Log.h"
#include "rpe/ecs/EcsMirror.h"

#include "rpe/core/NamedElement.h"
#include "rpe/core/PropertySearch.h"
#include "rpe/core/ReadOnly.h"
#include "rpe/core/RttrBridge.h"
#include "rpe/core/TypeBridge.h"
#include "rpe/core/TypeRelease.h"
#include "rpe/core/TypeRenderer.h"
#include "rpe/ecs/ComponentScan.h"

#include <algorithm>
#include <functional>
#include <new>

namespace rpe
{
    namespace
    {
        // What a missing pinned path last published as (never a value's text).
        const QString kPinMissing = QStringLiteral("\x01missing");
    } // namespace

    namespace
    {
        // Heap context for the ecs_run_post_frame trampolines (deferred install and
        // the frame-end pump). Its ctx is a raw void* that the trampoline frees; the
        // shared token lets it no-op safely if the mirror died in the meantime.
        struct DeferredCtx
        {
            std::shared_ptr<MirrorLiveToken> alive;
            EcsMirror* self;
        };

        // Drop a flecs handle WITHOUT calling into the world. flecs >= 4.2 finalises
        // an unowned query when its last handle is released or overwritten — a world
        // call, and a read of freed memory once the world is gone. Re-constructing
        // the handle in place forgets the pointer instead (flecs < 4.2 did exactly
        // this on assignment); the query itself is reclaimed at world fini.
        template <typename Handle>
        void forgetHandle(Handle& h) noexcept
        {
            ::new (static_cast<void*>(&h)) Handle();
        }

        // Short (unscoped) form of a name: the segment after the last "::".
        QString shortName(const QString& s)
        {
            const int pos = s.lastIndexOf(QStringLiteral("::"));
            return pos >= 0 ? s.mid(pos + 2) : s;
        }

        // Some asset pipelines suffix prefab entity names with " Prefab". Trim a
        // trailing whitespace-delimited "prefab" (any case) for display, so the
        // add-entity picker and instance labels read as "Goblin", not "Goblin
        // Prefab". Conservative: only when preceded by whitespace (leaves
        // "MyPrefab"/"Prefab" alone) and never blanks the whole name.
        QString trimPrefabSuffix(QString s)
        {
            s = s.trimmed();
            static const QString suffix = QStringLiteral(" prefab");
            if (s.size() > suffix.size()
                && s.right(suffix.size()).compare(suffix, Qt::CaseInsensitive) == 0)
            {
                s.chop(suffix.size());
                s = s.trimmed();
            }
            return s;
        }

        // The entity list is capped: larger lists aren't usefully browsable, and every
        // row costs a label build on the sim thread and a widget row on the GUI.
        constexpr int kMaxListedEntities = 5000;
        // Sorting the id snapshot keeps the capped list's MEMBERSHIP stable (see the
        // scan); past this many ids the sort itself would become the spike.
        constexpr size_t kMaxSortedSnapshot = 262144;

        // Display label for an entity: its name, else its prefab's name + id,
        // else just the id. (No leading id for named entities.)
        QString entityLabel(const flecs::entity& e)
        {
            const char* n = e.name();
            if (n && n[0] != '\0')
            {
                return QString::fromUtf8(n);
            }
            const flecs::entity prefab = e.target(flecs::IsA);
            if (prefab.is_valid())
            {
                const char* pn = prefab.name();
                if (pn && pn[0] != '\0')
                {
                    return QStringLiteral("%1  #%2").arg(trimPrefabSuffix(QString::fromUtf8(pn))).arg(e.id());
                }
            }
            return QStringLiteral("#%1").arg(e.id());
        }
    } // namespace

    EcsMirror::EcsMirror()
        : _ch(std::make_shared<MirrorChannel>())
        , _alive(std::make_shared<MirrorLiveToken>())
    {
        // A plugin unloading: a search round in flight holds its types and values.
        // Runs while no pump is (the pump is a TypeUseScope); the round restarts.
        _releaseHandle = addTypeReleaseHandler([this](const std::vector<rttr::type>&) {
            const qulonglong entity = _search.entity;
            const QString text = _search.text;
            _search = {};
            _search.entity = entity;
            _search.text = text;
        });
    }

    EcsMirror::~EcsMirror()
    {
        removeTypeReleaseHandler(_releaseHandle);
        // Mark dead under the pump lock: this blocks until any in-flight pump on the
        // sim thread finishes (so it never touches this soon-to-be-freed object),
        // and makes every later pump / deferred install no-op. Only then do we tear
        // down and free our state.
        {
            std::lock_guard<std::mutex> lk(_alive->pumpMutex);
            _alive->alive.store(false, std::memory_order_release);
        }
        detach();
        // Tell any GUI consumer still holding the channel that no more data is
        // coming; its shared_ptr keeps the channel alive, so its poll*() calls
        // stay valid (they just return nothing) instead of touching freed memory.
        _ch->markProducerGone();
    }

    void EcsMirror::attach(flecs::world* world, PumpMode mode)
    {
        // MUST be called on the simulation thread (the one that runs progress()).
        // Creating the system + query are structural changes; a flecs world is
        // not safe for structural changes from another thread, nor while it is in
        // readonly mode (mid-progress).
        //
        // If attach() is called from *inside* progress() — e.g. a system loads the
        // plugin at runtime — the world is readonly and installing now would
        // crash. In that case we defer the install to ecs_run_post_frame, which
        // runs at frame-end on this same thread, after readonly mode is lifted.
        //
        // PumpMode::Manual registers no system — you call pump() yourself after
        // world.progress(). PumpMode::System (default) registers a task that defers
        // the snapshot to frame-end; neither mode stalls the multi-threaded pipeline.
        detach();
        _mode = mode;
        // Keep only the underlying world pointer. The flecs::world WRAPPER the
        // caller passes may be a temporary (e.g. a stack wrapper around an
        // engine-provided ecs_world_t* in a plugin) and often dies right after
        // attach() returns — its address must never be stored or dereferenced later.
        _world = world ? world->c_ptr() : nullptr;
        if (!_world)
        {
            return;
        }
        // Fresh token for this binding. A new MirrorLiveToken means any system left
        // behind by a previous detach (which stays inert, keyed to the old token)
        // can never come back to life through this new attach. (The system entity is
        // reused — same name — so re-attach revives exactly one system per world.)
        _alive = std::make_shared<MirrorLiveToken>();
        // Fresh binding → scan immediately on the first pump and rebuild the
        // selected-entity component cache (its table pointer belongs to the old world).
        _lastEntityScan = {};
        _lastCatalogScan = {};
        _compsEntity = 0;
        _compsTable = nullptr;
        _selComps.clear();
        _selCompIds.clear();
        _selRows.clear();
        _lastCompRows.clear();
        // A search round in flight holds the old world's component ids and types:
        // resuming it against the new world would read new components through old
        // types. Start over.
        _search = {};
        _lastPrefabs.clear(); // prefab ids belong to the old world
        _lastTargets.clear(); // so are these
        _lastCatalog.clear();
        // Re-diagnose against the new world: its tags/prefabs are different entities.
        _lastPrefabGroups.clear();
        _unresolvedGroups.clear();
        _catalogScanned = false; // the new world's component set is unknown
        _lastCatalogFullScan = {};
        _warnedNoPrefabMatch = false;
        _pinRt.clear(); // component ids/types belong to the old world
        _pinMissing.clear();
        _pinGen = 0;
        _lastPinStr.clear();
        _lastPins.clear();
        _autoTargets.clear(); // entity/component ids of the old world
        _autoComps.clear();
        _autoCompsState = { -2, 0 };
        _autoRuleComps.clear();
        _autoRuleCompsValid = false;
        _watchedKeys.clear();
        _watchedPaths.clear();
        _autoNext = {};
        _selTypes.clear();
        _lastPathList.clear();
        _splitPaths.clear();
        _stats = {};
        _bridgedIds.clear(); // ids belong to the old world
        _reqId = 0;
        _lastComponentCount = -1;
        _scanActive = false; // cycle state belongs to the old world
        _scanIds.clear();
        _scanPos = 0;
        _scanStaging.clear();
        _scanVerdict.clear();
        _scanWorkMs = 0.0;
        // The caches above are what gets published on a CHANGE: a world with no
        // prefabs / tags / auto-pin targets equals an emptied cache, and the GUI would
        // keep the old world's lists. Resend them once. (Not the entity list: its cache
        // is kept, and the scan publishes the difference when it completes.)
        _resendLists = true;
        ecs_world_t* w = _world;
        if (ecs_stage_is_readonly(w))
        {
            ecs_run_post_frame(w, &EcsMirror::_installTrampoline, new DeferredCtx { _alive, this });
        }
        else
        {
            _install();
        }
    }

    void EcsMirror::_installTrampoline(ecs_world_t*, void* ctx)
    {
        auto* c = static_cast<DeferredCtx*>(ctx);
        {
            // Under the pump lock, like every other entry from the world: detach() and
            // the destructor (any thread) take it to wait this out.
            std::lock_guard<std::mutex> lk(c->alive->pumpMutex);
            // alive==false → the EcsMirror was destroyed before frame-end; do not
            // touch it. Else, skip if it was detached (or already installed) meanwhile.
            if (c->alive->alive.load(std::memory_order_acquire) && c->self->_world && !c->self->_haveSystem)
            {
                c->self->_install();
            }
        }
        delete c;
    }

    void EcsMirror::detach()
    {
        // Teardown NEVER touches the world — so it is safe from any thread, while the
        // sim thread is mid-progress(), and even after the world has been destroyed.
        //
        // Destructing the system here would be unsafe: it is a structural world
        // change (races a concurrent progress()) and would free the pump callback's
        // storage while it may be executing on the sim thread. Instead we just
        // *neutralise*: take the pump lock — which waits out any in-flight pump and
        // then blocks future ones — and mark the mirror dead. From then on the system
        // runs but no-ops (it checks `alive` under the same lock before touching
        // `this`), costing nothing per frame; the world reaps it at fini, or attach()
        // revives it (the system has a fixed name, so there is only ever one).
        //
        // Under the pump lock (both pump modes and the deferred install take it): no
        // pump is running, so sim-thread state can be dropped from any thread.
        std::lock_guard<std::mutex> lk(_alive->pumpMutex);
        if (_haveSystem || _haveQuery)
        {
            _alive->alive.store(false, std::memory_order_release);
        }
        _search = {};
        // Drop our handles WITHOUT calling into the world (forgetHandle), so this is
        // safe even if the world is already gone or owned by another (busy) thread.
        // Plain assignment is not: flecs >= 4.2 finalises the query on overwrite.
        _haveQuery = false;
        _haveSystem = false;
        forgetHandle(_entityQuery);
        _queryBuilt = false;
        _queryReqId = 0;
        forgetHandle(_componentQuery);
        _bridgedIds.clear();
        _system = flecs::system(); // an entity id only — never touches the world
        _world = nullptr;
    }

    void EcsMirror::_install()
    {
        // Scoped wrapper over the raw world pointer (claims/releases a poly ref —
        // balanced, never finalises a world the host still owns). Safe here: the
        // world is alive during attach()/the deferred install at frame-end.
        flecs::world w(_world);

        // Build the entity query here (never inside the readonly system). It matches
        // *all* entities (flecs::Any); pump() filters to those with a bridged
        // component, and re-narrows it to the required component once that resolves.
        _entityQuery = w.query_builder().with(flecs::Any).build();
        _queryReqId = 0;
        _queryBuilt = true;
        // Cached query over all component types, used to (re)build the bridged-id set.
        _componentQuery = w.query_builder().with<flecs::Component>().build();
        _haveQuery = true;

        // Manual mode: no system. The host calls pump() itself after progress().
        if (_mode == PumpMode::Manual)
        {
            return;
        }

        // A term-less system is a task: its run callback fires once per frame inside
        // world.progress(), on the simulation thread (flecs runs non-multi_threaded
        // ops on stage 0 only). The captured 'alive' token makes the callback a
        // no-op once this EcsMirror is detached/destroyed — the system is
        // intentionally left installed after teardown (it just no-ops) and is reaped
        // at world fini, so it never destructs itself mid-run.
        //
        // The callback does NOT touch the world (workers may be mutating components
        // concurrently — the task declares no terms, so flecs schedules it without a
        // sync point). Instead it schedules the actual snapshot via
        // ecs_run_post_frame, which ecs_frame_end executes on this same thread AFTER
        // the pipeline finished: world merged, readonly over, workers idle — so the
        // read is race-free WITHOUT the per-frame sync barrier that immediate() would
        // force. On an uncapped sim that barrier used to dominate (thousands of
        // worker syncs per second); this way the world never stalls for the mirror.
        // The system has a fixed name, so a re-attach to the same world finds the
        // one a previous binding left behind (inert, keyed to its dead token).
        // flecs >= 4.2 refuses to init a system over an existing one (older versions
        // replaced its callback), so remove it first. Safe here: _install runs on the
        // sim thread outside progress(), and that system is never mid-run now.
        if (flecs::entity old = w.lookup("rpe::EcsMirror"); old && old.has(flecs::System))
        {
            old.destruct();
        }
        auto token = _alive;
        _system = w.system("rpe::EcsMirror")
                      .kind(flecs::PostUpdate)
                      .run([this, token](flecs::iter& it) {
                          ecs_world_t* stage = it.world().c_ptr();
                          while (it.next())
                          { /* task: no tables to iterate */
                          }
                          // Rate-gate at schedule time (under the pump lock — this may
                          // be dead otherwise) so a skipped frame costs no allocation.
                          std::lock_guard<std::mutex> lk(token->pumpMutex);
                          if (!token->alive.load(std::memory_order_acquire) || !_rateAllows())
                          {
                              return;
                          }
                          ecs_run_post_frame(stage, &EcsMirror::_pumpTrampoline, new DeferredCtx { token, this });
                      });
        _haveSystem = true;
    }

    void EcsMirror::_pumpTrampoline(ecs_world_t* world, void* ctx)
    {
        // Runs inside ecs_frame_end on the sim thread: pipeline done, world merged,
        // readonly over, workers idle — the safe window to read components. `world`
        // is the live world pointer flecs hands the action — build a scoped wrapper
        // from it (never dereference any caller-owned wrapper object).
        auto* c = static_cast<DeferredCtx*>(ctx);
        {
            std::lock_guard<std::mutex> lk(c->alive->pumpMutex);
            if (c->alive->alive.load(std::memory_order_acquire) && c->self->_world)
            {
                flecs::world w(world);
                c->self->_pumpImpl(w);
            }
        }
        delete c;
    }

    // ── GUI thread: intent / results — delegate to the shared channel ───────────

    void EcsMirror::setRequiredComponent(const QString& componentName)
    {
        _ch->setRequiredComponent(componentName);
    }

    void EcsMirror::setInterest(qulonglong entity, const QString& componentName, const QStringList& leafPaths)
    {
        _ch->setInterest(entity, componentName, leafPaths);
    }

    void EcsMirror::clearInterest()
    {
        _ch->clearInterest();
    }

    void EcsMirror::queueEdit(const QString& path, rttr::variant value)
    {
        _ch->queueEdit(path, std::move(value));
    }

    void EcsMirror::addComponent(qulonglong entity, const QString& component)
    {
        _ch->queueStructural(MirrorChannel::StructuralKind::AddComponent, entity, component);
    }

    void EcsMirror::removeComponent(qulonglong entity, const QString& component)
    {
        _ch->queueStructural(MirrorChannel::StructuralKind::RemoveComponent, entity, component);
    }

    void EcsMirror::setSpawnConfigurator(std::function<void(flecs::entity)> fn)
    {
        std::lock_guard<std::mutex> lk(_spawnMutex);
        _spawnConfig = std::move(fn);
    }

    void EcsMirror::setPins(const QVector<PinKey>& pins)
    {
        _ch->setPins(pins);
    }

    void EcsMirror::queuePinEdit(const PinKey& key, rttr::variant value)
    {
        _ch->queuePinEdit(key, std::move(value));
    }

    std::vector<EcsMirror::PinValue> EcsMirror::pollPinValues()
    {
        return _ch->pollPinValues();
    }

    bool EcsMirror::pollEntities(QVector<EntityEntry>& out)
    {
        return _ch->pollEntities(out);
    }

    bool EcsMirror::pollComponents(QStringList& out)
    {
        return _ch->pollComponents(out);
    }

    bool EcsMirror::pollCatalog(QStringList& out)
    {
        return _ch->pollCatalog(out);
    }

    std::vector<EcsMirror::ValueUpdate> EcsMirror::pollValues()
    {
        return _ch->pollValues();
    }

    // ── simulation thread ───────────────────────────────────────────────────────

    void EcsMirror::setMaxPumpRateHz(double hz)
    {
        _minPumpGapSec.store(hz > 0.0 ? 1.0 / hz : 0.0, std::memory_order_relaxed);
    }

    void EcsMirror::setScanIntervalsMs(int entityListMs, int catalogMs)
    {
        _entityScanGapSec.store(entityListMs > 0 ? entityListMs / 1000.0 : 0.0, std::memory_order_relaxed);
        _catalogScanGapSec.store(catalogMs > 0 ? catalogMs / 1000.0 : 0.0, std::memory_order_relaxed);
    }

    bool EcsMirror::_rateAllows()
    {
        const double gap = _minPumpGapSec.load(std::memory_order_relaxed);
        if (gap <= 0.0)
        {
            return true;
        }
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(now - _lastPump).count() < gap)
        {
            ++_stats.skipped;
            return false;
        }
        _lastPump = now;
        return true;
    }

    void EcsMirror::pump()
    {
        // Same synchronisation as the registered system: hold the pump lock so a
        // concurrent detach()/destructor on another thread waits this out and never
        // marks the mirror dead mid-pump. Call this once per loop, AFTER progress().
        std::lock_guard<std::mutex> lk(_alive->pumpMutex);
        if (!_world || !_alive->alive.load(std::memory_order_acquire) || !_rateAllows())
        {
            return;
        }
        flecs::world w(_world); // scoped wrapper; the caller guarantees the world is alive here
        _pumpImpl(w);
    }

    bool EcsMirror::_resolveEditTarget(const flecs::world& world, qulonglong entity, const QString& compKey,
                                       void*& ptr, rttr::type& type, uint64_t& compId)
    {
        if (entity == 0 || compKey.isEmpty())
        {
            return false;
        }
        const flecs::entity e = world.entity(static_cast<flecs::entity_t>(entity));
        if (!e.is_alive())
        {
            return false;
        }
        // Fast path: the selected-entity listing, while it still describes THIS
        // entity's current archetype and bridge registrations. It is the only thing
        // that knows data-carrying pairs, which have no name to look up.
        if (entity == _compsEntity && ecs_get_table(world.c_ptr(), e.id()) == _compsTable
            && TypeBridge::registryGeneration() == _compsGen)
        {
            const int idx = _selComps.indexOf(compKey);
            if (idx < 0)
            {
                return false;
            }
            compId = _selCompIds[idx];
            type = _selTypes[static_cast<size_t>(idx)];
        }
        else
        {
            // Slow path — the listing belongs to another entity (the selection moved
            // on) or the archetype changed: find the DATA component on this entity by
            // its full path, the same key the listing uses. A pair edit that raced an
            // archetype change is dropped rather than guessed.
            bool found = false;
            e.each([&](flecs::id id) {
                if (found || !id.is_entity())
                {
                    return;
                }
                const flecs::string p = id.entity().path(".", "");
                if (p.c_str() && compKey == QString::fromUtf8(p.c_str()))
                {
                    const flecs::Component* cd = id.entity().try_get<flecs::Component>();
                    if (cd && cd->size > 0)
                    {
                        compId = id.raw_id();
                        type = resolveComponentType(compKey, cd->size);
                        found = true;
                    }
                }
            });
            if (!found)
            {
                return false;
            }
        }
        if (!type.is_valid() || type == rttr::type::get<void>())
        {
            return false;
        }
        ptr = e.try_get_mut(compId); // nullptr, not a panic, if it's gone
        return ptr != nullptr;
    }

    void EcsMirror::_pumpSearch(const flecs::world& world, const MirrorChannel::Intent& in)
    {
        using clock = std::chrono::steady_clock;
        // A round at most every 250 ms, and each pump spends at most ~0.2 ms of it:
        // a search over many big components is spread over a few frames instead of
        // costing one frame milliseconds. Nothing at all runs without a search.
        constexpr auto kRoundGap = std::chrono::milliseconds(250);
        constexpr auto kSliceBudget = std::chrono::microseconds(200);

        if (in.searchEntity == 0 || in.searchText.isEmpty())
        {
            if (_search.entity != 0)
            {
                _search = {};
            }
            return;
        }
        const auto now = clock::now();
        if (in.searchEntity != _search.entity || in.searchText != _search.text)
        {
            _search = {};
            _search.entity = in.searchEntity;
            _search.text = in.searchText;
            _search.due = now;
        }
        if (in.searchNow && !_search.running)
        {
            _search.due = now;
        }
        if (!_search.running)
        {
            // The components come from the selected-entity listing; another entity
            // (the selection is moving) waits for its listing.
            if (now < _search.due || _search.entity != _compsEntity)
            {
                return;
            }
            _search.running = true;
            _search.next = 0;
            _search.hits.clear();
            _search.comps.clear();
            for (int i = 0; i < _selComps.size(); ++i)
            {
                const rttr::type t = _selTypes[static_cast<size_t>(i)];
                if (t.is_valid() && t != rttr::type::get<void>())
                {
                    _search.comps.push_back({ _selComps[i], _selCompIds[i], t });
                }
            }
        }

        const flecs::entity e = world.entity(static_cast<flecs::entity_t>(_search.entity));
        if (!e.is_alive())
        {
            _search = {};
            return;
        }
        const auto deadline = now + kSliceBudget;
        std::vector<PropertyHit> found;
        while (_search.next < _search.comps.size())
        {
            const SearchComp& c = _search.comps[_search.next++];
            void* ptr = e.try_get_mut(c.id); // read only; nullptr if removed meanwhile
            if (ptr)
            {
                const rttr::variant access = TypeBridge::wrap(c.type, ptr);
                if (access.is_valid())
                {
                    found.clear();
                    searchProperties(rttr::instance(access), c.type, _search.text, found);
                    for (PropertyHit& h : found)
                    {
                        QHash<QString, QStringList> names; // as text, read here (see NamedElement.h)
                        collectNamedLabels(h.value, h.path, names);
                        _search.hits.push_back({ c.key, std::move(h.path), std::move(h.value), h.matches, std::move(names) });
                    }
                }
            }
            if (clock::now() >= deadline)
            {
                break;
            }
        }
        if (_search.next >= _search.comps.size())
        {
            MirrorChannel::SearchResults r;
            r.entity = _search.entity;
            r.text = _search.text;
            r.hits = std::move(_search.hits);
            _ch->publishSearchResults(std::move(r));
            _search.running = false;
            _search.hits.clear();
            _search.due = clock::now() + kRoundGap;
        }
    }

    void EcsMirror::_pumpImpl(const flecs::world& world)
    {
        // A type release on another thread waits for the pump to finish, and the
        // pump never starts mid-release (see rpe/core/TypeRelease.h).
        TypeUseScope typeScope;
        // Time the whole pump (RAII — covers every early return) for pumpStats().
        struct PumpTimer
        {
            PumpStats& s;
            std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
            ~PumpTimer()
            {
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ++s.pumps;
                s.lastPumpMs = ms;
                if (ms > s.maxPumpMs)
                {
                    s.maxPumpMs = ms;
                }
            }
        } pumpTimer { _stats };

        // Snapshot GUI intent from the shared channel.
        MirrorChannel::Intent in = _ch->takeIntent();
        const qulonglong entity = in.entity;
        const QString& component = in.component;
        const QString& required = in.required;
        const QStringList& paths = in.paths;

        // ── Structural edits (add/remove components) ───────────────────────────────
        // Applied here on the simulation thread, where structural world changes are
        // safe. The system is immediate(), so the world is non-readonly at this
        // point. Adding/removing changes the entity's archetype, so we then force a
        // fresh scan/publish of the component list, entity list and catalog.
        bool structuralApplied = false;
        for (const MirrorChannel::StructuralEdit& s : in.structurals)
        {
            // Spawn: no target entity — instantiate a fresh one from the prefab, then
            // hand it to the host's configurator so it can set/override components
            // (setting AFTER is_a overrides the prefab's shared values). rawId is the
            // prefab id.
            if (s.kind == MirrorChannel::StructuralKind::SpawnPrefab)
            {
                const flecs::entity prefab = world.entity(static_cast<flecs::entity_t>(s.rawId));
                if (!prefab.is_alive())
                {
                    continue;
                }
                flecs::entity ne = world.entity().is_a(static_cast<flecs::entity_t>(s.rawId));
                // Give the instance a real NAME from the prefab (minus any " Prefab"
                // suffix), so it reads as "Zombie" rather than an anonymous id. flecs
                // aborts on a duplicate name in a scope, so uniquify with a numeric
                // suffix ("Zombie", "Zombie (1)", …). Set BEFORE the configurator so
                // the host can still override it.
                const char* pn = prefab.name();
                const QString base = pn ? trimPrefabSuffix(QString::fromUtf8(pn)) : QString();
                if (!base.isEmpty())
                {
                    std::string name = base.toStdString();
                    for (int i = 1; world.lookup(name.c_str()).is_valid(); ++i)
                    {
                        name = base.toStdString() + " (" + std::to_string(i) + ")";
                    }
                    ne.set_name(name.c_str());
                }
                std::function<void(flecs::entity)> cfg;
                {
                    std::lock_guard<std::mutex> lk(_spawnMutex);
                    cfg = _spawnConfig;
                }
                if (cfg)
                {
                    cfg(ne);
                }
                structuralApplied = true;
                continue;
            }

            // The entity id came from the GUI: check it's still a valid id before
            // asking whether it's alive (ecs_is_alive asserts on a stale one).
            if (s.entity == 0 || !ecs_is_valid(world.c_ptr(), static_cast<ecs_entity_t>(s.entity)))
            {
                continue;
            }
            flecs::entity e = world.entity(s.entity);
            if (!e.is_alive())
            {
                continue;
            }
            if (s.kind == MirrorChannel::StructuralKind::DestroyEntity)
            {
                e.destruct();
                structuralApplied = true;
                continue;
            }
            if (s.kind == MirrorChannel::StructuralKind::AddPair)
            {
                // Checked against flecs' trait rules first: a debug flecs aborts on a
                // pair that breaks them, and the target may be gone by now.
                QString why;
                if (addPairChecked(world, e, static_cast<flecs::entity_t>(s.rawId),
                                   static_cast<flecs::entity_t>(s.target), s.component, &why)
                    != 0)
                {
                    structuralApplied = true;
                }
                else
                {
                    rpe::logf(rpe::LogLevel::Warning, "rpe.mirror", "pair not added: %s", qPrintable(why));
                }
                continue;
            }
            // By-id form: exact, and the ONLY way to address a pair. Also used for
            // tag rows so a leaf-name collision can never remove the wrong thing.
            if (s.rawId != 0)
            {
                const flecs::id_t rid = static_cast<flecs::id_t>(s.rawId);
                if (s.kind == MirrorChannel::StructuralKind::AddComponent)
                {
                    // An id from the catalog: still a live component, and one that may
                    // be added by itself (not a Relationship / Target)?
                    if (ECS_IS_PAIR(rid) ? !ecs_id_is_valid(world.c_ptr(), rid)
                                         : (!ecs_is_valid(world.c_ptr(), rid)
                                            || !plainAddRejection(world, world.entity(rid)).isEmpty()))
                    {
                        continue;
                    }
                    e.add(rid);
                }
                else
                {
                    e.remove(rid);
                }
                structuralApplied = true;
            }
            else if (s.kind == MirrorChannel::StructuralKind::AddComponent)
            {
                // bridgedOnly=false: the add catalog legitimately offers zero-size
                // TAGS, which have no RTTR bridge (nothing to inspect, only add).
                flecs::entity comp = findComponentEntity(world, s.component, /*bridgedOnly=*/false);
                if (comp.is_valid() && plainAddRejection(world, comp).isEmpty())
                {
                    e.add(comp);
                    structuralApplied = true;
                }
            }
            else // RemoveComponent (by name)
            {
                // Collected FIRST, then removed: e.remove() moves the entity to a new
                // table, so removing inside e.each() (which iterates the current
                // table's type) would corrupt the walk and could drop the wrong id.
                const std::vector<flecs::id_t> named = componentsNamed(e, s.component);
                if (named.size() == 1)
                {
                    e.remove(named.front());
                    structuralApplied = true;
                }
                else if (named.size() > 1)
                {
                    // Removing them all would destroy data nobody pointed at.
                    rpe::logf(rpe::LogLevel::Warning, "rpe.mirror",
                              "remove component \"%s\": %d components of the entity have that short name - none was removed. "
                              "Give the full path (or remove by id).",
                              qPrintable(s.component), static_cast<int>(named.size()));
                }
            }
        }
        // A structural edit forces every affected list to be recomputed THIS pump (or,
        // for the sliced entity scan, restarted) — and each is re-published only if
        // it actually changed. The last-published caches are deliberately NOT cleared
        // here: the resync that accompanies a structural edit re-publishes them, and a
        // cleared cache went out as an EMPTY list. With a world big enough that the
        // entity scan spans several pumps, the GUI then sat on an empty entity list
        // for those pumps and lost the selection.

        // ── Value edits (GUI -> sim) ──────────────────────────────────────────────
        // Each edit goes to the entity + component it was MADE on (fixed when it was
        // queued), not to whatever is selected now: an inline editor commits on
        // focus-out — in the same click that selects another entity — so by the time
        // this pump runs, the selection has often moved on and the same leaf path
        // exists on the new target too. Applying by current selection wrote the value
        // into the wrong entity.
        //
        // Applied here, before any read, and announced right away: an OnSet observer
        // may restructure the entity, and nothing below holds a pointer across it
        // (the listing re-checks the archetype, the value read re-fetches).
        for (const MirrorChannel::EditRequest& ed : in.edits)
        {
            void* ptr = nullptr;
            rttr::type t = rttr::type::get<void>();
            uint64_t compId = 0;
            if (!_resolveEditTarget(world, ed.entity, ed.component, ptr, t, compId))
            {
                continue; // target gone (destroyed / component removed) — nothing to write
            }
            // The UI never offers an editor on a read-only path (rpe::readOnlyReason);
            // refuse here too, so an API caller can't write around it.
            if (!readOnlyReason(t, ed.path).isEmpty())
            {
                continue;
            }
            rttr::variant access = TypeBridge::wrap(t, ptr);
            if (!access.is_valid())
            {
                continue;
            }
            rttr::instance inst(access);
            if (bridge::setValueByPath(inst, ed.path, ed.value))
            {
                // Announce the write like a hand-written set<T>() would: OnSet observers
                // and query change detection see inspector edits too.
                ecs_modified_id(world.c_ptr(), static_cast<ecs_entity_t>(ed.entity), compId);
            }
            if (ed.entity == entity && ed.component == component)
            {
                // Force an echo of what was ACTUALLY stored — the GUI shows the typed
                // value optimistically, and a clamped/rejected write must correct it
                // even when the stored value renders the same as the last one sent.
                _lastValueStr.remove(ed.path);
            }
        }

        // The GUI reset its view (re-selected the same entity/component, or its
        // selection was cleared and restored) and wants the data resent. The GUI can
        // raise this at ~30 Hz, so it MUST be cheap: re-publish the already-cached
        // lists rather than forcing an expensive full re-scan (that feedback loop —
        // slow sim → resync every frame → full scan every frame — is what pins the
        // simulation at a few fps). The interest values are re-read below (cheap: a
        // handful of watched paths).
        if (in.resync)
        {
            _lastValueStr.clear();
            _ch->publishEntities(_lastEntities);
        }
        const bool resend = in.resync || _resendLists;
        _resendLists = false;
        if (resend)
        {
            _ch->publishComponentRows(_lastCompRows);
            _ch->publishCatalogEntries(_lastCatalog);
            _ch->publishPrefabs(_lastPrefabs);
            _ch->publishTargetCandidates(_lastTargets);
        }

        // Interest changed → reset per-leaf dedup so the new selection refreshes fully.
        if (entity != _lastInterestEntity || component != _lastInterestComponent)
        {
            _lastValueStr.clear();
            _lastInterestEntity = entity;
            _lastInterestComponent = component;
        }

        // ── Entity list ──────────────────────────────────────────────────────────
        // Show every entity (named or not — labelled by name, else prefab name,
        // else id) that has at least one *bridged* component, so the inspector
        // lists exactly the entities it can show. Optionally filtered to those
        // carrying the required component (matched by short name). This scans all
        // entities, so it is throttled on WALL CLOCK (not pump count): a per-N-pumps
        // gate ties the scan rate to the frame rate — on a fast sim that produced a
        // full-world scan burst (and a frame-time spike) every fraction of a second.
        const auto scanNow = std::chrono::steady_clock::now();
        const bool requiredChanged = (required != _lastRequired);
        _lastRequired = required;
        // While the list is EMPTY (nothing selected/inspectable) poll more eagerly, so
        // a freshly spawned / plugin-loaded entity appears promptly instead of after a
        // full scan interval — there's nothing to fall back on to force a rescan here.
        // Cheap in this state: a filtered query visits ~nothing, and an empty result
        // appends nothing; capped at 10 Hz so it never becomes a per-frame full scan.
        const std::chrono::duration<double> entityScanGap { _entityScanGapSec.load(std::memory_order_relaxed) };
        const auto effGap = (_lastEntities.isEmpty() && entityScanGap.count() > 0.1)
            ? std::chrono::duration<double>(0.1)
            : entityScanGap;
        const bool scanDue = requiredChanged || structuralApplied
            || (scanNow - _lastEntityScan >= effGap);

        // A filter/structural change invalidates an in-flight cycle: restart with
        // fresh parameters instead of finishing a stale pass.
        if ((requiredChanged || structuralApplied) && _scanActive)
        {
            _scanActive = false;
        }

        if (!_scanActive && scanDue && _haveQuery)
        {
            // ── Begin a scan cycle ────────────────────────────────────────────────
            const auto beginT0 = std::chrono::steady_clock::now();
            const QString reqShort = required.isEmpty() ? QString() : shortName(required);

            // Refresh the set of bridged component ids (and locate the required one).
            // String work (flecs path allocation + registry lookup) per component
            // TYPE — skipped entirely when nothing could have changed: the type
            // count only ever grows, and bridge registrations bump the registry
            // generation.
            const int compCount = _componentQuery.count();
            const uint64_t bridgeGen = TypeBridge::registryGeneration();
            if (compCount != _lastComponentCount || bridgeGen != _bridgeGen
                || requiredChanged || _bridgedIds.empty())
            {
                _lastComponentCount = compCount;
                _bridgeGen = bridgeGen;
                _bridgedIds.clear();
                _reqId = 0;

                _componentQuery.each([&](flecs::entity comp) {
                    const char* cn = comp.name();
                    if (!cn || cn[0] == '\0')
                    {
                        return;
                    }
                    const flecs::string path = comp.path(".", "");
                    const char* pc = path.c_str();
                    if (!pc)
                    {
                        return; // no path → nothing to resolve (also avoids string_view(nullptr))
                    }
                    if (isFlecsBuiltinPath(QString::fromUtf8(pc)))
                    {
                        return; // skip flecs' own components
                    }
                    if (TypeBridge::resolveByName(pc).is_valid())
                    {
                        _bridgedIds.insert(comp.raw_id());
                    }
                });

                // The required component, resolved by the rule the host's name implies
                // (rpe::matchComponentName — full path, then scope suffix, then leaf
                // only for an unscoped name). Matching the leaf alone used to let
                // "game::Stats" select ai::Stats when both exist.
                if (!required.isEmpty())
                {
                    const ComponentNameMatch m = matchComponentName(world, required);
                    _reqId = m.component.is_valid() ? m.component.raw_id() : 0;
                    if (_warnedRequired != required && (m.ambiguous() || !m.component.is_valid()))
                    {
                        _warnedRequired = required;
                        if (m.ambiguous())
                        {
                            rpe::logf(rpe::LogLevel::Warning, "rpe.mirror", "required component \"%s\" matches %d components (%s) \u2014 using \"%s\". "
                                     "Give the full path to choose.",
                                     qPrintable(required), static_cast<int>(m.candidates.size()),
                                     qPrintable(m.candidates.join(QStringLiteral(", "))),
                                     qPrintable(m.candidates.first()));
                        }
                        else
                        {
                            rpe::logf(rpe::LogLevel::Warning, "rpe.mirror", "required component \"%s\" not found in the world \u2014 the entity list "
                                     "stays empty until it is registered.%s",
                                     qPrintable(required),
                                     required.contains(QLatin1Char('.')) || required.contains(QStringLiteral("::"))
                                         ? " (A scoped name only matches that scope, never another namespace's "
                                           "same-named component.)"
                                         : "");
                        }
                    }
                }
            }

            // Narrow the entity query to the required component: flecs then visits ONLY
            // entities that have it, instead of every entity in the world. Rebuilt
            // whenever the RESOLVED id changes — not just the filter text: a required
            // component registered after the filter was set (plugin load order)
            // resolves later, and the query must follow it.
            const uint64_t wantQueryReq = reqShort.isEmpty() ? 0 : _reqId;
            if (requiredChanged || wantQueryReq != _queryReqId || !_queryBuilt)
            {
                flecs::world w = world; // the (non-staged) world in immediate mode
                _entityQuery = wantQueryReq ? w.query_builder().with(wantQueryReq).build()
                                            : w.query_builder().with(flecs::Any).build();
                _queryReqId = wantQueryReq;
                _queryBuilt = true;
            }

            // Fast id snapshot, TABLE-wise (no labels, no per-entity component
            // walks) — bounded by the table count, so it stays cheap even when the
            // labelling work below is spread over many pumps.
            _scanIds.clear();
            _scanPos = 0;
            _scanStaging.clear();
            _scanVerdict.clear();
            _scanTruncated = false;
            _scanReqShort = reqShort;
            constexpr size_t kMaxSnapshot = 1000000; // memory bound, far above any browsable set
            _entityQuery.run([&](flecs::iter& it) {
                while (it.next())
                {
                    for (size_t i = 0; i < it.count(); ++i)
                    {
                        if (_scanIds.size() >= kMaxSnapshot)
                        {
                            it.fini(); // left unfinished on purpose; flecs calls it a leak
                            return;
                        }
                        _scanIds.push_back(it.entity(i).id());
                    }
                }
            });
            // When the cap will bite, walk the ids in ID order. The snapshot is taken
            // table by table, so its order follows ARCHETYPES: adding a component to
            // an entity moves it to another table and could push it past the cap —
            // an unrelated structural change reshuffled which entities were listed,
            // and the selected one could silently drop out (the GUI then treats it as
            // deleted and selects a neighbour). Id order doesn't move with archetypes.
            if (_scanIds.size() > static_cast<size_t>(kMaxListedEntities) && _scanIds.size() <= kMaxSortedSnapshot)
            {
                std::sort(_scanIds.begin(), _scanIds.end());
            }
            _scanActive = true;
            _scanWorkMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - beginT0).count();
        }

        if (_scanActive)
        {
            // ── One budgeted slice ────────────────────────────────────────────────
            // The bridged/required check is resolved per TABLE (all entities of a
            // table share their type), so the per-entity work is a hash lookup plus
            // the label build for actual matches.
            const double budget = _scanBudgetMs.load(std::memory_order_relaxed);
            const auto sliceT0 = std::chrono::steady_clock::now();
            const uint64_t reqId = _reqId;
            const bool reqEmpty = _scanReqShort.isEmpty();
            size_t processed = 0;
            // Does this entity belong in the list? Decided per TABLE (all entities of a
            // table share their type), cached for the cycle.
            const auto qualifies = [&](const flecs::entity& ent) -> bool {
                if (!ent.is_alive())
                {
                    return false;
                }
                const void* tbl = ecs_get_table(world.c_ptr(), ent.id());
                quint8 v = 0;
                const auto itv = _scanVerdict.constFind(tbl);
                if (itv != _scanVerdict.constEnd())
                {
                    v = itv.value();
                }
                else
                {
                    const ecs_type_t* type = tbl ? ecs_table_get_type(static_cast<const ecs_table_t*>(tbl)) : nullptr;
                    if (type)
                    {
                        for (int32_t k = 0; k < type->count; ++k)
                        {
                            const uint64_t rid = type->array[k];
                            if (_bridgedIds.count(rid))
                            {
                                v |= 1;
                            }
                            if (reqId && rid == reqId)
                            {
                                v |= 2;
                            }
                        }
                    }
                    _scanVerdict.insert(tbl, v);
                }
                return (v & 1) && (reqEmpty || (v & 2));
            };
            while (_scanPos < _scanIds.size())
            {
                if (_scanStaging.size() >= kMaxListedEntities)
                {
                    _scanTruncated = true;
                    _scanPos = _scanIds.size();
                    break;
                }
                const flecs::entity ent = world.entity(_scanIds[_scanPos]);
                ++_scanPos;
                ++processed;
                if (qualifies(ent))
                {
                    _scanStaging.append({ static_cast<qulonglong>(ent.id()), entityLabel(ent) });
                }
                // Budget check every 32 entities: guarantees forward progress even
                // with a microscopic budget, and keeps the clock reads rare.
                if ((processed & 31u) == 0 && budget > 0.0
                    && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sliceT0).count() >= budget)
                {
                    break;
                }
            }
            _scanWorkMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sliceT0).count();

            if (_scanPos >= _scanIds.size())
            {
                // ── Cycle complete: publish + reschedule ─────────────────────────
                // The cap must never drop the entity the user is looking at: the GUI
                // would take its absence as a deletion and move the selection.
                if (_scanTruncated && entity != 0)
                {
                    const flecs::entity sel = world.entity(static_cast<flecs::entity_t>(entity));
                    const bool listed = std::any_of(_scanStaging.cbegin(), _scanStaging.cend(),
                                                    [&](const MirrorChannel::EntityEntry& x) { return x.id == entity; });
                    if (!listed && qualifies(sel))
                    {
                        _scanStaging.append({ entity, entityLabel(sel) });
                    }
                }
                if (_scanStaging != _lastEntities)
                {
                    _lastEntities = _scanStaging;
                    _ch->publishEntities(_scanStaging);
                }
                _stats.lastScanMs = _scanWorkMs;
                if (_scanWorkMs > _stats.maxScanMs)
                {
                    _stats.maxScanMs = _scanWorkMs;
                }
                _scanActive = false;
                _scanVerdict.clear();
                _lastEntityScan = std::chrono::steady_clock::now(); // next cycle after the gap
            }
        }

        // ── Add-component catalog ──────────────────────────────────────────────────
        // The set of bridged component names in the world, for the GUI's "add
        // component" picker. It only changes when a component TYPE is registered (the
        // count of component entities grows) or a bridge registration lands (the
        // registry generation moves) — so it is rescanned exactly then, not on a
        // timer. On a timer it used to walk every component in the world every 2 s,
        // on the sim thread, unsliced: with a few thousand components that was a
        // periodic multi-hundred-ms stall.
        const int catalogCompCount = _haveQuery ? _componentQuery.count() : -1;
        const uint64_t catalogGen = TypeBridge::registryGeneration();
        const bool catalogStale = !_catalogScanned || catalogCompCount != _catalogCompCount
            || catalogGen != _catalogBridgeGen;
        // Two things the count + generation can't see: a component RENAMED (or moved
        // to another scope) after it was scanned, and one component unloaded while
        // another loaded within the same pump (count unchanged). Both are caught by
        // the GUI asking for a refresh when an Add menu opens — where it matters —
        // and, as a backstop, a slow periodic rescan. (Not the old 2 s timer: that
        // full walk was the periodic sim stall; memoised it is cheap, but not free.)
        constexpr std::chrono::seconds kCatalogSafetyGap { 10 };
        const bool catalogDue = in.catalogRefresh || scanNow - _lastCatalogFullScan >= kCatalogSafetyGap;
        if (catalogStale || catalogDue || structuralApplied)
        {
            _catalogScanned = true;
            _lastCatalogFullScan = scanNow;
            _catalogCompCount = catalogCompCount;
            _catalogBridgeGen = catalogGen;
            const auto catT0 = std::chrono::steady_clock::now();
            // Addable = bridged data components + zero-size TAGS (presence markers
            // need no bridge — there is nothing to inspect, only add/remove) + the
            // relationships, with their suggested targets. Full scoped paths, so the
            // GUI's add picker can group by namespace.
            AddCatalogOptions catOpts;
            catOpts.pairRelations = in.pairRelations;
            const QVector<MirrorChannel::CatalogEntry> catalog = buildAddCatalog(world, catOpts);
            if (catalog != _lastCatalog)
            {
                _lastCatalog = catalog;
                _ch->publishCatalogEntries(catalog);
            }
            // The targets "Other target…" offers — only while some relationship can
            // take any entity (a OneOf one lists its own).
            const bool anyOpenRelation = std::any_of(catalog.begin(), catalog.end(), [](const MirrorChannel::CatalogEntry& c) {
                return c.pair != MirrorChannel::PairUse::None && !c.targetsFixed;
            });
            QVector<MirrorChannel::TargetEntry> targets;
            if (anyOpenRelation)
            {
                targets = pairTargetCandidates(world);
            }
            if (targets != _lastTargets)
            {
                _lastTargets = targets;
                _ch->publishTargetCandidates(targets);
            }
            _stats.lastCatalogMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - catT0).count();
            ++_stats.catalogScans;
        }

        // A change to the group tags must invalidate the prefab list NOW. It used to
        // wait for the 2 s catalog tick: setPrefabGroups() raises a resync, and the
        // resync path deliberately re-publishes the CACHED lists rather than
        // rescanning — so the GUI kept being handed the ungrouped list it already had
        // until the timer came round.
        const bool groupsChanged = (in.prefabGroups != _lastPrefabGroups);
        _lastPrefabGroups = in.prefabGroups;
        if (groupsChanged)
        {
            // New tag set → the old diagnosis no longer applies.
            _warnedNoPrefabMatch = false;
        }
        // Prefabs DO come and go at runtime, and are cheap to list (one query over
        // prefab entities), so they keep the periodic cadence (setScanIntervalsMs'
        // second argument) — plus an immediate rescan on a structural edit or a
        // change of group tags.
        const bool scanPrefabs = structuralApplied || groupsChanged || in.catalogRefresh
            || (scanNow - _lastCatalogScan
                >= std::chrono::duration<double>(_catalogScanGapSec.load(std::memory_order_relaxed)));
        if (scanPrefabs)
        {
            _lastCatalogScan = scanNow;

            // ── Spawnable prefabs (add-entity picker) ─────────────────────────────
            // On the same cadence: prefab entities, filtered by the required component
            // (reusing the entity-list filter), each filed under the first host group
            // tag it carries. Only prefabs with a name are offered (spawn needs a
            // handle; the id is the spawn key).
            std::vector<std::pair<QString, uint64_t>> groupTags; // (name, tag id)
            groupTags.reserve(static_cast<size_t>(in.prefabGroups.size()));
            for (const QString& g : in.prefabGroups)
            {
                // Group tags are arbitrary named entities (plain tags), not necessarily
                // components — look them up by name/path, not via the component query.
                const flecs::entity te = world.lookup(g.toUtf8().constData());
                if (te.is_valid())
                {
                    groupTags.emplace_back(g, te.raw_id());
                    _unresolvedGroups.remove(g); // resolved now (late plugin, say)
                }
                else if (!_unresolvedGroups.contains(g))
                {
                    // Say it ONCE per name. A tag that can't be found used to fail
                    // silently: every prefab simply came back ungrouped, which reads
                    // as "grouping is broken" rather than "this name is wrong".
                    // lookup()'s separator is "::" — a dotted spelling never matches.
                    _unresolvedGroups.insert(g);
                    rpe::logf(rpe::LogLevel::Warning, "rpe.mirror", "prefab group tag \"%s\" not found in the world \u2014 those prefabs "
                             "stay ungrouped. Pass the tag's full path (\"game::npc::Enemy\") or a "
                             "world.use() alias; a dotted path is not resolved.",
                             qPrintable(g));
                }
            }
            QVector<MirrorChannel::PrefabEntry> prefabs;
            flecs::query<> pq = world.query_builder().with(flecs::Prefab).build();
            pq.each([&](flecs::entity p) {
                if (_reqId != 0 && !p.has(_reqId))
                {
                    return;
                }
                const char* pn = p.name();
                if (!pn || pn[0] == '\0')
                {
                    return;
                }
                QString group;
                for (const auto& [gname, gid] : groupTags)
                {
                    if (p.has(gid))
                    {
                        group = gname;
                        break;
                    }
                }
                prefabs.append({ static_cast<qulonglong>(p.id()), trimPrefabSuffix(QString::fromUtf8(pn)), group });
            });
            std::sort(prefabs.begin(), prefabs.end(),
                      [](const MirrorChannel::PrefabEntry& a, const MirrorChannel::PrefabEntry& b) {
                          return a.group != b.group ? a.group < b.group : a.name < b.name;
                      });

            int grouped = 0;
            for (const MirrorChannel::PrefabEntry& p : prefabs)
            {
                grouped += p.group.isEmpty() ? 0 : 1;
            }

            // ── The last silent failure: every tag resolved, prefabs were found, and
            // still nothing matched. has(tag) is asked of the PREFAB, so this means
            // the tags simply aren't on it — which looks identical to "grouping is
            // broken" from the GUI. Name the two near-misses that produce it, since
            // both are easy to write by accident. Diagnosed once per tag set, and
            // only down this path, so the steady state pays nothing.
            if (!groupTags.empty() && !prefabs.isEmpty() && grouped == 0 && !_warnedNoPrefabMatch)
            {
                _warnedNoPrefabMatch = true;
                for (const auto& [gname, gid] : groupTags)
                {
                    bool asRelation = false; // added as a PAIR (gid, *) — a pair id is
                    bool asTarget = false;   // not the tag id, so has(gid) says no
                    for (const MirrorChannel::PrefabEntry& pe : prefabs)
                    {
                        const flecs::entity p = world.entity(static_cast<flecs::entity_t>(pe.id));
                        asRelation = asRelation || p.has(gid, flecs::Wildcard);
                        asTarget = asTarget || p.has(flecs::Wildcard, gid);
                    }
                    // A plain query skips prefabs, so this counts ordinary entities:
                    // the tag being on the INSTANCES rather than on the prefab.
                    int onInstances = 0;
                    world.query_builder().with(gid).build().each(
                        [&](flecs::entity) { ++onInstances; });

                    rpe::logf(rpe::LogLevel::Warning, "rpe.mirror", "prefab group tag \"%s\" exists but no prefab carries it, so all "
                             "%d prefab(s) stay ungrouped.%s%s%s Add the tag to the PREFAB entity "
                             "itself (instances inherit it through is_a).",
                             qPrintable(gname), prefabs.size(),
                             onInstances ? " It IS on " : "",
                             onInstances ? qPrintable(QStringLiteral("%1 non-prefab entit%2 \u2014 added to the "
                                                                    "instances instead of the prefab?")
                                                          .arg(onInstances)
                                                          .arg(onInstances == 1 ? "y" : "ies"))
                                         : "",
                             (asRelation || asTarget)
                                 ? " A prefab uses it as a PAIR, not a plain tag \u2014 a pair id is not "
                                   "the tag id, so it cannot match."
                                 : "");
                }
            }

            if (prefabs != _lastPrefabs)
            {
                _lastPrefabs = prefabs;
                _ch->publishPrefabs(prefabs);
            }
        }

        // ── Auto-pin rules → concrete targets ──────────────────────────────────────
        // Re-resolved when the rules change and a few times a second, so an entity
        // created (or destroyed and created again) is picked up by itself.
        if (in.autoPinsChanged)
        {
            _autoRules = in.autoPins;
            _autoGeneration = in.autoPinsGeneration;
            _autoRuleCompsValid = false;
        }
        if (in.autoPinsChanged || !_autoRules.isEmpty() || !_autoTargets.isEmpty())
        {
            const auto now = std::chrono::steady_clock::now();
            if (in.autoPinsChanged || resend || now >= _autoNext)
            {
                _autoNext = now + std::chrono::milliseconds(250);
                QVector<MirrorChannel::AutoPinTarget> targets = _resolveAutoPins(world);
                if (in.autoPinsChanged || resend || targets != _autoTargets)
                {
                    _autoTargets = std::move(targets);
                    _ch->publishAutoPinTargets(_autoTargets, _autoGeneration);
                }
            }
        }

        // ── Pinned watches (independent of the selection) ──────────────────────────
        // Apply queued pin edits, then mirror every pinned leaf — pins keep flowing
        // for entities/components that are NOT selected, feeding the watch widget.
        if (!in.pinEdits.empty() || !in.pins.isEmpty() || !_autoTargets.isEmpty())
        {
            // A registry change (e.g. a plugin unregistering/registering its types on
            // unload/reload) can invalidate the cached pin types — an unregistered
            // rttr::type stays is_valid() (RTTR has no unregister), so it wouldn't be
            // re-resolved otherwise. Drop the cache so every pin re-resolves against
            // the current bridge. Registry changes are rare, so this costs nothing at
            // steady state. (The selected-component listing is already generation-gated
            // via _compsGen; and every value read is guarded by TypeBridge::wrap, which
            // returns invalid for an unregistered type — so no unloaded code is ever
            // called regardless.)
            const uint64_t pinGen = TypeBridge::registryGeneration();
            if (pinGen != _pinGen)
            {
                _pinRt.clear();
                _pinGen = pinGen;
                for (PinPathCache& c : _watchedPaths)
                {
                    c = {}; // its properties may belong to the types just unregistered
                }
            }
            const auto dedupKey = [](const MirrorChannel::PinKey& k) {
                return QStringLiteral("%1|%2|%3").arg(k.entity).arg(k.component, k.path);
            };
            // A component NAME that findComponentEntity couldn't find stays unfindable
            // until the component set or the bridge registry changes. The lookup builds
            // a query and walks every component type, so without this a pin whose
            // type isn't loaded (plugin load order) paid it on every pump.
            const QPair<int, uint64_t> pinWorldState { _haveQuery ? _componentQuery.count() : -1, pinGen };
            const auto knownMissing = [&](const QString& name) {
                const auto it = _pinMissing.constFind(name);
                return it != _pinMissing.constEnd() && it.value() == pinWorldState;
            };
            // Entity + component-pointer + type resolution for one pin. Component id
            // AND RTTR type are cached by name — resolveByName takes a registry
            // mutex + string work, far too heavy per pin per pump. A stale id
            // (dead/re-created component entity) re-resolves once.
            // By the component's own path, not the pin's spelling of it: the two agree
            // for a listed component, and a leaf name must not pick another's type.
            const auto typeOfComponent = [](const flecs::entity& comp) {
                const flecs::Component* cd = comp.try_get<flecs::Component>();
                const flecs::string p = comp.path(".", "");
                return resolveComponentType(p.c_str() ? QString::fromUtf8(p.c_str()) : QString(), cd ? cd->size : 0);
            };
            const auto resolvePin = [&](const MirrorChannel::PinKey& k, void*& ptrOut, rttr::type& tOut, uint64_t& cidOut) -> bool {
                flecs::entity pe = world.entity(k.entity);
                if (!pe.is_alive())
                {
                    return false;
                }
                // Id-addressed (data-carrying pair): resolve directly by the pair id +
                // ecs_get_typeid, exactly as the selected-component listing does. Pairs
                // have no flecs name, so findComponentEntity/resolveByName can't reach
                // them. NOTE: rttr::type::get<void>() reports is_valid()==true, so a
                // freshly-defaulted PinResolve.rtype (void) must NOT be treated as
                // resolved — gate on compId (0 = never resolved) and reject void.
                if (k.rawId != 0)
                {
                    PinResolve pr = _pinRt.value(k.component);
                    if (pr.compId == 0)
                    {
                        const ecs_entity_t tid = ecs_get_typeid(world.c_ptr(), k.rawId);
                        if (tid == 0)
                        {
                            return false;
                        }
                        const flecs::string tp = world.entity(tid).path(".", "");
                        const flecs::Component* pcd = world.entity(tid).try_get<flecs::Component>();
                        pr.rtype = resolveComponentType(tp.c_str() ? QString::fromUtf8(tp.c_str()) : QString(), pcd ? pcd->size : 0);
                        pr.compId = k.rawId;
                        if (pr.rtype.is_valid() && pr.rtype != rttr::type::get<void>())
                        {
                            _pinRt.insert(k.component, pr);
                        }
                    }
                    tOut = pr.rtype;
                    cidOut = k.rawId;
                    if (!tOut.is_valid() || tOut == rttr::type::get<void>())
                    {
                        return false;
                    }
                    ptrOut = pe.try_get_mut(k.rawId); // nullptr (not a panic) if removed
                    return ptrOut != nullptr;
                }
                PinResolve pr = _pinRt.value(k.component);
                if (pr.compId == 0 || !world.entity(pr.compId).is_alive())
                {
                    if (knownMissing(k.component))
                    {
                        return false;
                    }
                    const flecs::entity comp = findComponentEntity(world, k.component);
                    if (!comp.is_valid())
                    {
                        _pinMissing.insert(k.component, pinWorldState);
                        return false;
                    }
                    _pinMissing.remove(k.component);
                    // Data components only — get_mut on a tag/plain-entity id asserts
                    // in debug flecs builds (see the selected-component listing).
                    const flecs::Component* cd = comp.try_get<flecs::Component>();
                    if (!cd || cd->size <= 0)
                    {
                        return false;
                    }
                    pr.compId = comp.raw_id();
                    pr.rtype = typeOfComponent(comp);
                    _pinRt.insert(k.component, pr);
                }
                else if (!pr.rtype.is_valid())
                {
                    // Never cache an invalid type: the bridge registration may land
                    // after the pin was created (plugin load order) — retry.
                    pr.rtype = typeOfComponent(world.entity(pr.compId));
                    if (pr.rtype.is_valid())
                    {
                        _pinRt.insert(k.component, pr);
                    }
                }
                tOut = pr.rtype;
                cidOut = pr.compId;
                if (!tOut.is_valid())
                {
                    return false;
                }
                // try_get_mut (not get_mut): returns nullptr instead of panicking when
                // the component was removed from a still-living entity — that nullptr is
                // exactly the "component gone" signal the dead-pin classifier acts on.
                ptrOut = pe.try_get_mut(pr.compId);
                return ptrOut != nullptr;
            };

            for (auto& [k, v] : in.pinEdits)
            {
                // Echo the value as it is after this, applied or not (a refused edit
                // must not leave the consumer's own echo on screen).
                _lastPinStr.remove(dedupKey(k));
                void* pp = nullptr;
                rttr::type pt = rttr::type::get<void>();
                uint64_t cid = 0;
                if (!resolvePin(k, pp, pt, cid))
                {
                    continue;
                }
                if (!readOnlyReason(pt, k.path).isEmpty())
                {
                    continue; // read-only: same rule as the grid and the watch list
                }
                rttr::variant access = TypeBridge::wrap(pt, pp);
                if (!access.is_valid())
                {
                    continue;
                }
                rttr::instance pinst(access);
                if (bridge::setValueByPath(pinst, k.path, v))
                {
                    // Announce the write like a hand-written set<T>() would: OnSet
                    // observers and query change detection see inspector edits too.
                    ecs_modified_id(world.c_ptr(), k.entity, cid);
                }
            }

            // Everything watched: the pins, then the auto-pin targets not pinned too.
            const int manualCount = in.pins.size();
            QVector<MirrorChannel::PinKey> watched = in.pins;
            QVector<int> watchedDecimals(manualCount, -1); // a pin list line's decimals=
            for (const MirrorChannel::AutoPinTarget& t : _autoTargets)
            {
                const bool known = t.rule >= 0 && t.rule < _autoRules.size();
                const bool watchOnly = known && _autoRules[t.rule].watchOnly;
                if (!watchOnly && !in.pins.contains(t.key))
                {
                    watched.append(t.key);
                    watchedDecimals.append(known ? _autoRules[t.rule].decimals : -1);
                }
            }

            // The watched set changed → clear the dedup so newly watched leaves
            // publish immediately (and dropped ones stop occupying the cache). Also
            // whenever the consumer sent its pins or rules: it may have dropped and
            // made again rows whose values haven't changed since (a line removed and
            // put back, the channel set again) — they'd show "…" until a change.
            if (watched != _lastPins || in.resync || in.pinsChanged || in.autoPinsChanged)
            {
                if (watched != _lastPins)
                {
                    _watchedKeys.clear();
                    _watchedKeys.reserve(watched.size());
                    for (const MirrorChannel::PinKey& k : watched)
                    {
                        _watchedKeys.append(dedupKey(k));
                    }
                    _watchedPaths.assign(static_cast<size_t>(watched.size()), {});
                }
                _lastPins = watched;
                _lastPinStr.clear();
            }

            std::vector<MirrorChannel::PinValue> pinUpdates;
            std::vector<QString> pinUpdateKeys; // parallel: the channel's key for each
            QVector<MirrorChannel::PinKey> deadPins;
            for (int wi = 0; wi < watched.size(); ++wi)
            {
                if (in.pinValuesPaused && wi >= manualCount)
                {
                    break; // nobody sees these values now (a pin is still checked: gone?)
                }
                const MirrorChannel::PinKey& k = watched[wi];
                void* pp = nullptr;
                rttr::type pt = rttr::type::get<void>();
                uint64_t cid = 0;
                if (!resolvePin(k, pp, pt, cid))
                {
                    if (wi >= manualCount)
                    {
                        continue; // an auto-pin target: the next resolve drops it
                    }
                    // The pin didn't resolve. Report it as DEAD only when its target is
                    // provably GONE — the entity was destroyed, or the component was
                    // removed from a still-living entity — so the watch widget can drop
                    // the row. A pin that's merely unresolvable for now (its bridge type
                    // hasn't registered yet — plugin load order) is KEPT so it resumes
                    // when the type appears.
                    const flecs::entity pe = world.entity(k.entity);
                    bool dead = !pe.is_alive();
                    if (!dead && k.rawId != 0)
                    {
                        dead = !ecs_has_id(world.c_ptr(), k.entity, k.rawId); // pair removed
                    }
                    else if (!dead && !knownMissing(k.component))
                    {
                        const flecs::entity comp = findComponentEntity(world, k.component);
                        // comp still exists globally but the entity no longer has it →
                        // removed. (comp invalid = type gone / not loaded → ambiguous → keep.)
                        dead = comp.is_valid() && !ecs_has_id(world.c_ptr(), k.entity, comp.raw_id());
                    }
                    if (dead)
                    {
                        deadPins.push_back(k);
                    }
                    continue;
                }
                if (in.pinValuesPaused)
                {
                    continue;
                }
                rttr::variant access = TypeBridge::wrap(pt, pp);
                if (!access.is_valid())
                {
                    continue;
                }
                rttr::instance pinst(access);
                rttr::variant val = _readPinPath(pinst, _watchedPaths[static_cast<size_t>(wi)], k.path);
                const QString& kk = _watchedKeys[wi];
                if (!val.is_valid())
                {
                    // The component is there, the path isn't (an index past the end, a
                    // map key gone…): say so once, rather than leave the watch showing
                    // the last value as if it were current.
                    if (_lastPinStr.value(kk) != kPinMissing)
                    {
                        _lastPinStr.insert(kk, kPinMissing);
                        pinUpdates.push_back({ k, rttr::variant(), true, QString() });
                        pinUpdateKeys.push_back(kk);
                    }
                    continue;
                }
                // A whole array / struct is compared by its content (a leaf: its text,
                // at the line's decimals= when it asks for more than the display has).
                QString s;
                const int dec = watchedDecimals.value(wi, -1);
                const rttr::type vt = TypeRenderer::rawType(val.get_type());
                if (dec > TypeRenderer::floatDecimals() && (vt == rttr::type::get<double>() || vt == rttr::type::get<float>()))
                {
                    s = TypeRenderer::floatingText(val.to_double(), dec);
                }
                else
                {
                    s = TypeRenderer::summaryString(val);
                }
                if (_lastPinStr.value(kk) == s)
                {
                    continue;
                }
                _lastPinStr.insert(kk, s);
                pinUpdates.push_back({ k, std::move(val), false, s }); // the text made here, not from the copy
                pinUpdateKeys.push_back(kk);
            }
            if (!pinUpdates.empty())
            {
                _ch->publishPinValues(std::move(pinUpdates), pinUpdateKeys);
            }
            if (!deadPins.empty())
            {
                _ch->publishDeadPins(deadPins);
            }
        }

        if (entity == 0)
        {
            return;
        }
        flecs::entity e = world.entity(entity);

        // The selected entity can stop qualifying BETWEEN the wall-clock entity scans,
        // through a DIRECT world edit the mirror never routed: it was destroyed, or the
        // required component was removed from it. The entity list wouldn't notice until
        // the next scan (up to a scan interval later), leaving a non-matching entity
        // selected with its components on show. Detect it here — every pump, O(1) — and
        // force a prompt rescan (clear the wall-clock gate) so the list drops it and the
        // GUI deselects; publish an empty component list so the panel clears at once
        // rather than lingering on the stale rows.
        const bool gone = !e.is_alive();
        const bool failsFilter = !gone && !required.isEmpty() && _reqId != 0
            && !ecs_has_id(world.c_ptr(), entity, _reqId);
        if (gone || failsFilter)
        {
            _lastEntityScan = {}; // bypass the 0.5s gate → rescan next pump
            _compsEntity = 0;     // invalidate the component-list cache
            // Clear the panel ONCE (on the transition), not every pump until the entity
            // list drops the entity and the GUI re-points interest at a neighbour.
            if (!_lastCompRows.isEmpty())
            {
                _lastCompRows.clear();
                _ch->publishComponentRows({});
            }
            return;
        }

        // ── Components of the interest entity + resolve the selected one ──────────
        // Rebuilt only when the entity or its ARCHETYPE (flecs table) changes —
        // add/remove component moves the entity to another table, so the table
        // pointer is a exact, O(1) change detector. Building the list walks every
        // component doing a string allocation + registry lookup each; doing that
        // every pump was a constant per-frame drag on an uncapped sim.
        // The list also depends on WHICH components are bridged, so a late bridge
        // registration (plugin load order) must rebuild it too — the registry
        // generation catches that; the table alone wouldn't change.
        const void* table = ecs_get_table(world.c_ptr(), e.id());
        const uint64_t compsGen = TypeBridge::registryGeneration();
        if (entity != _compsEntity || table != _compsTable || compsGen != _compsGen)
        {
            _compsEntity = entity;
            _compsTable = table;
            _compsGen = compsGen;
            _selComps.clear();
            _selCompIds.clear();
            _selTypes.clear();
            _selRows.clear();
            e.each([&](flecs::id id) {
                // PAIRS. Which side carries data is flecs' own rule (ecs_get_typeid:
                // the relation's type first, else the target's). A data-carrying
                // pair whose type is bridged becomes a SELECTABLE, editable row
                // ("Damage \u2192 Fire"); dataless pairs stay badge rows. flecs-internal
                // relations (ChildOf/IsA/Identifier…) stay hidden.
                if (id.is_pair())
                {
                    const flecs::entity rel = id.first();
                    const char* rn = rel.name();
                    if (!rn || rn[0] == '\0')
                    {
                        return;
                    }
                    const flecs::string rp = rel.path(".", "");
                    const QString relPath = rp.c_str() ? QString::fromUtf8(rp.c_str()) : QString();
                    if (isFlecsBuiltinPath(relPath))
                    {
                        return;
                    }
                    const QString target = pairTargetName(id.second());

                    const ecs_entity_t tid = ecs_get_typeid(world.c_ptr(), id.raw_id());
                    if (tid != 0)
                    {
                        const flecs::entity typeEnt = world.entity(tid);
                        const flecs::string tp = typeEnt.path(".", "");
                        const QString typePath = tp.c_str() ? QString::fromUtf8(tp.c_str()) : QString();
                        const flecs::Component* pcd = typeEnt.try_get<flecs::Component>();
                        const rttr::type rt = resolveComponentType(typePath, pcd ? pcd->size : 0);
                        if (rt.is_valid())
                        {
                            MirrorChannel::ComponentRow row { relPath, target,
                                                              MirrorChannel::RowKind::PairData,
                                                              static_cast<qulonglong>(id.raw_id()),
                                                              typePath };
                            _selComps.append(row.key());
                            _selCompIds.append(id.raw_id());
                            _selTypes.push_back(rt);
                            _selRows.append(row);
                            return;
                        }
                    }
                    _selRows.append({ relPath, target, MirrorChannel::RowKind::Pair,
                                      static_cast<qulonglong>(id.raw_id()), QString() });
                    return;
                }
                if (!id.is_entity())
                {
                    return;
                }
                const char* n = id.entity().name();
                if (!n || n[0] == '\0')
                {
                    return;
                }
                const flecs::string p = id.entity().path(".", "");
                const QString qn = QString::fromUtf8(p.c_str());
                if (isFlecsBuiltinPath(qn))
                {
                    return;
                }
                // Only DATA components are inspectable. A zero-size tag — or a plain
                // entity attached to this entity — has nothing to edit; it is shown
                // as a TAG row (get_mut on a dataless id ASSERTS in debug flecs).
                const flecs::Component* cd = id.entity().try_get<flecs::Component>();
                if (!cd || cd->size <= 0)
                {
                    _selRows.append({ qn, QString(), MirrorChannel::RowKind::Tag,
                                      static_cast<qulonglong>(id.raw_id()), QString() });
                    return;
                }
                // Identify the component by its FULL scoped path ("game.Transform"),
                // which is unique even when two components share a leaf name. The GUI
                // displays the leaf; resolveByName matches the path exactly against
                // the RTTR full name.
                const rttr::type dt = resolveComponentType(qn, cd->size);
                if (!dt.is_valid())
                {
                    return; // data component without a bridge → not inspectable, hidden
                }
                _selComps.append(qn);
                _selCompIds.append(id.raw_id());
                _selTypes.push_back(dt);
                _selRows.append({ qn, QString(), MirrorChannel::RowKind::Data,
                                  static_cast<qulonglong>(id.raw_id()), QString() });
            });
        }
        if (_selRows != _lastCompRows)
        {
            _lastCompRows = _selRows;
            _ch->publishComponentRows(_selRows);
        }

        _pumpSearch(world, in); // uses the listing just refreshed

        const int selIdx = _selComps.indexOf(component);
        if (selIdx < 0)
        {
            return;
        }
        // The row's RTTR type was resolved at listing rebuild (parallel array) —
        // for a data pair this is the type the PAIR carries, not the relation name.
        const rttr::type t = _selTypes[static_cast<size_t>(selIdx)];
        if (!t.is_valid())
        {
            return;
        }
        void* ptr = e.try_get_mut(_selCompIds[selIdx]); // nullptr, not a panic, if gone
        if (!ptr)
        {
            return;
        }

        rttr::variant access = TypeBridge::wrap(t, ptr); // variant holding T*
        if (!access.is_valid())
        {
            return;
        }
        rttr::instance inst(access);

        // Read watched leaves (sim -> GUI), de-duplicated by display string. The
        // paths are pre-split once per interest change — splitPath would otherwise
        // allocate per path per pump, which adds up on a fast (or debug) sim.
        if (paths != _lastPathList)
        {
            _lastPathList = paths;
            _splitPaths.clear();
            _splitPaths.reserve(static_cast<size_t>(paths.size()));
            for (const QString& p : paths)
            {
                _splitPaths.push_back(bridge::splitPath(p));
            }
        }
        std::vector<ValueUpdate> updates;
        for (int i = 0; i < paths.size(); ++i)
        {
            const QString& p = paths[i];
            rttr::variant val = bridge::getValueByPath(inst, _splitPaths[static_cast<size_t>(i)]);
            if (!val.is_valid())
            {
                // It was there: say so once, or the grid would go on showing the last
                // value as if it were current (direct mode blanks such a row).
                if (_lastValueStr.remove(p) > 0)
                {
                    ValueUpdate gone { p, rttr::variant(), entity, component, {} };
                    gone.missing = true;
                    updates.push_back(std::move(gone));
                }
                continue;
            }
            const QString s = TypeRenderer::toDisplayString(val);
            if (_lastValueStr.value(p) == s)
            {
                continue;
            }
            _lastValueStr.insert(p, s);
            // Named elements (rpe/core/NamedElement.h): a name read alone goes as text
            // when it's a view into this thread's memory, and the names inside an
            // array / struct go along as text.
            if (isNamedLabelPath(t, p))
            {
                val = ownedText(val);
            }
            QHash<QString, QStringList> names;
            collectNamedLabels(val, p, names);
            updates.push_back({ p, std::move(val), entity, component, std::move(names) });
        }
        if (!updates.empty())
        {
            _ch->publishValues(std::move(updates));
        }
    }

    rttr::variant EcsMirror::_readPinPath(const rttr::instance& root, PinPathCache& c, const QString& path)
    {
        if (!root.is_valid())
        {
            return {};
        }
        if (!c.built)
        {
            c = {};
            c.built = true;
            c.segs = bridge::splitPath(path);
            c.plain = !c.segs.isEmpty();
            for (const QString& seg : c.segs)
            {
                if (seg.startsWith(QLatin1Char('[')) || seg.startsWith(QLatin1Char('{')))
                {
                    c.plain = false;
                    break;
                }
                c.names.push_back(seg.toStdString());
            }
            if (c.plain)
            {
                c.types.resize(c.names.size());
                c.props.resize(c.names.size());
            }
        }
        if (!c.plain)
        {
            return bridge::getValueByPath(root, c.segs);
        }
        // What getValueByPath does for a path of property names, with each hop's
        // property looked up once for the type it meets there (a value of another
        // type — a polymorphic member — looks it up again).
        rttr::variant cur;
        for (size_t i = 0; i < c.names.size(); ++i)
        {
            const rttr::type t = i == 0 ? root.get_derived_type() : TypeRenderer::rawType(cur.get_type());
            if (!c.types[i] || *c.types[i] != t)
            {
                c.types[i] = t;
                c.props[i] = t.get_property(c.names[i]);
            }
            const rttr::property& p = *c.props[i];
            if (!p.is_valid())
            {
                return {};
            }
            if (i == 0)
            {
                cur = TypeRenderer::unwrap(p.get_value(root));
            }
            else if (TypeRenderer::isNullPointer(cur))
            {
                return {};
            }
            else
            {
                rttr::instance inst(cur);
                cur = TypeRenderer::unwrap(p.get_value(inst));
            }
            if (!cur.is_valid())
            {
                return {};
            }
        }
        return cur;
    }

    void EcsMirror::_buildAutoRuleComps()
    {
        using Rule = MirrorChannel::AutoPinRule;
        // A rule's field must exist on the component's DECLARED type (an [index] /
        // {name} segment is taken on trust: it is resolved per value, like a pin's).
        const auto hasField = [](rttr::type t, const QString& field) {
            for (const QString& seg : field.split(QLatin1Char('.'), Qt::SkipEmptyParts))
            {
                if (seg.startsWith(QLatin1Char('[')) || seg.startsWith(QLatin1Char('{')))
                {
                    return true;
                }
                const rttr::property p = TypeRenderer::rawType(t).get_property(seg.toStdString());
                if (!p.is_valid())
                {
                    return false;
                }
                t = p.get_type();
            }
            return true;
        };
        // Name parts for the similar-name match: split on '_', '.' and "::".
        const auto tokens = [](QString name) {
            name.replace(QLatin1Char(':'), QLatin1Char('_')).replace(QLatin1Char('.'), QLatin1Char('_'));
            return name.split(QLatin1Char('_'), Qt::SkipEmptyParts);
        };
        // Common prefix + common suffix (characters, case-insensitive, not overlapping).
        const auto likeness = [](const QString& a, const QString& b) {
            const int n = std::min(a.size(), b.size());
            int pre = 0;
            while (pre < n && a[pre].toCaseFolded() == b[pre].toCaseFolded())
            {
                ++pre;
            }
            int suf = 0;
            while (suf < n - pre && a[a.size() - 1 - suf].toCaseFolded() == b[b.size() - 1 - suf].toCaseFolded())
            {
                ++suf;
            }
            return pre + suf;
        };

        // The components a written name fits, by name alone: one pin list block puts
        // the same name on hundreds of lines, so it is worked out once.
        struct NameFit
        {
            bool wildcard = false;
            std::vector<int> exact;
            std::vector<std::pair<int, int>> similar; // most alike first
        };
        QHash<QString, NameFit> fits;
        const auto fitOf = [&](const QString& written) -> const NameFit& {
            auto it = fits.find(written);
            if (it != fits.end())
            {
                return it.value();
            }
            NameFit f;
            if (written.contains(QLatin1Char('*')) || written.contains(QLatin1Char('?')))
            {
                f.wildcard = true;
                for (size_t ci = 0; ci < _autoComps.size(); ++ci)
                {
                    const AutoPinComp& c = _autoComps[ci];
                    if (Rule::matches(written, c.path) || Rule::matches(written, c.leaf) || Rule::matches(written, c.scoped))
                    {
                        f.exact.push_back(static_cast<int>(ci));
                    }
                }
                return fits.insert(written, std::move(f)).value();
            }
            // 1. Exact: the leaf, full path or C++ name is the written name.
            // 2. Similar: a component whose name has the same first and last part
            //    (ExtU_…_T ↔ ExtU_…_T, never ExtY_…_T); the most alike one(s) win — a
            //    model or version in the middle of the name may change.
            const bool scopedWritten = written.contains(QLatin1Char('.')) || written.contains(QStringLiteral("::"));
            const QStringList wt = tokens(written);
            for (size_t ci = 0; ci < _autoComps.size(); ++ci)
            {
                const AutoPinComp& c = _autoComps[ci];
                if (c.leaf.compare(written, Qt::CaseInsensitive) == 0 || c.path.compare(written, Qt::CaseInsensitive) == 0
                    || c.scoped.compare(written, Qt::CaseInsensitive) == 0)
                {
                    f.exact.push_back(static_cast<int>(ci));
                    continue;
                }
                const QString name = scopedWritten ? c.scoped : c.leaf;
                const QStringList ct = tokens(name);
                if (wt.isEmpty() || ct.size() < 2 || wt.first().compare(ct.first(), Qt::CaseInsensitive) != 0
                    || wt.last().compare(ct.last(), Qt::CaseInsensitive) != 0)
                {
                    continue;
                }
                f.similar.push_back({ likeness(written, name), static_cast<int>(ci) });
            }
            std::stable_sort(f.similar.begin(), f.similar.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            return fits.insert(written, std::move(f)).value();
        };

        _autoRuleComps.assign(static_cast<size_t>(_autoRules.size()), {});
        TypeUseScope scope; // the types may belong to a plugin
        for (int ri = 0; ri < _autoRules.size(); ++ri)
        {
            const Rule& r = _autoRules[ri];
            const QString written = r.component.trimmed();
            if (written.isEmpty() || r.field.trimmed().isEmpty())
            {
                continue;
            }
            const NameFit& f = fitOf(written);
            AutoRuleComps& rc = _autoRuleComps[static_cast<size_t>(ri)];
            rc.wildcard = f.wildcard;
            for (const int ci : f.exact)
            {
                if (hasField(_autoComps[static_cast<size_t>(ci)].type, r.field))
                {
                    rc.exact.push_back(ci);
                }
            }
            for (const auto& sc : f.similar)
            {
                if (hasField(_autoComps[static_cast<size_t>(sc.second)].type, r.field))
                {
                    rc.similar.push_back(sc);
                }
            }
        }
    }

    QVector<MirrorChannel::AutoPinTarget> EcsMirror::_resolveAutoPins(const flecs::world& world)
    {
        QVector<MirrorChannel::AutoPinTarget> out;
        if (_autoRules.isEmpty() || !_haveQuery)
        {
            return out;
        }
        // Bridged DATA components (path, leaf, type) — rebuilt only when a component
        // type appears or the bridge registry changes.
        const QPair<int, uint64_t> state { _componentQuery.count(), TypeBridge::registryGeneration() };
        if (state != _autoCompsState)
        {
            _autoCompsState = state;
            _autoRuleCompsValid = false;
            _autoComps.clear();
            _componentQuery.each([&](flecs::entity comp) {
                const char* cn = comp.name();
                if (!cn || cn[0] == '\0')
                {
                    return;
                }
                const flecs::Component* cd = comp.try_get<flecs::Component>();
                if (!cd || cd->size <= 0)
                {
                    return; // tags have no fields to watch
                }
                const flecs::string dot = comp.path(".", "");
                if (!dot.c_str())
                {
                    return;
                }
                const QString path = QString::fromUtf8(dot.c_str());
                if (isFlecsBuiltinPath(path))
                {
                    return;
                }
                const rttr::type t = resolveComponentType(path, cd->size);
                if (!t.is_valid())
                {
                    return;
                }
                const flecs::string scoped = comp.path("::", "");
                _autoComps.push_back({ comp.raw_id(), path, QString::fromUtf8(scoped.c_str() ? scoped.c_str() : dot.c_str()),
                                       QString::fromUtf8(cn), t });
            });
        }

        using Rule = MirrorChannel::AutoPinRule;
        if (!_autoRuleCompsValid)
        {
            _autoRuleCompsValid = true;
            _buildAutoRuleComps();
        }

        // A '*' rule on a common component stays bounded. Watch-only rules (the
        // session pins' families) count apart: their targets mirror no values, and
        // they must not be the ones crowded out (pins couldn't follow).
        constexpr int kMaxTargets = 2000;
        constexpr int kMaxWatchTargets = 20000;
        int pinnedCount = 0;
        int watchCount = 0;
        bool capped = false;
        // Targets taken by a rule (the first rule owns a field): entity, component, field.
        using Taken = QSet<QPair<QPair<quint64, int>, QString>>;
        Taken seen;
        Taken seenWatch; // watch-only rules keep their own (they take nothing away)
        ecs_world_t* w = const_cast<ecs_world_t*>(world.c_ptr());
        QHash<ecs_entity_t, QString> labels; // this resolve's entity labels (a rule after another asks again)
        const auto labelOf = [&](ecs_entity_t e) -> const QString& {
            auto it = labels.find(e);
            if (it == labels.end())
            {
                it = labels.insert(e, entityLabel(world.entity(e)));
            }
            return it.value();
        };

        for (int ri = 0; ri < _autoRules.size() && ri < static_cast<int>(_autoRuleComps.size()); ++ri)
        {
            const Rule& r = _autoRules[ri];
            const AutoRuleComps& rc = _autoRuleComps[static_cast<size_t>(ri)];
            if (rc.exact.empty() && rc.similar.empty())
            {
                continue;
            }
            Taken& taken = r.watchOnly ? seenWatch : seen;
            // Put the field of one entity in the list (once per rule kind).
            int& count = r.watchOnly ? watchCount : pinnedCount;
            const int cap = r.watchOnly ? kMaxWatchTargets : kMaxTargets;
            const auto add = [&](ecs_entity_t e, int ci, const QString& label) {
                const AutoPinComp& c = _autoComps[static_cast<size_t>(ci)];
                if (count >= cap)
                {
                    capped = capped || !r.watchOnly;
                    return;
                }
                const QPair<QPair<quint64, int>, QString> kk { { static_cast<quint64>(e), ci }, r.field };
                if (taken.contains(kk))
                {
                    return; // two rules for one field: the first one owns it
                }
                taken.insert(kk);
                MirrorChannel::AutoPinTarget t;
                t.key = { static_cast<qulonglong>(e), c.path, r.field, 0 };
                t.entityLabel = label;
                t.rule = ri;
                out.append(std::move(t));
                ++count;
            };
            // Every live, non-prefab entity having component `c` whose label passes.
            const auto eachEntity = [&](const AutoPinComp& c, const auto& fn) {
                ecs_iter_t it = ecs_each_id(w, c.id);
                while (ecs_each_next(&it))
                {
                    for (int i = 0; i < it.count; ++i)
                    {
                        const ecs_entity_t e = it.entities[i];
                        if (ecs_has_id(w, e, EcsPrefab))
                        {
                            continue;
                        }
                        const QString& label = labelOf(e);
                        if (Rule::matches(r.entity, label))
                        {
                            fn(e, label);
                        }
                    }
                }
            };

            // '*' / '?': every component the pattern matches.
            if (rc.wildcard)
            {
                for (const int ci : rc.exact)
                {
                    const AutoPinComp& c = _autoComps[static_cast<size_t>(ci)];
                    eachEntity(c, [&](ecs_entity_t e, const QString& label) { add(e, ci, label); });
                }
                continue;
            }
            // An entity that has an exact one uses it and nothing else; the others
            // take the most alike similar one(s) (see _buildAutoRuleComps).
            QSet<ecs_entity_t> exactEntities;
            for (const int ci : rc.exact)
            {
                const AutoPinComp& c = _autoComps[static_cast<size_t>(ci)];
                eachEntity(c, [&](ecs_entity_t e, const QString& label) {
                    exactEntities.insert(e);
                    add(e, ci, label);
                });
            }
            QHash<ecs_entity_t, int> best; // per entity: the likeness it got a match at
            for (const auto& [score, ci] : rc.similar)
            {
                const AutoPinComp& c = _autoComps[static_cast<size_t>(ci)];
                eachEntity(c, [&, score = score, ci = ci](ecs_entity_t e, const QString& label) {
                    if (exactEntities.contains(e))
                    {
                        return;
                    }
                    const auto b = best.constFind(e);
                    if (b != best.constEnd() && b.value() > score)
                    {
                        return; // a more alike component already matched here
                    }
                    best.insert(e, score);
                    add(e, ci, label); // a tie: both are shown
                });
            }
        }
        // Said once when it starts (the lines past the cap show "not found").
        if (capped && !_autoPinsCapped)
        {
            rpe::logf(rpe::LogLevel::Warning, "rpe.mirror",
                      "the pin list matches more than %d fields: the lines after that show nothing (split the list, or make its "
                      "names narrower)", kMaxTargets);
        }
        _autoPinsCapped = capped;
        // A stable order, so "unchanged" compares equal pump to pump.
        std::sort(out.begin(), out.end(), [](const MirrorChannel::AutoPinTarget& a, const MirrorChannel::AutoPinTarget& b) {
            if (a.key.entity != b.key.entity)
                return a.key.entity < b.key.entity;
            if (a.rule != b.rule)
                return a.rule < b.rule;
            return a.key.component < b.key.component;
        });
        return out;
    }

} // namespace rpe
