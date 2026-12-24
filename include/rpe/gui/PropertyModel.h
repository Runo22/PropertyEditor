#pragma once

#include "rpe/core/rttr_prelude.h"

#include "rpe/core/AccessGuard.h"
#include "rpe/core/PropertyNode.h"

#include <QAbstractItemModel>
#include <QHash>
#include <QSet>
#include <QMutex>

#include <atomic>
#include <functional>
#include <memory>

Q_DECLARE_METATYPE(rttr::variant)

namespace rpe
{
    struct NamedElement;

    // Custom item-data roles exposed to the delegate.
    // (rttr::property is not default-constructible, so it cannot be a QVariant;
    //  the metadata the delegate needs is surfaced through plain roles instead.)
    enum PropertyRole
    {
        HasLocalEditRole = Qt::UserRole + 1,
        PropertyPathRole, // QString dot-path
        RttrVariantRole,  // current effective rttr::variant
        IsLeafRole,       // bool — true if directly editable leaf
        EditorHintRole,   // QString — rpe::editor::* (empty if unset)
        MinRole,          // double  — invalid QVariant if unset
        MaxRole,          // double  — invalid QVariant if unset
        StepRole,         // double  — invalid QVariant if unset
        DecimalsRole,     // int     — invalid QVariant if unset
        IsArrayRole,      // bool    — true for a sequential/array parent node
        DeclaredTypeRole, // rttr::variant wrapping the node's declared rttr::type
        FlagsRole,        // bool    — true if the enum property carries hint::Flags
        FilterValueRole,  // QString — the value's text without its unit, for filtering and
                          //           copying (expansion-independent: a collapsed struct's
                          //           "[a, b]" summary or an array's "[N]" is matchable
                          //           even while expanded)
        ReadOnlyRole,     // QString — why the row can't be edited (see rpe::readOnlyReason);
                          //           empty when it can. Drives the lock mark + tooltip.
        InlineVectorRole, // bool    — a struct row of 2–4 writable numeric fields that
                          //           edits inline as one row (x / y / z / w boxes)
        GroupKeyRole,     // QString — grouped view (bindGroups): the row's group key; empty otherwise
        IsGroupRole,      // bool    — the row is a group header (one per component)
        GroupCountRole,   // int     — a group header's match count (setGroupCounts); 0 = none
        StablePathRole,   // QString — the row's path with each named element addressed by
                          //           NAME ("stats.{armor}.value", rpe/core/NamedElement.h);
                          //           what a pin should keep. Same as PropertyPathRole otherwise.
        RowLabelPathRole, // QString — a named element row: its name field's path (to watch
                          //           it in mirror mode); empty otherwise
        UnitsRole,        // QString — the number's unit (hint::Units, its own or from the
                          //           struct / array it is in); invalid QVariant if unset
        IsCategoryRole,   // bool    — the row is a section header (hint::Category): no
                          //           value, never editable; its path addresses nothing
    };

    // How committed edits are applied.
    enum class EditPolicy
    {
        // Keep the edit as a LOCAL DRAFT: the row shows your value and stops
        // following live updates until reset. The bound object/world is never
        // touched. (Formerly named "Override" — nothing is ever written.)
        LocalEdit,
        WriteBack, // write the value straight into the bound object (true "set data")
    };

    // ─────────────────────────────────────────────────────────────────────────────
    //  PropertyModel — QAbstractItemModel over an RTTR type's property graph.
    //
    //  Design goals:
    //   • Schema is built once (bindType). The hot path (refresh) only re-reads
    //     values and emits tight dataChanged ranges — no tree rebuilds, no per-row
    //     allocations — so dozens of these can update at 50Hz+.
    //   • setPropertyValue() is thread-safe: values pushed from a worker/sim thread
    //     are coalesced and flushed on the GUI thread.
    //   • Two edit policies (local-edit vs. write-back), selectable per instance.
    // ─────────────────────────────────────────────────────────────────────────────
    class PropertyModel : public QAbstractItemModel
    {
        Q_OBJECT

    public:
        explicit PropertyModel(QObject* parent = nullptr);
        ~PropertyModel() override;

        // ── Schema (GUI thread) ──────────────────────────────────────────────────
        void bindType(rttr::type type);
        void unbind();

        // Grouped view — several objects in one tree, one header row per group (the
        // browser's "search all components"). Each group's rows edit like a bound
        // type's. Their paths carry the group: groupPath(key, "position.x"), so
        // setPropertyValue, the edit sink and PropertyPathRole all address a row in
        // a group unambiguously; splitGroupPath takes one apart.
        struct Group
        {
            QString key;   // identity (a component's selection key)
            QString label; // header text
            rttr::type type = rttr::type::get<void>();
        };
        void bindGroups(const QVector<Group>& groups);
        bool isGrouped() const
        {
            return _grouped;
        }
        static QString groupPath(const QString& key, const QString& relPath);
        // False for a path that isn't a group path (then *relPath = path).
        static bool splitGroupPath(const QString& path, QString* key, QString* relPath);
        // WriteBack target per group (the grouped counterpart of setInstanceProvider).
        void setGroupInstanceProvider(std::function<rttr::instance(const QString& key)> provider);
        // Match counts shown on the group headers (GroupCountRole).
        void setGroupCounts(const QHash<QString, int>& counts);
        // Forget the values of the row at `path` and everything below it (GUI
        // thread; frozen rows keep theirs) — e.g. a grouped search hit that stopped
        // matching: its fields must not linger with values from an older round.
        void clearValues(const QString& path);
        QModelIndex groupIndex(const QString& key) const;
        // The row at `path` (column 0), or an invalid index.
        QModelIndex indexForPath(const QString& path) const;
        rttr::type boundType() const
        {
            return _boundType;
        }
        // Whether any row laid out since the last bind is a section header.
        bool hasCategories() const
        {
            return _hasCategories;
        }

        // ── Data ─────────────────────────────────────────────────────────────────
        // Re-read every property from a live instance (GUI thread).
        void refresh(const rttr::instance& obj);

        // Inject one value by dot-path from any thread (coalesced, flushed on GUI thread).
        void setPropertyValue(const QString& path, rttr::variant val);
        // Same, with the NAMES of the named-element arrays in it as text, keyed by
        // each array's path: the rows show these instead of reading the names from
        // `val` — whose string_view / const char* names point into the source's
        // memory (the mirror's simulation). See rpe/core/NamedElement.h.
        void setPropertyValue(const QString& path, rttr::variant val, const QHash<QString, QStringList>& names);
        // Named elements marked / unmarked since the rows were laid out (see
        // TypeBridge::setNamedElement): lay the arrays out again. Called by refresh()
        // and by value injection; a host feeding nothing can call it on a timer.
        void syncNamedElements();

        // ── Editing behaviour ────────────────────────────────────────────────────
        void setReadOnly(bool ro);
        bool isReadOnly() const
        {
            return _readOnly;
        }

        void setEditPolicy(EditPolicy p)
        {
            _editPolicy = p;
        }
        EditPolicy editPolicy() const
        {
            return _editPolicy;
        }

        // Provider that returns the object writes should target (for WriteBack and
        // for refreshing after a write). May be empty.
        void setInstanceProvider(std::function<rttr::instance()> provider);

        // Optional guard wrapped around WriteBack writes (instance provider + set),
        // for objects owned by another thread. See rpe/core/AccessGuard.h.
        void setWriteGuard(AccessGuard guard);

        // When set, committed edits are routed here instead of being written or
        // pinned, and the row resumes live updates immediately (used by mirror mode:
        // the edit is queued to the sim thread, which echoes the new value back).
        void setEditSink(std::function<void(const QString&, const rttr::variant&)> sink);

        // Dot-paths of every directly-editable leaf in the current schema.
        QStringList allLeafPaths() const;

        // Paths pinned to a watch list (PinnedPropertiesWidget). Purely visual
        // here: pinned rows are tinted so they are recognisable in the main tree.
        void setPinnedPaths(const QSet<QString>& paths);

        // View → model expansion state. A COLLAPSED struct row with few fields
        // shows a compact "[a, b]" summary of its children in the value column;
        // expanding it hides the summary (the children now show the values), so
        // the same data is never on screen twice. The view reports its expand/
        // collapse transitions here (PropertyEditor wires QTreeView::expanded/
        // collapsed). Arrays are unaffected — they always show "[N]".
        void setPathExpanded(const QString& path, bool expanded);
        bool isPinnedPath(const QString& path) const
        {
            return _pinnedPaths.contains(path);
        }

        // ── Local edit / reset ──────────────────────────────────────────────────────
        void beginLocalEdit(const QString& path);
        // The pin an open inline editor puts on its row (so live updates can't
        // overwrite what you're typing) — a local edit too, but a transient one:
        // hasAnyLocalEdit() doesn't count it until a commit turns it into a real
        // draft (LocalEdit policy). Used by PropertyDelegate.
        void beginEditorPin(const QString& path);
        void resetNode(const QString& path);
        void resetAll();
        // Frozen values the user has (drafts, "Local edit") — not an open editor's pin.
        bool hasAnyLocalEdit() const;

        // ── QAbstractItemModel ───────────────────────────────────────────────────
        QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
        QModelIndex parent(const QModelIndex& child) const override;
        int rowCount(const QModelIndex& parent = {}) const override;
        int columnCount(const QModelIndex& parent = {}) const override;
        QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
        bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;
        Qt::ItemFlags flags(const QModelIndex& index) const override;
        QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    signals:
        void propertyEdited(const QString& path, const rttr::variant& newValue);
        // Fires when the set of locally-edited (frozen) nodes may have changed — a
        // node was frozen, reset, or an edit released one. Lets the view enable the
        // Reset control only while there is actually something frozen to release.
        void localEditsChanged();
        // The bound type was released (TypeBridge::unregisterType — a plugin is
        // unloading): the model has unbound itself. `typeName` is the released type's
        // RTTR name, for rebinding once it is registered again.
        void boundTypeReleased(const QString& typeName);

    private slots:
        void _flushPending();

    private:
        QModelIndex _indexFromNode(PropertyNode* node, int column = 0) const;
        void _resetRoot();
        void _buildTree(PropertyNode* owner, rttr::type type, const QString& prefix);
        static bool _nestsTooDeep(const PropertyNode* parent, rttr::type type);
        void _refreshNode(PropertyNode* node, const rttr::variant& val);
        void _clearNode(PropertyNode* node); // no value: it and everything under it
        void _refreshSequential(PropertyNode* node, const rttr::variant& val);
        void _rebuildArrayChildren(PropertyNode* node, const rttr::variant& arrayVal);
        void _refreshAssociative(PropertyNode* node, const rttr::variant& val);
        struct MapEntry
        {
            QString key;   // in the row's path (TypeRenderer::keyString)
            QString shown; // in the name column (an enum key: its label)
            rttr::variant value;
        };
        void _rebuildAssocChildren(PropertyNode* node,
                                   const QVector<MapEntry>& entries,
                                   rttr::type valueType);
        // After an edit / reset releases an element: apply the resize its array held
        // back meanwhile (queued — see _catchUpResizes). Empty path: every array.
        void _scheduleCatchUp(const QString& path);
        void _catchUpResizes(const QString& path);
        static bool _anyDescendantLocallyEdited(const PropertyNode* node);
        // Named elements: make `elem` one row (its name / value fields leave the
        // child rows), and show its name.
        void _shapeNamedElement(PropertyNode* elem, const NamedElement& named);
        void _syncNamedRow(PropertyNode* elem);
        QString _stablePath(const PropertyNode* node) const;
        QHash<QString, QStringList> _givenLabels; // array path → names given as text
        quint64 _namedGen = 0;                    // TypeBridge::namedElementGeneration() laid out
        void _applyBatch(const QHash<QString, rttr::variant>& batch);
        bool _emitDirtyRanges(PropertyNode* parent);
        QString _structSummary(PropertyNode* node) const;
        void _collectNodes(PropertyNode* node, QHash<QString, PropertyNode*>& out) const;
        void _forgetNodes(PropertyNode* node); // remove node + its subtree from _nodeByPath
        PropertyNode* _findNode(const QString& path) const;
        bool _applyEdit(PropertyNode* node, const rttr::variant& newVal);
        // Type release (rpe/core/TypeRelease.h): runs on the releasing thread, drops
        // every reflected handle/value the tree holds, then queues _finishRelease.
        void _onTypesReleased(const std::vector<rttr::type>& released);
        // Grouped view: the group header above `node` (nullptr if not grouped).
        const PropertyNode* _groupOf(const PropertyNode* node) const;
        // The section `category` of `parent` (hint::Category), made on first use.
        PropertyNode* _categoryNode(PropertyNode* parent, const QString& category, const QString& prefix);
        QString _valueText(const PropertyNode* node) const; // a leaf's, without its unit
        bool _isGroupNode(const PropertyNode* node) const
        {
            return _grouped && node && node->parent() == _root.get();
        }
        bool _hasCategories = false;
        bool _grouped = false;
        QString _editorPinPath; // the row an open editor pinned (see beginEditorPin)
        QHash<const PropertyNode*, QString> _groupKeys; // header node → key
        QHash<QString, int> _groupCounts;
        std::function<rttr::instance(const QString&)> _groupInstanceProvider;
        void _finishRelease();

        int _releaseHandle = 0;
        std::atomic<bool> _released { false };
        QString _releasedTypeName;

        std::unique_ptr<PropertyNode> _root;
        QHash<QString, PropertyNode*> _nodeByPath;
        rttr::type _boundType = rttr::type::get<void>();
        // Why a node can't be edited (rpe::readOnlyReason), cached per PATH — not per
        // node pointer: array rows are rebuilt on refresh, and a new node landing at a
        // freed node's address must not inherit its answer — and dropped whenever the
        // bound schema, the bridge registry or the set of locked types changes.
        // flags() is asked on every paint.
        QString _readOnlyReason(const PropertyNode* node) const;
        // A struct of 2–4 numeric (non-bool, non-enum, int-sized or floating) leaf
        // fields, none of them read-only: its row can be edited inline as a vector.
        bool _isInlineVector(const PropertyNode* node) const;
        mutable QHash<QString, QString> _roCache;
        mutable quint64 _roRegistryGen = ~quint64(0);
        mutable quint64 _roLockGen = ~quint64(0);

        mutable QMutex _pendingMutex;
        QHash<QString, rttr::variant> _pendingUpdates;
        QHash<QString, QStringList> _pendingLabels;
        std::atomic<bool> _flushScheduled { false };

        bool _readOnly = false;
        QSet<QString> _pinnedPaths;   // watch-list tint (see setPinnedPaths)
        QSet<QString> _expandedPaths; // rows currently expanded in the view (see setPathExpanded)
        EditPolicy _editPolicy = EditPolicy::LocalEdit;
        std::function<rttr::instance()> _instanceProvider;
        AccessGuard _writeGuard;
        std::function<void(const QString&, const rttr::variant&)> _editSink;
    };

} // namespace rpe
