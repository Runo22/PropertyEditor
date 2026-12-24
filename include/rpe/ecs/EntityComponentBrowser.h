#pragma once

#include "rpe/core/rttr_prelude.h"

#include "rpe/core/RttrVariantWrapper.h"
#include "rpe/ecs/ComponentListWidget.h"
#include "rpe/ecs/MirrorChannel.h"
#include "rpe/ecs/RowActions.h"
#include "rpe/gui/PropertyModel.h"

#include <QIcon>
#include <QMetaType>
#include <QPair>
#include <QSet>
#include <QVector>
#include <QWidget>

#include <functional>
#include <memory>

#include "rpe/ecs/flecs_prelude.h"

class QSplitter;
class QCheckBox;
class QTimer;
class QMenu;
class QVBoxLayout;

namespace rpe
{

    class EntityListWidget;
    class PropertyEditor;
    class EcsMirror;
    class PinnedPropertiesWidget;

    // ─────────────────────────────────────────────────────────────────────────────
    //  EntityComponentBrowser — UE5-style three-level inspector:
    //
    //      Entities  ──▶  Components  ──▶  Properties
    //
    //  Pick an entity (optionally filtered to those with a Transform), pick one of
    //  its RTTR-registered components, then view/edit its properties live. Edits can
    //  either be kept as local drafts or written straight back into the world.
    //
    //  Embeddable as a window, a QDockWidget, or a side panel.
    // ─────────────────────────────────────────────────────────────────────────────
    class EntityComponentBrowser : public QWidget
    {
        Q_OBJECT

    public:
        // Panel arrangement.
        enum class Layout
        {
            Wide,     // entities | (components / properties) — wide docks
            Vertical, // entities / components / properties stacked — UE-style sidebar
        };

        // Bundled browser options, with a single setter/getter (see settings()).
        // Lets a host snapshot/restore the inspector's configuration in one call.
        struct Settings
        {
            // Entity-list filter: when requiredComponentEnabled is true and the name
            // is non-empty, only entities carrying that component are listed. This
            // is the sole control for the filter (there is no in-list checkbox).
            QString requiredComponent;
            bool requiredComponentEnabled = true;
            // Mirror only the property leaves currently expanded in the tree.
            bool snapshotOpenFieldsOnly = true;
            // How property edits are applied (LocalEdit vs WriteBack).
            EditPolicy editPolicy = EditPolicy::LocalEdit;
            // Show the add/remove-component controls ("+" and per-row "×").
            bool allowComponentEditing = false;
            // Top-level namespaces whose components the "Add component" picker does
            // NOT offer (matched case-insensitively against the first scope segment,
            // so "settings" hides settings.Graphics, settings::audio::Mix, …). Meant
            // for world-wide configuration components that are never added per
            // entity. Clear the list to offer everything.
            QStringList hiddenAddNamespaces { QStringLiteral("settings") };
            // Relationships the "Add component" picker offers as PAIRS (pick the
            // relationship, then its target), besides the ones it finds itself: those
            // with flecs' Relationship trait, and those already used in a pair
            // somewhere in the world. Full path or a trailing part, like
            // preferredComponents; plain entities ("Likes") too. Needed only for one
            // that's in no pair yet (and has no Relationship trait). A relationship
            // carrying data stays addable by itself as well; a tag one (Left,
            // Right) and a plain entity are pair only. Everything else is added by
            // itself, as before. Give a relationship flecs' OneOf trait to limit its
            // targets to one scope's children.
            QStringList pairRelations;
            // Components to select when an entity is selected and there's no
            // previous component selection to keep (the first entity, or one that
            // lacks the component you were on): the first of these the entity has.
            // None of them → the default (direct mode: the first row; mirror mode:
            // nothing). Full path ("game.Player", "game::Player") or a trailing part.
            QStringList preferredComponents;
            // Drag a number's NAME to change its value (PropertyEditor's drag to
            // scrub). Host-controlled only — there is no in-UI toggle.
            bool dragToScrub = true;
            // Panel arrangement.
            Layout layout = Layout::Wide;
            // GUI poll cadence (ms) for the mirror and the direct-mode live refresh.
            int mirrorPollIntervalMs = 33;
            int liveUpdateIntervalMs = 20;
            // The pin list file the PinnedPropertiesWidget shows (one
            // "Component.field" per line; see PinnedPropertiesWidget::parsePinList).
            // A file the user picks in the widget's file menu wins over this one.
            QString pinListFile;
        };

        explicit EntityComponentBrowser(QWidget* parent = nullptr);
        ~EntityComponentBrowser() override;

        void setWorld(flecs::world* world);
        void setLiveUpdateIntervalMs(int ms);

        // Switch panel arrangement (default Wide). Vertical stacks the three
        // panels top-to-bottom for a narrow Unreal-style sidebar.
        void setBrowserLayout(Layout layout);
        Layout browserLayout() const
        {
            return _browserLayout;
        }

        // ── Mirror mode (recommended for a separate simulation thread) ───────────
        // Drive the browser entirely from an EcsMirror instead of touching the world
        // from the GUI thread. The mirror's per-frame system runs inside your
        // world.progress() on the sim thread, so neither thread blocks and no mutex
        // is needed in your loop. Call instead of setWorld. See rpe/ecs/EcsMirror.h.
        // Any thread (e.g. the one that made the mirror); null empties the panels.
        void setMirror(EcsMirror* mirror);

        // When mirroring, copy/poll only the fields currently expanded in the tree
        // (default true) — collapsed/large fields cost nothing until opened.
        void setSnapshotOpenFieldsOnly(bool on)
        {
            _openFieldsOnly = on;
            _settings.snapshotOpenFieldsOnly = on;
        }
        bool snapshotOpenFieldsOnly() const
        {
            return _openFieldsOnly;
        }

        // Install when the flecs world is advanced by another thread (simulation
        // thread). Every world touch — entity/component enumeration, the 50Hz live
        // refresh, and WriteBack edits — then runs through this guard. Typical
        // implementation: lock a mutex the sim loop also takes around progress().
        // See rpe/core/AccessGuard.h for the contract and an example.
        void setWorldAccess(AccessGuard guard);

        // Default edit policy for the property editor (LocalEdit or WriteBack).
        void setEditPolicy(EditPolicy p);

        // Allow the user to add/remove components on the selected entity from the
        // component panel ("+" button and per-row "×"). Off by default. In mirror
        // mode the change is queued to the simulation thread; in direct mode it is
        // applied under the world guard. Requires a registered component catalog.
        void setComponentEditingEnabled(bool on);
        bool isComponentEditingEnabled() const
        {
            return _settings.allowComponentEditing;
        }

        // ── Add-entity (prefab spawning) ─────────────────────────────────────────
        // A group tag the "Add entity" picker separates prefabs by, with an optional
        // icon shown next to the group header.
        struct PrefabGroup
        {
            QString tag;
            QIcon icon;
        };
        // Show the entity-list "Add" button and offer prefabs to spawn. In mirror
        // mode a pick queues a SpawnPrefab to the sim thread; set the per-instance
        // component overrides via EcsMirror::setSpawnConfigurator (sim thread).
        void setEntityAddingEnabled(bool on);
        bool isEntityAddingEnabled() const
        {
            return _entityAddingEnabled;
        }
        // The tags the prefab picker groups by (+ optional icons). The tag names are
        // forwarded to the producer (which computes each prefab's group and filters
        // the list by the required component); the icons stay GUI-side.
        //
        // Name each tag the way the WORLD knows it — its full path
        // ("game::npc::Enemy") or an alias registered with world.use(). The producer
        // resolves it with world.lookup(), whose separator is "::", so a dotted
        // spelling ("game.npc.Enemy") will NOT be found.
        //
        // Order-independent: call it before or after setMirror(), the groups are
        // remembered either way.
        void setPrefabGroups(const QVector<PrefabGroup>& groups);

        // ── Deletion + custom context-menu actions ───────────────────────────────
        // Show a per-row trash glyph and a "Delete entity" right-click entry (mirror
        // mode queues a destroy on the sim thread; direct mode destructs under the
        // guard). Off by default.
        void setEntityRemovingEnabled(bool on);
        // ── Right-click menu extensions ─────────────────────────────────────────
        // Static entries: a fixed label + callback, optionally filed under a submenu
        // path (EntityAction::menu, e.g. { "Debug", "Physics" }). Callbacks run on
        // the GUI thread; component entries also get the selected entity's id.
        // Each add returns a handle: a plugin that adds entries must remove them
        // before it unloads (the callbacks live in its code).
        int addEntityAction(const EntityAction& action);
        int addComponentAction(const ComponentAction& action);
        void removeEntityAction(int handle);
        void removeComponentAction(int handle);

        // Dynamic hooks — called each time a menu opens, handed the live QMenu so
        // entries can depend on the entity/component (conditional labels, checkable
        // actions, submenus). Use rpe::subMenu(menu, { "Debug" }) to share a submenu
        // with static entries and other hooks.
        //  • add*MenuHook: any number (one per plugin, say), run in the order added;
        //    the handle goes to removeMenuHook.
        //  • set*MenuHook: the single host hook, replaced on each call (nullptr
        //    clears it); runs before the added hooks.
        using EntityMenuHook = std::function<void(qulonglong entityId, QMenu& menu)>;
        using ComponentMenuHook =
            std::function<void(qulonglong entityId, const QString& component, qulonglong rawId, QMenu& menu)>;
        int addEntityMenuHook(EntityMenuHook hook);
        int addComponentMenuHook(ComponentMenuHook hook);
        void removeMenuHook(int handle);
        void setEntityMenuHook(EntityMenuHook hook);
        void setComponentMenuHook(ComponentMenuHook hook);

        // Bundled get/set of all the above options. setSettings applies every field
        // (filter, snapshot policy, edit policy, component-editing, layout, timers);
        // settings() returns the current configuration.
        void setSettings(const Settings& s);
        // Top-level namespaces hidden from the "Add component" picker — see
        // Settings::hiddenAddNamespaces (default: "settings").
        void setHiddenAddNamespaces(const QStringList& namespaces);
        // Settings::pairRelations on its own.
        void setPairRelations(const QStringList& names);
        // Settings::preferredComponents / Settings::dragToScrub on their own.
        void setPreferredComponents(const QStringList& names);
        void setDragToScrubEnabled(bool on);

        Settings settings() const
        {
            return _settings;
        }

        PropertyEditor* propertyEditor() const
        {
            return _propertyEditor;
        }
        EntityListWidget* entityList() const
        {
            return _entityList;
        }
        ComponentListWidget* componentList() const
        {
            return _componentList;
        }

        // Attach a watch-list widget (host it anywhere — e.g. its own dock page).
        // The browser wires everything: the property tree gains "Pin" / "Unpin" and
        // "Copy line for pin list" in its context menu, pinned rows are tinted,
        // Settings::pinListFile goes to the widget, and the widget receives the
        // mirror channel so pinned values flow (and its edits apply). Mirror mode
        // only — in direct mode there is no producer to feed pinned values.
        void setPinnedPropertiesWidget(PinnedPropertiesWidget* w);

    public slots:
        // Programmatically select an entity — same effect as the user clicking it in
        // the list (updates the component/property panels and emits the selection
        // signals). Both are slots and run on the GUI thread; selection only reads
        // e.id() (never dereferences the world), so either overload is safe to invoke
        // across threads via a queued connection:
        //     QMetaObject::invokeMethod(browser, "selectEntity",
        //                               Qt::QueuedConnection, Q_ARG(flecs::entity, e));
        //     // or, by id:            Q_ARG(qulonglong, id)
        // (flecs::entity is registered as a Qt metatype in the constructor so it can
        // ride a queued connection.) If the entity isn't in the list yet (mirror still
        // loading), the request is remembered and applied when it appears. Returns
        // true if selected immediately.
        bool selectEntity(flecs::entity e);
        // Same, by raw entity id.
        bool selectEntity(qulonglong id);

    signals:
        void propertyEdited(const QString& path, const rttr::variant& newValue);

        // Selection pass-throughs so a host application can react to what the user
        // is inspecting (e.g. highlight the entity in a 3D view). Emitted on the GUI
        // (Qt) thread. `entitySelected` carries a flecs::entity and fires in direct
        // mode only (mirror mode has no world handle here); `entityIdSelected` carries
        // the raw entity id and fires in BOTH modes — connect to this one for a
        // mode-independent "an entity was selected" notification.
        void entitySelected(flecs::entity e);
        void entityIdSelected(qulonglong id);
        void entityDeselected();
        void componentSelected(const ComponentInfo& info);
        void componentDeselected();

    private slots:
        void _onRemoveComponentId(qulonglong rawId);
        void _onEntitySelected(flecs::entity e);
        void _onEntityDeselected();
        void _onComponentSelected(ComponentInfo info);
        void _onComponentDeselected();
        void _onLiveUpdate();
        void _onWriteToggled(bool on);

        // mirror mode
        void _onMirrorPoll();
        void _onEntityIdSelected(qulonglong id);
        void _onComponentNameSelected(const QString& name);
        void _onSpawnPrefab(qulonglong prefabId);
        void _onRemoveEntity(qulonglong entityId);

        // component add/remove
        void _onAddComponent(const QString& name);
        void _onAddPair(qulonglong relation, qulonglong target, const QString& targetPath);
        void _onRemoveComponent(const QString& name);

    protected:
        // Hidden (a closed dock, another tab): the timers slow down to kHiddenPollMs;
        // shown again: their set intervals, and one poll at once.
        void showEvent(QShowEvent* event) override;
        void hideEvent(QHideEvent* event) override;

    private:
        static constexpr int kHiddenPollMs = 250;
        bool _hiddenSlow = false; // hidden after having been shown
        void _applyTimerIntervals();

        // ── Search all components ────────────────────────────────────────────────
        // The property filter, applied to every component of the selected entity:
        // a match count per component in the list while the filter has text, and —
        // with the editor's scope button on — every match in one grouped, editable
        // tree. The search itself runs producer-side in mirror mode (time-sliced, see
        // EcsMirror), on a timer here in direct mode.
        void _onSearchChanged();
        void _updateSearchTarget(); // the entity being searched changed
        void _applySearchResults(const std::vector<MirrorChannel::SearchHit>& hits);
        void _runDirectSearch();
        void _enterGroupView();
        void _leaveGroupView();
        void _rebuildGroups();
        void _onGroupRowPicked(const QString& path);
        bool _groupView = false;
        QString _searchText;
        QStringList _groupKeys;       // the components the grouped view shows
        QSet<QString> _hitPaths;      // grouped rows filled by the last round
        QString _groupFocusPath;      // row last picked in the grouped view (component-relative)
        // Mirror mode: the row to select once its value has arrived (a row matching
        // the filter by value is hidden until then). Tried on each poll, for a while.
        QString _pendingReveal;
        qint64 _pendingRevealUntil = 0; // QDateTime::currentMSecsSinceEpoch() deadline
        QTimer* _searchTimer = nullptr; // direct mode: search rounds
        quint64 _groupRegistryGen = 0; // direct mode: bridge registry the groups were listed at
        RttrVariantWrapper _groupWrapper; // direct mode: WriteBack target of a grouped edit

        // ── A plugin unloading (rpe/core/TypeRelease.h) ──────────────────────────
        // Any thread: drop what this browser holds of the released types.
        void _onTypesReleased(const std::vector<rttr::type>& released);
        // GUI: the property editor unbound itself → rebind once the type is back.
        void _onBoundTypeReleased();
        void _tryRebindReleased();
        int _releaseHandle = 0;
        bool _rebindPending = false;
        QTimer* _rebindTimer = nullptr; // direct mode: retries while a rebind is pending
        quint64 _rebindGen = ~quint64(0);

        void _setupUi();
        void _applyLayout(Layout layout);
        void* _liveComponentPtr() const;
        void _pushInterest();
        // Recompute the "+" picker list: catalog minus components already present.
        void _updateAddable();
        // Direct mode: rebuild the add catalog from the world (mirror mode gets it
        // from the producer).
        void _refreshDirectCatalog();
        // The entities a relationship's "Other target…" step offers.
        QVector<MirrorChannel::TargetEntry> _targetCandidates() const;
        // Re-tint the property tree with the pins of the current entity+component.
        void _refreshPinnedTint();
        // Apply the required-component filter (from _settings) to the entity list and,
        // in mirror mode, to the producer.
        void _applyEntityFilter();
        void _setChannel(const std::shared_ptr<MirrorChannel>& channel); // setMirror, on the GUI thread
        void _clearPanels();     // no entity, no rows: before another world / mirror
        void _leaveMirrorMode(); // back to world mode's editor, toggle and (no) pins
        void _releaseChannel();  // stop what this view asked the producer for
        // Push the configured prefab groups: icons to the widget, tag names to the
        // producer. Re-run whenever the channel changes.
        void _applyPrefabGroups();
        // True when `path`'s top-level namespace is in Settings::hiddenAddNamespaces.
        bool _isHiddenFromAdd(const QString& path) const;

        flecs::world* _world = nullptr;
        EntityListWidget* _entityList = nullptr;
        ComponentListWidget* _componentList = nullptr;
        PropertyEditor* _propertyEditor = nullptr;
        QCheckBox* _writeCheck = nullptr;
        QTimer* _liveTimer = nullptr;
        QVBoxLayout* _mainLayout = nullptr; // host layout; _layoutRoot swapped inside
        QWidget* _layoutRoot = nullptr;     // current splitter tree
        Layout _browserLayout = Layout::Wide;

        flecs::entity _selectedEntity;
        ComponentInfo _selectedComponent;
        RttrVariantWrapper _liveWrapper; // persistent storage backing the editor's instance
        AccessGuard _guard;

        // mirror mode — hold the shared channel (not the EcsMirror), so the GUI
        // keeps it alive and never dereferences a mirror destroyed on the sim
        // thread first. See MirrorChannel.
        std::shared_ptr<MirrorChannel> _channel;
        QTimer* _mirrorTimer = nullptr;
        qulonglong _mirrorEntity = 0;
        QString _mirrorComponent;
        bool _openFieldsOnly = true;

        // Add/remove-component state (mirror mode).
        QVector<MirrorChannel::CatalogEntry> _catalog; // addable data comps + tags
        QVector<MirrorChannel::TargetEntry> _mirrorTargets; // "Other target…" (mirror mode)
        QStringList _currentComps;  // DATA components on the selected entity
        QSet<QString> _currentTags; // TAG rows on the selected entity
        // PairData rows: selection key → the RTTR type name the pair carries. The
        // property tree binds THIS type; pins are disabled for such rows (the pin
        // resolver addresses components by name, not pair ids).
        QHash<QString, QString> _pairTypeName;
        QHash<QString, qulonglong> _pairRawId; // pair key → flecs pair id (for pinning)
        bool _entityAddingEnabled = false;
        // Remembered so setMirror() can (re)push the tags to a channel that did not
        // exist yet when the host configured them — see _applyPrefabGroups().
        QVector<PrefabGroup> _prefabGroups;
        // Menu extensions, each with the handle its add* returned.
        QVector<QPair<int, EntityAction>> _entityActions;
        QVector<QPair<int, ComponentAction>> _componentActions;
        QVector<QPair<int, EntityMenuHook>> _entityMenuHooks;
        QVector<QPair<int, ComponentMenuHook>> _componentMenuHooks;
        EntityMenuHook _entityMenuHook;       // the set*MenuHook slot
        ComponentMenuHook _componentMenuHook; // the set*MenuHook slot
        int _nextMenuHandle = 1;
        void _pushEntityActions();
        void _pushComponentActions();
        void _installMenuHooks();
        qulonglong _menuEntityId() const;
        Settings _settings;

        PinnedPropertiesWidget* _pinWidget = nullptr; // optional watch list (host-owned)
    };

} // namespace rpe

// So a flecs::entity can be passed to selectEntity() through a queued connection
// (Q_ARG(flecs::entity, e)). Only its id is read on the receiving side, never the
// world, so copying it across threads is safe.
Q_DECLARE_METATYPE(flecs::entity)
