#include "rpe/ecs/ComponentScan.h"

#include "rpe/core/Log.h"
#include "rpe/core/TypeBridge.h"

#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <mutex>

namespace rpe
{

    std::vector<ComponentResolution> scanComponents(const flecs::world& world, bool includeBuiltins)
    {
        std::vector<ComponentResolution> out;

        // Every component type is an entity carrying flecs::Component. Iterate them
        // directly so we report types that exist but are not (yet) on any entity.
        flecs::query<> q = const_cast<flecs::world&>(world)
                               .query_builder()
                               .with<flecs::Component>()
                               .build();

        q.each([&](flecs::entity comp) {
            const char* raw = comp.name();
            if (!raw || raw[0] == '\0')
            {
                return;
            }
            // flecs' own components live under the "flecs" scope (flecs.core, …);
            // they are never inspectable, so skip them unless asked. path() returns
            // an RAII flecs::string (frees itself), implicitly convertible to char*.
            // path(sep, "") → "ns.Leaf" with no leading separator (init_sep empty).
            const flecs::string fullPath = comp.path(".", "");
            const char* pc = fullPath.c_str();
            const QString path = pc ? QString::fromUtf8(pc) : QString();
            if (!includeBuiltins && isFlecsBuiltinPath(path))
            {
                return;
            }

            ComponentResolution r;
            r.name = QString::fromUtf8(raw);
            r.path = path;
            r.id = static_cast<qulonglong>(comp.id());
            const flecs::Component* cd = comp.try_get<flecs::Component>();
            r.tag = !cd || cd->size <= 0;
            // Resolve by the FULL PATH, exactly as the inspector's component listing
            // does — resolving by the leaf here would report a different (ambiguously
            // picked) type than the one actually bound whenever two components share a
            // leaf name in different namespaces, i.e. it would lie in the very case you
            // are most likely debugging. (resolveByName falls back to the leaf itself.)
            const rttr::type t = TypeBridge::resolveByName(path.toUtf8().constData());
            r.bridged = t.is_valid();
            if (r.bridged)
            {
                r.rttrType = QString::fromStdString(t.get_name().to_string());
                r.propertyCount = static_cast<int>(t.get_properties().size());
            }
            out.push_back(std::move(r));
        });

        return out;
    }

    ComponentNameMatch matchComponentName(const flecs::world& world, const QString& name)
    {
        ComponentNameMatch out;
        QString want = name;
        want.replace(QStringLiteral("::"), QStringLiteral("."));
        while (want.startsWith(QLatin1Char('.')))
        {
            want.remove(0, 1);
        }
        if (want.isEmpty())
        {
            return out;
        }
        const bool scoped = want.contains(QLatin1Char('.'));
        const QString suffix = QLatin1Char('.') + want;

        QVector<QPair<QString, flecs::entity>> exact, bySuffix, byLeaf;
        flecs::query<> q = const_cast<flecs::world&>(world).query_builder().with<flecs::Component>().build();
        q.each([&](flecs::entity comp) {
            const char* cn = comp.name();
            if (!cn || cn[0] == '\0')
            {
                return;
            }
            const flecs::string fp = comp.path(".", "");
            const QString path = fp.c_str() ? QString::fromUtf8(fp.c_str()) : QString();
            if (path.isEmpty() || isFlecsBuiltinPath(path))
            {
                return;
            }
            if (path == want)
            {
                exact.append({ path, comp });
            }
            else if (scoped && path.endsWith(suffix))
            {
                bySuffix.append({ path, comp });
            }
            else if (!scoped && QString::fromUtf8(cn) == want)
            {
                byLeaf.append({ path, comp });
            }
        });

        const auto take = [&](QVector<QPair<QString, flecs::entity>>& hits, ComponentNameMatch::Via via) {
            std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) {
                return a.first.size() != b.first.size() ? a.first.size() < b.first.size() : a.first < b.first;
            });
            out.via = via;
            out.component = hits.first().second;
            for (const auto& h : hits)
            {
                out.candidates << h.first;
            }
        };
        if (!exact.isEmpty())
        {
            take(exact, ComponentNameMatch::Via::FullPath);
        }
        else if (!bySuffix.isEmpty())
        {
            take(bySuffix, ComponentNameMatch::Via::ScopeSuffix);
        }
        else if (!byLeaf.isEmpty())
        {
            take(byLeaf, ComponentNameMatch::Via::LeafName);
        }
        return out;
    }

    flecs::entity findComponentEntity(const flecs::world& world, const QString& name, bool bridgedOnly)
    {
        // The full path decides ("game.Stats", "game::Stats"; a component in no
        // scope is its own path) — only a name that is nobody's path is taken as a
        // leaf. One pass that stopped at the first match of either kind handed out
        // ai::Stats for "Stats" although an unscoped Stats existed.
        QString want = name;
        want.replace(QStringLiteral("::"), QStringLiteral("."));
        while (want.startsWith(QLatin1Char('.')))
        {
            want.remove(0, 1);
        }
        flecs::entity exact;
        flecs::entity byLeaf;
        QString byLeafPath;
        flecs::query<> q = const_cast<flecs::world&>(world)
                               .query_builder()
                               .with<flecs::Component>()
                               .build();
        q.each([&](flecs::entity comp) {
            if (exact.is_valid())
            {
                return;
            }
            const char* cn = comp.name();
            if (!cn || cn[0] == '\0')
            {
                return;
            }
            const flecs::string fp = comp.path(".", "");
            const QString path = fp.c_str() ? QString::fromUtf8(fp.c_str()) : QString();
            const bool isPath = (path == want);
            if (!isPath && QString::fromUtf8(cn) != name)
            {
                return;
            }
            if (bridgedOnly && !TypeBridge::resolveByName(path.toUtf8().constData()).is_valid())
            {
                return;
            }
            if (isPath)
            {
                exact = comp;
                return;
            }
            // Several share the leaf: the shortest path, then alphabetical (as
            // matchComponentName), so the pick never depends on registration order.
            if (!byLeaf.is_valid() || path.size() < byLeafPath.size()
                || (path.size() == byLeafPath.size() && path < byLeafPath))
            {
                byLeaf = comp;
                byLeafPath = path;
            }
        });
        return exact.is_valid() ? exact : byLeaf;
    }

    std::vector<flecs::id_t> componentsNamed(const flecs::entity& e, const QString& name)
    {
        QString want = name;
        want.replace(QStringLiteral("::"), QStringLiteral("."));
        while (want.startsWith(QLatin1Char('.')))
        {
            want.remove(0, 1);
        }
        std::vector<flecs::id_t> exact;
        std::vector<flecs::id_t> byLeaf;
        e.each([&](flecs::id id) {
            if (!id.is_entity())
            {
                return;
            }
            const flecs::entity comp = id.entity();
            const char* cn = comp.name();
            if (!cn || cn[0] == '\0')
            {
                return;
            }
            const flecs::string fp = comp.path(".", "");
            if (fp.c_str() && QString::fromUtf8(fp.c_str()) == want)
            {
                exact.push_back(id.raw_id());
            }
            else if (QString::fromUtf8(cn) == name)
            {
                byLeaf.push_back(id.raw_id());
            }
        });
        return exact.empty() ? byLeaf : exact;
    }

    rttr::type resolveComponentType(const QString& path, int32_t componentSize)
    {
        const rttr::type t = TypeBridge::resolveByName(path.toUtf8().constData());
        if (!t.is_valid() || componentSize <= 0 || t.get_sizeof() <= static_cast<size_t>(componentSize))
        {
            return t;
        }
        // A type bigger than the component (matched through the short name, usually):
        // its fields lie outside the component's memory. Say it once per component.
        static std::mutex m;
        static QSet<QString> said;
        {
            std::lock_guard<std::mutex> lk(m);
            if (said.contains(path))
            {
                return rttr::type::get_by_name(std::string());
            }
            said.insert(path);
        }
        rpe::logf(rpe::LogLevel::Warning, "rpe.bridge",
                  "component \"%s\" is %d bytes but its name resolves to %s (%d bytes) - not shown, as reading it would "
                  "leave the component's memory. Bind its own type: registerType<T>(\"%s\") or rpe::bindComponent<T>(world).",
                  qPrintable(path), static_cast<int>(componentSize), t.get_name().to_string().c_str(),
                  static_cast<int>(t.get_sizeof()), qPrintable(path));
        return rttr::type::get_by_name(std::string());
    }

    QString pairTargetName(flecs::entity target)
    {
        const char* n = target.name();
        if (!n || n[0] == '\0')
        {
            return QStringLiteral("#%1").arg(static_cast<qulonglong>(target.id()));
        }
        const flecs::string p = target.path(".", "");
        return p.c_str() ? QString::fromUtf8(p.c_str()) : QString::fromUtf8(n);
    }

    flecs::entity lookupEntityPath(const flecs::world& world, const QString& pathIn)
    {
        const ecs_world_t* w = world.c_ptr();
        QString p = pathIn.trimmed();
        if (p.startsWith(QLatin1Char('#')))
        {
            bool ok = false;
            const qulonglong v = p.mid(1).toULongLong(&ok);
            if (!ok || v == 0)
            {
                return flecs::entity();
            }
            // Exactly that id, generation included ("#<id>" is how an unnamed
            // entity is shown): a slot recycled since then is another entity.
            const ecs_entity_t e = static_cast<ecs_entity_t>(v);
            return ecs_is_valid(w, e) && ecs_is_alive(w, e) ? flecs::entity(w, e) : flecs::entity();
        }
        p.replace(QStringLiteral("::"), QStringLiteral("."));
        while (p.startsWith(QLatin1Char('.')))
        {
            p.remove(0, 1);
        }
        if (p.isEmpty())
        {
            return flecs::entity();
        }
        const QByteArray utf8 = p.toUtf8();
        const ecs_entity_t e = ecs_lookup_path_w_sep(w, 0, utf8.constData(), ".", nullptr, false);
        return e ? flecs::entity(w, e) : flecs::entity();
    }

    namespace
    {
        QString entityPath(flecs::entity e)
        {
            const flecs::string p = e.path(".", "");
            return p.c_str() ? QString::fromUtf8(p.c_str()) : QString();
        }

        // The scope a OneOf relationship takes its targets from: the relationship
        // itself (OneOf), its (OneOf, X) target, or 0 when it has no such rule.
        ecs_entity_t oneOfScope(const ecs_world_t* w, ecs_entity_t rel)
        {
            if (ecs_has_id(w, rel, EcsOneOf))
            {
                return rel;
            }
            return ecs_get_target(w, rel, EcsOneOf, 0);
        }
    } // namespace

    QString pairRejection(const flecs::world& world, flecs::entity relation, flecs::entity target)
    {
        const ecs_world_t* w = world.c_ptr();
        if (!relation.is_valid() || !ecs_is_valid(w, relation.id()) || !ecs_is_alive(w, relation.id()))
        {
            return QStringLiteral("the relationship no longer exists");
        }
        if (!target.is_valid() || !ecs_is_valid(w, target.id()) || !ecs_is_alive(w, target.id()))
        {
            return QStringLiteral("the target no longer exists");
        }
        if (ecs_id_is_wildcard(relation.id()) || ecs_id_is_wildcard(target.id()))
        {
            return QStringLiteral("a wildcard can't be added");
        }
        const QString relPath = entityPath(relation);
        if (isFlecsBuiltinPath(relPath))
        {
            return QStringLiteral("'%1' is one of flecs' own relationships").arg(relPath);
        }
        if (ecs_has_id(w, relation.id(), EcsTarget))
        {
            return QStringLiteral("'%1' has the Target trait: it can only be a pair's target").arg(relPath);
        }
        if (ecs_has_id(w, target.id(), EcsRelationship) && !ecs_has_id(w, relation.id(), EcsTrait))
        {
            return QStringLiteral("'%1' has the Relationship trait: it can't be a target").arg(entityPath(target));
        }
        if (const ecs_entity_t scope = oneOfScope(w, relation.id()))
        {
            if (!ecs_has_pair(w, target.id(), EcsChildOf, scope))
            {
                return QStringLiteral("'%1' only takes children of '%2' (OneOf)")
                    .arg(relPath, entityPath(flecs::entity(w, scope)));
            }
        }
        if (!ecs_id_is_valid(w, ecs_pair(relation.id(), target.id())))
        {
            return QStringLiteral("(%1, %2) is not a valid pair").arg(relPath, entityPath(target));
        }
        return QString();
    }

    QString plainAddRejection(const flecs::world& world, flecs::entity component)
    {
        const ecs_world_t* w = world.c_ptr();
        if (!component.is_valid() || !ecs_is_alive(w, component.id()))
        {
            return QStringLiteral("the component no longer exists");
        }
        if (ecs_has_id(w, component.id(), EcsRelationship))
        {
            return QStringLiteral("'%1' has the Relationship trait: add it as a pair").arg(entityPath(component));
        }
        if (ecs_has_id(w, component.id(), EcsTarget))
        {
            return QStringLiteral("'%1' has the Target trait: it can only be a pair's target").arg(entityPath(component));
        }
        return QString();
    }

    flecs::id_t addPairChecked(const flecs::world& world, flecs::entity e, flecs::entity_t relation,
                               flecs::entity_t target, const QString& targetPath, QString* why)
    {
        const ecs_world_t* w = world.c_ptr();
        const auto refuse = [why](const QString& reason) -> flecs::id_t {
            if (why)
            {
                *why = reason;
            }
            return 0;
        };
        if (!e.is_valid() || !e.is_alive())
        {
            return refuse(QStringLiteral("the entity no longer exists"));
        }
        // Validity first: ecs_is_alive asserts on an id that isn't a plain entity.
        const flecs::entity rel = (relation && ecs_is_valid(w, relation)) ? flecs::entity(w, relation) : flecs::entity();
        flecs::entity tgt;
        if (target != 0)
        {
            tgt = ecs_is_valid(w, target) ? flecs::entity(w, target) : flecs::entity();
        }
        else
        {
            tgt = lookupEntityPath(world, targetPath);
            if (!tgt.is_valid())
            {
                return refuse(QStringLiteral("no entity named '%1'").arg(targetPath.trimmed()));
            }
        }
        const QString reason = pairRejection(world, rel, tgt);
        if (!reason.isEmpty())
        {
            return refuse(reason);
        }
        e.add(rel.id(), tgt.id());
        return ecs_pair(rel.id(), tgt.id());
    }

    namespace
    {
        // What `e` is as a pair's target. Never the machinery a world is full of
        // — systems, observers, queries, modules — nor enum constants, std:: and
        // flecs meta types (what flecs registers for member fields), a Relationship
        // (flecs never takes one as a target), or an unnamed entity. A component
        // with data is a target only when it's one of YOURS (registered with rpe):
        // a member field's struct type isn't. Tags and plain entities are.
        enum class TargetKind
        {
            None,
            Entity, // a plain entity
            Tag,    // a component without data
            Data,   // a component with data, registered with rpe
        };

        TargetKind targetKind(flecs::entity e, const QString& path)
        {
            // Unnamed, or under an unnamed parent anywhere up ("#140.allocators": the
            // fields of an anonymous struct flecs describes for its own addons).
            static const QRegularExpression underUnnamed(QStringLiteral("(^|\\.)#"));
            if (path.isEmpty() || path.contains(underUnnamed) || path == QLatin1String("std")
                || path.startsWith(QLatin1String("std.")))
            {
                return TargetKind::None;
            }
            const ecs_world_t* w = e.world().c_ptr();
            const ecs_entity_t id = e.id();
#ifdef FLECS_META
            // A struct's field, where flecs makes fields entities.
            const ecs_entity_t parent = ecs_get_target(w, id, EcsChildOf, 0);
            if (ecs_has(w, id, EcsMember) || (parent && ecs_has(w, parent, EcsStruct)))
            {
                return TargetKind::None;
            }
#endif
            // (An enum constant carries EcsConstant as a tag or as (EcsConstant, its type).)
            if (ecs_has_id(w, id, EcsModule) || ecs_has_id(w, id, EcsRelationship) || ecs_has_id(w, id, EcsConstant)
                || ecs_has_pair(w, id, EcsConstant, EcsWildcard) || ecs_has_pair(w, id, ecs_id(EcsPoly), EcsSystem)
                || ecs_has_pair(w, id, ecs_id(EcsPoly), EcsObserver) || ecs_has_pair(w, id, ecs_id(EcsPoly), EcsQuery))
            {
                return TargetKind::None;
            }
#ifdef FLECS_META
            if (ecs_has(w, id, EcsPrimitive) || ecs_has(w, id, EcsVector) || ecs_has(w, id, EcsArray) || ecs_has(w, id, EcsOpaque))
            {
                return TargetKind::None;
            }
#endif
            const EcsComponent* c = ecs_get(w, id, EcsComponent);
            if (!c)
            {
                return TargetKind::Entity;
            }
            if (c->size <= 0)
            {
                return TargetKind::Tag;
            }
            const bool yours = TypeBridge::resolveByName(path.toUtf8().constData()).is_valid();
            return yours ? TargetKind::Data : TargetKind::None;
        }
    } // namespace

    QVector<MirrorChannel::TargetEntry> pairTargetCandidates(const flecs::world& world, int limit)
    {
        QVector<MirrorChannel::TargetEntry> out;
        const_cast<flecs::world&>(world).query_builder().with<flecs::Identifier>(flecs::Name).build().run([&](flecs::iter& it) {
            while (it.next())
            {
                for (const auto i : it)
                {
                    if (out.size() >= limit)
                    {
                        continue; // drain the iterator; nothing more is kept
                    }
                    const flecs::entity e = it.entity(i);
                    const QString path = pairTargetName(e);
                    if (isFlecsBuiltinPath(path) || path == QLatin1String("rpe") || path.startsWith(QLatin1String("rpe.")))
                    {
                        continue;
                    }
                    const TargetKind kind = targetKind(e, path);
                    if (kind != TargetKind::None)
                    {
                        MirrorChannel::TargetEntry t;
                        t.id = static_cast<qulonglong>(e.id());
                        t.path = path;
                        t.carriesData = kind == TargetKind::Data;
                        t.tag = kind == TargetKind::Tag;
                        out.append(t);
                    }
                }
            }
        });
        std::sort(out.begin(), out.end(), [](const MirrorChannel::TargetEntry& a, const MirrorChannel::TargetEntry& b) {
            return a.path.compare(b.path, Qt::CaseInsensitive) < 0;
        });
        return out;
    }

    QVector<MirrorChannel::CatalogEntry> buildAddCatalog(const flecs::world& world, const AddCatalogOptions& options)
    {
        using Entry = MirrorChannel::CatalogEntry;
        using Use = MirrorChannel::PairUse;
        const ecs_world_t* w = world.c_ptr();
        flecs::world& mw = const_cast<flecs::world&>(world);

        // Relationships the host names. A name resolves like a component name
        // first; anything else (a plain entity such as "Likes") by its path.
        QSet<ecs_entity_t> declared;
        for (const QString& name : options.pairRelations)
        {
            const ComponentNameMatch m = matchComponentName(world, name);
            const flecs::entity d = m.component.is_valid() ? m.component : lookupEntityPath(world, name);
            if (d.is_valid())
            {
                declared.insert(d.id());
            }
        }

        // A relationship (used in pairs, named by the host, or with flecs'
        // Relationship trait) that is a TAG — Left, Right, Output — means nothing
        // by itself: pair only. One that carries DATA (Damage) is a component in
        // its own right: offered both ways, also next to a pair of it. The
        // Relationship trait always means pair only (flecs forbids the rest).
        const auto pairUse = [&](ecs_entity_t id) {
            if (ecs_has_id(w, id, EcsRelationship))
            {
                return Use::Only;
            }
            if (!declared.contains(id) && !ecs_id_in_use(w, ecs_pair(id, EcsWildcard)))
            {
                return Use::None;
            }
            const EcsComponent* c = ecs_get(w, id, EcsComponent);
            return (c && c->size > 0) ? Use::Also : Use::Only;
        };

        const auto fillTargets = [&](flecs::entity rel, Entry& entry) {
            entry.exclusive = ecs_has_id(w, rel.id(), EcsExclusive);
            const EcsComponent* relData = ecs_get(w, rel.id(), EcsComponent);
            entry.carriesData = relData && relData->size > 0;
            QSet<ecs_entity_t> seen;
            const auto add = [&](flecs::entity t) {
                const char* tn = t.is_valid() ? t.name().c_str() : nullptr;
                if (!tn || tn[0] == '\0' || seen.contains(t.id()))
                {
                    return; // (an unnamed "#123" target means nothing in a list)
                }
                if (entry.targets.size() >= options.maxTargets)
                {
                    entry.moreTargets = true;
                    return;
                }
                seen.insert(t.id());
                entry.targets.append({ static_cast<qulonglong>(t.id()), pairTargetName(t) });
            };
            if (const ecs_entity_t scope = oneOfScope(w, rel.id()))
            {
                entry.targetsFixed = true;
                flecs::entity(w, scope).children([&](flecs::entity child) { add(child); });
            }
            else
            {
                // The targets it's used with now, one per table — cheap.
                flecs::query<> q = mw.query_builder().with(rel.id(), flecs::Wildcard).build();
                q.run([&](flecs::iter& it) {
                    while (it.next())
                    {
                        const flecs::id pair = it.id(0);
                        if (pair.is_pair())
                        {
                            add(pair.second());
                        }
                    }
                });
            }
            std::sort(entry.targets.begin(), entry.targets.end(),
                      [](const MirrorChannel::PairTarget& a, const MirrorChannel::PairTarget& b) {
                          return a.path.compare(b.path, Qt::CaseInsensitive) < 0;
                      });
        };

        QVector<Entry> out;
        QSet<ecs_entity_t> listed;
        for (const ComponentResolution& c : scanComponents(world))
        {
            const ecs_entity_t id = static_cast<ecs_entity_t>(c.id);
            if (!(c.bridged || c.tag) || ecs_has_id(w, id, EcsTarget))
            {
                continue;
            }
            Entry entry;
            entry.path = c.path.isEmpty() ? c.name : c.path;
            entry.tag = c.tag;
            entry.id = c.id;
            entry.pair = pairUse(id);
            if (entry.pair != Use::None)
            {
                fillTargets(flecs::entity(w, id), entry);
            }
            listed.insert(id);
            out.append(entry);
        }

        // Relationships that aren't components: plain entities with the
        // Relationship trait, and the ones the host names.
        const auto addRelationEntity = [&](flecs::entity rel) {
            if (!rel.is_valid() || listed.contains(rel.id()) || ecs_has_id(w, rel.id(), EcsTarget))
            {
                return;
            }
            const char* n = rel.name();
            const QString path = entityPath(rel);
            if (!n || n[0] == '\0' || path.isEmpty() || isFlecsBuiltinPath(path))
            {
                return;
            }
            Entry entry;
            entry.path = path;
            const flecs::Component* cd = rel.try_get<flecs::Component>();
            entry.tag = !cd || cd->size <= 0;
            entry.id = static_cast<qulonglong>(rel.id());
            // A component relationship is offered by itself too (unless flecs forbids
            // it); a plain entity ("Likes") only ever makes sense in a pair.
            entry.pair = (ecs_has_id(w, rel.id(), EcsRelationship) || !cd) ? Use::Only : Use::Also;
            fillTargets(rel, entry);
            listed.insert(rel.id());
            out.append(entry);
        };
        mw.query_builder().with(flecs::Relationship).build().each([&](flecs::entity rel) { addRelationEntity(rel); });
        for (const ecs_entity_t id : declared)
        {
            addRelationEntity(flecs::entity(w, id));
        }

        std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.path < b.path; });
        return out;
    }

} // namespace rpe
