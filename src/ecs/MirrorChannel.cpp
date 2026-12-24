#include "rpe/ecs/MirrorChannel.h"

#include "rpe/core/TypeRelease.h"

namespace rpe
{

    // ── GUI thread: intent ──────────────────────────────────────────────────────

    void MirrorChannel::setRequiredComponent(const QString& componentName)
    {
        std::lock_guard<std::mutex> lk(_m);
        _required = componentName;
    }

    void MirrorChannel::setInterest(qulonglong entity, const QString& componentName, const QStringList& leafPaths)
    {
        std::lock_guard<std::mutex> lk(_m);
        _inEntity = entity;
        _inComponent = componentName;
        _inPaths = leafPaths;
    }

    void MirrorChannel::clearInterest()
    {
        std::lock_guard<std::mutex> lk(_m);
        _inEntity = 0;
        _inComponent.clear();
        _inPaths.clear();
    }

    void MirrorChannel::queueEdit(const QString& path, rttr::variant value)
    {
        std::lock_guard<std::mutex> lk(_m);
        _edits.push_back(EditRequest { _inEntity, _inComponent, path, std::move(value) });
    }

    void MirrorChannel::queueEdit(qulonglong entity, const QString& component, const QString& path,
                                  rttr::variant value)
    {
        std::lock_guard<std::mutex> lk(_m);
        _edits.push_back(EditRequest { entity, component, path, std::move(value) });
    }

    MirrorChannel::MirrorChannel()
    {
        _releaseHandle = addTypeReleaseHandler([this](const std::vector<rttr::type>&) { _onTypesReleased(); });
    }

    MirrorChannel::~MirrorChannel()
    {
        removeTypeReleaseHandler(_releaseHandle);
    }

    void MirrorChannel::_onTypesReleased()
    {
        // Every value, not just the released type's: on Windows a variant made by a
        // plugin's property getter carries the PLUGIN's copy of RTTR's value code,
        // whatever the value's type (even a double). The views ask for a resend.
        std::lock_guard<std::mutex> lk(_m);
        _outValues.clear();
        _outPinValues.clear();
        _edits.clear();
        _pinEdits.clear();
        _outSearch = {};
        _outSearchDirty = false;
        _resync = true;
    }

    void MirrorChannel::setSearch(qulonglong entity, const QString& text)
    {
        std::lock_guard<std::mutex> lk(_m);
        _searchEntity = text.isEmpty() ? 0 : entity;
        _searchText = _searchEntity ? text : QString();
        if (!_searchEntity)
        {
            _outSearch = {};
            _outSearchDirty = false;
        }
    }

    void MirrorChannel::releaseSearch(qulonglong entity, const QString& text)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (_searchEntity != 0 && _searchEntity == entity && _searchText == text)
        {
            _searchEntity = 0;
            _searchText.clear();
            _outSearch = {};
            _outSearchDirty = false;
        }
    }

    void MirrorChannel::requestSearchRefresh()
    {
        std::lock_guard<std::mutex> lk(_m);
        _searchNow = true;
    }

    bool MirrorChannel::pollSearchResults(SearchResults& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outSearchDirty)
        {
            return false;
        }
        out = std::move(_outSearch);
        _outSearch = {};
        _outSearchDirty = false;
        return true;
    }

    void MirrorChannel::publishSearchResults(SearchResults&& results)
    {
        std::lock_guard<std::mutex> lk(_m);
        // A round for a search the GUI has since changed or stopped is stale.
        if (results.entity != _searchEntity || results.text != _searchText)
        {
            return;
        }
        _outSearch = std::move(results);
        _outSearchDirty = true;
    }

    void MirrorChannel::requestResync()
    {
        std::lock_guard<std::mutex> lk(_m);
        _resync = true;
    }

    void MirrorChannel::requestCatalogRefresh()
    {
        std::lock_guard<std::mutex> lk(_m);
        _catalogRefresh = true;
    }

    void MirrorChannel::queueStructural(StructuralKind kind, qulonglong entity, const QString& component)
    {
        std::lock_guard<std::mutex> lk(_m);
        _structurals.push_back(StructuralEdit { kind, entity, component, 0, 0 });
    }

    void MirrorChannel::queueStructuralById(StructuralKind kind, qulonglong entity, qulonglong rawId)
    {
        std::lock_guard<std::mutex> lk(_m);
        _structurals.push_back(StructuralEdit { kind, entity, QString(), rawId, 0 });
    }

    void MirrorChannel::queueSpawnPrefab(qulonglong prefabId)
    {
        std::lock_guard<std::mutex> lk(_m);
        _structurals.push_back(StructuralEdit { StructuralKind::SpawnPrefab, 0, QString(), prefabId, 0 });
    }

    void MirrorChannel::queueDestroyEntity(qulonglong entity)
    {
        std::lock_guard<std::mutex> lk(_m);
        _structurals.push_back(StructuralEdit { StructuralKind::DestroyEntity, entity, QString(), 0, 0 });
    }

    void MirrorChannel::queueAddPair(qulonglong entity, qulonglong relation, qulonglong target, const QString& targetPath)
    {
        std::lock_guard<std::mutex> lk(_m);
        _structurals.push_back(StructuralEdit { StructuralKind::AddPair, entity, targetPath, relation, target });
    }

    void MirrorChannel::setPairRelations(const QStringList& names)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (_pairRelations != names)
        {
            _pairRelations = names;
            _catalogRefresh = true;
        }
    }

    void MirrorChannel::setPrefabGroupTags(const QStringList& tags)
    {
        std::lock_guard<std::mutex> lk(_m);
        _prefabGroups = tags;
    }

    // ── GUI thread: pinned watches ──────────────────────────────────────────────

    quint64 MirrorChannel::setPins(const QVector<PinKey>& pins)
    {
        std::lock_guard<std::mutex> lk(_m);
        _pins = pins;
        _pinsChanged = true;
        _pinValuesPaused = false;
        return ++_pinsGeneration;
    }

    void MirrorChannel::setPinValuesPaused(quint64 pinsGeneration, bool paused)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (pinsGeneration != _pinsGeneration || paused == _pinValuesPaused)
        {
            return;
        }
        _pinValuesPaused = paused;
        _pinsChanged = _pinsChanged || !paused; // resumed: they all go out again
    }

    void MirrorChannel::releasePins(quint64 pinsGeneration, quint64 autoPinsGeneration)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (pinsGeneration == _pinsGeneration)
        {
            _pinValuesPaused = false;
        }
        if (pinsGeneration == _pinsGeneration && !_pins.isEmpty())
        {
            _pins.clear();
            _pinsChanged = true;
            ++_pinsGeneration;
        }
        if (autoPinsGeneration == _autoPinsGeneration && !_autoPins.isEmpty())
        {
            _autoPins.clear();
            _autoPinsChanged = true;
            ++_autoPinsGeneration;
        }
    }

    void MirrorChannel::queuePinEdit(const PinKey& key, rttr::variant value)
    {
        std::lock_guard<std::mutex> lk(_m);
        _pinEdits.emplace_back(key, std::move(value));
    }

    bool MirrorChannel::AutoPinRule::matches(const QString& pattern, const QString& text)
    {
        if (pattern.isEmpty())
        {
            return true;
        }
        // Iterative wildcard match with backtracking to the last '*'.
        int p = 0, t = 0, star = -1, mark = 0;
        const int pn = pattern.size(), tn = text.size();
        while (t < tn)
        {
            if (p < pn && (pattern[p] == QLatin1Char('?') || pattern[p].toCaseFolded() == text[t].toCaseFolded()))
            {
                ++p;
                ++t;
            }
            else if (p < pn && pattern[p] == QLatin1Char('*'))
            {
                star = p++;
                mark = t;
            }
            else if (star >= 0)
            {
                p = star + 1;
                t = ++mark;
            }
            else
            {
                return false;
            }
        }
        while (p < pn && pattern[p] == QLatin1Char('*'))
        {
            ++p;
        }
        return p == pn;
    }

    quint64 MirrorChannel::setAutoPins(const QVector<AutoPinRule>& rules)
    {
        std::lock_guard<std::mutex> lk(_m);
        _autoPins = rules;
        _autoPinsChanged = true;
        return ++_autoPinsGeneration;
    }

    bool MirrorChannel::pollAutoPinTargets(QVector<AutoPinTarget>& out, quint64* generation)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outAutoTargetsDirty)
        {
            return false;
        }
        out = _outAutoTargets;
        if (generation)
        {
            *generation = _outAutoTargetsGeneration;
        }
        _outAutoTargetsDirty = false;
        return true;
    }

    void MirrorChannel::publishAutoPinTargets(const QVector<AutoPinTarget>& targets, quint64 generation)
    {
        std::lock_guard<std::mutex> lk(_m);
        _outAutoTargets = targets;
        _outAutoTargetsGeneration = generation;
        _outAutoTargetsDirty = true;
    }

    std::vector<MirrorChannel::PinValue> MirrorChannel::pollPinValues()
    {
        // Taken out under the lock, unpacked after it: the simulation publishes
        // through the same lock every pump.
        QHash<QString, PinValue> taken;
        {
            std::lock_guard<std::mutex> lk(_m);
            taken.swap(_outPinValues);
        }
        std::vector<PinValue> v;
        v.reserve(static_cast<size_t>(taken.size()));
        for (PinValue& p : taken)
        {
            v.push_back(std::move(p));
        }
        return v;
    }

    QVector<MirrorChannel::PinKey> MirrorChannel::pollDeadPins()
    {
        std::lock_guard<std::mutex> lk(_m);
        QVector<PinKey> v;
        v.reserve(_outDeadPins.size());
        for (auto it = _outDeadPins.cbegin(); it != _outDeadPins.cend(); ++it)
        {
            v.push_back(it.value());
        }
        _outDeadPins.clear();
        return v;
    }

    // ── GUI thread: results ─────────────────────────────────────────────────────

    bool MirrorChannel::pollEntities(QVector<EntityEntry>& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outEntitiesDirty)
        {
            return false;
        }
        out = _outEntities;
        _outEntitiesDirty = false;
        return true;
    }

    bool MirrorChannel::pollComponents(QStringList& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outComponentsDirty)
        {
            return false;
        }
        out.clear();
        for (const ComponentRow& r : _outComponents)
        {
            if (r.kind == RowKind::Data)
            {
                out.append(r.name);
            }
        }
        _outComponentsDirty = false;
        return true;
    }

    bool MirrorChannel::pollComponentRows(QVector<ComponentRow>& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outComponentsDirty)
        {
            return false;
        }
        out = _outComponents;
        _outComponentsDirty = false;
        return true;
    }

    bool MirrorChannel::pollCatalog(QStringList& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outCatalogDirty)
        {
            return false;
        }
        out.clear();
        for (const CatalogEntry& e : _outCatalog)
        {
            out.append(e.path);
        }
        _outCatalogDirty = false;
        return true;
    }

    bool MirrorChannel::pollCatalogEntries(QVector<CatalogEntry>& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outCatalogDirty)
        {
            return false;
        }
        out = _outCatalog;
        _outCatalogDirty = false;
        return true;
    }

    bool MirrorChannel::pollPrefabs(QVector<PrefabEntry>& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outPrefabsDirty)
        {
            return false;
        }
        out = _outPrefabs;
        _outPrefabsDirty = false;
        return true;
    }

    bool MirrorChannel::pollTargetCandidates(QVector<TargetEntry>& out)
    {
        std::lock_guard<std::mutex> lk(_m);
        if (!_outTargetsDirty)
        {
            return false;
        }
        out = _outTargets;
        _outTargetsDirty = false;
        return true;
    }

    std::vector<MirrorChannel::ValueUpdate> MirrorChannel::pollValues()
    {
        QHash<QString, ValueUpdate> taken;
        {
            std::lock_guard<std::mutex> lk(_m);
            taken.swap(_outValues);
        }
        std::vector<ValueUpdate> v;
        v.reserve(static_cast<size_t>(taken.size()));
        for (ValueUpdate& u : taken)
        {
            v.push_back(std::move(u));
        }
        return v;
    }

    // ── simulation thread: producer ─────────────────────────────────────────────

    MirrorChannel::Intent MirrorChannel::takeIntent()
    {
        Intent in;
        std::lock_guard<std::mutex> lk(_m);
        in.entity = _inEntity;
        in.component = _inComponent;
        in.required = _required;
        in.paths = _inPaths;
        in.prefabGroups = _prefabGroups;
        in.pairRelations = _pairRelations;
        in.edits.swap(_edits);
        in.structurals.swap(_structurals);
        in.pins = _pins;
        in.pinsChanged = _pinsChanged;
        _pinsChanged = false;
        in.pinValuesPaused = _pinValuesPaused;
        in.autoPins = _autoPins;
        in.autoPinsChanged = _autoPinsChanged;
        in.autoPinsGeneration = _autoPinsGeneration;
        _autoPinsChanged = false;
        in.pinEdits.swap(_pinEdits);
        in.resync = _resync;
        _resync = false;
        in.catalogRefresh = _catalogRefresh;
        _catalogRefresh = false;
        in.searchEntity = _searchEntity;
        in.searchText = _searchText;
        in.searchNow = _searchNow;
        _searchNow = false;
        return in;
    }

    void MirrorChannel::publishEntities(const QVector<EntityEntry>& entities)
    {
        std::lock_guard<std::mutex> lk(_m);
        _outEntities = entities;
        _outEntitiesDirty = true;
    }

    void MirrorChannel::publishComponents(const QStringList& components)
    {
        QVector<ComponentRow> rows;
        rows.reserve(components.size());
        for (const QString& c : components)
        {
            rows.append(ComponentRow { c, QString(), RowKind::Data, 0, QString() });
        }
        publishComponentRows(rows);
    }

    void MirrorChannel::publishComponentRows(const QVector<ComponentRow>& rows)
    {
        std::lock_guard<std::mutex> lk(_m);
        _outComponents = rows;
        _outComponentsDirty = true;
    }

    void MirrorChannel::publishCatalog(const QStringList& catalog)
    {
        QVector<CatalogEntry> entries;
        entries.reserve(catalog.size());
        for (const QString& c : catalog)
        {
            CatalogEntry entry;
            entry.path = c;
            entries.append(entry);
        }
        publishCatalogEntries(entries);
    }

    void MirrorChannel::publishCatalogEntries(const QVector<CatalogEntry>& entries)
    {
        std::lock_guard<std::mutex> lk(_m);
        _outCatalog = entries;
        _outCatalogDirty = true;
    }

    void MirrorChannel::publishPrefabs(const QVector<PrefabEntry>& prefabs)
    {
        std::lock_guard<std::mutex> lk(_m);
        _outPrefabs = prefabs;
        _outPrefabsDirty = true;
    }

    void MirrorChannel::publishTargetCandidates(const QVector<TargetEntry>& targets)
    {
        std::lock_guard<std::mutex> lk(_m);
        _outTargets = targets;
        _outTargetsDirty = true;
    }

    void MirrorChannel::publishValues(std::vector<ValueUpdate>&& values)
    {
        std::lock_guard<std::mutex> lk(_m);
        for (auto& v : values)
        {
            const QString key = v.path; // copy first: `v` is moved into the hash
            _outValues.insert(key, std::move(v)); // coalesce: latest per path
        }
    }

    void MirrorChannel::publishPinValues(std::vector<PinValue>&& values)
    {
        std::lock_guard<std::mutex> lk(_m);
        for (auto& v : values)
        {
            // Coalesce: keep only the latest value per pin.
            const QString k = QStringLiteral("%1|%2|%3").arg(v.key.entity).arg(v.key.component, v.key.path);
            _outPinValues.insert(k, std::move(v));
        }
    }

    void MirrorChannel::publishPinValues(std::vector<PinValue>&& values, const std::vector<QString>& keys)
    {
        if (keys.size() != values.size())
        {
            publishPinValues(std::move(values));
            return;
        }
        std::lock_guard<std::mutex> lk(_m);
        for (size_t i = 0; i < values.size(); ++i)
        {
            _outPinValues.insert(keys[i], std::move(values[i])); // coalesced, as above
        }
    }

    void MirrorChannel::publishDeadPins(const QVector<PinKey>& keys)
    {
        std::lock_guard<std::mutex> lk(_m);
        for (const PinKey& k : keys)
        {
            const QString kk = QStringLiteral("%1|%2|%3").arg(k.entity).arg(k.component, k.path);
            _outDeadPins.insert(kk, k);
            // A pin can't be both "changed value" and "dead" in the same drain — drop
            // any pending value so the consumer doesn't resurrect the row it removes.
            _outPinValues.remove(kk);
        }
    }

} // namespace rpe
