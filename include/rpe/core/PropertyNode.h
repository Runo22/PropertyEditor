#pragma once

#include "rpe/core/rttr_prelude.h"

#include <QString>
#include <QVector>

namespace rpe
{

    // ─────────────────────────────────────────────────────────────────────────────
    //  PropertyNode — one row in the property tree.
    //
    //  The tree is built once from rttr::type metadata (the *schema*) and is never
    //  rebuilt during value updates, except for sequential containers whose element
    //  count changed. This keeps the hot live-update path allocation-free.
    // ─────────────────────────────────────────────────────────────────────────────
    class PropertyNode
    {
    public:
        PropertyNode(QString name, QString path, rttr::type type,
                     rttr::property prop, // invalid for synthetic nodes (array elements)
                     PropertyNode* parent = nullptr);
        ~PropertyNode();

        PropertyNode(const PropertyNode&) = delete;
        PropertyNode& operator=(const PropertyNode&) = delete;

        // ── Tree structure (non-owning parent, owning children) ──────────────────
        PropertyNode* parent() const
        {
            return _parent;
        }
        void setParent(PropertyNode* p) // for a node already moved to p's ownership
        {
            _parent = p;
        }
        QVector<PropertyNode*>& children()
        {
            return _children;
        }
        const QVector<PropertyNode*>& children() const
        {
            return _children;
        }
        int row() const;

        // ── Identity / schema ────────────────────────────────────────────────────
        const QString& name() const
        {
            return _name;
        }
        const QString& displayName() const
        {
            return _displayName.isEmpty() ? _name : _displayName;
        }
        const QString& path() const
        {
            return _path;
        }
        const QString& tooltip() const
        {
            return _tooltip;
        }
        rttr::type type() const
        {
            return _type;
        }
        rttr::property prop() const
        {
            return _prop;
        }
        bool isArrayElement() const
        {
            return _arrayElement;
        }
        bool isLeaf() const
        {
            return _children.isEmpty() && !_expandable;
        }
        bool isExpandable() const
        {
            return _expandable;
        }
        // A section header (rpe::hint::Category): no property and no value of its
        // own, only the rows it groups — which stay fields of the struct above it,
        // so everything that walks a struct's fields goes through eachField().
        bool isCategory() const
        {
            return _category;
        }
        void setCategory(bool v)
        {
            _category = v;
        }
        // The rows of this struct's (or root's) fields, whatever section they're in.
        template <class Fn>
        void eachField(Fn&& fn) const
        {
            for (PropertyNode* c : _children)
            {
                if (!c->isCategory())
                {
                    fn(c);
                    continue;
                }
                for (PropertyNode* g : c->_children)
                {
                    fn(g);
                }
            }
        }
        // The unit its number is shown with (rpe::hint::Units) — its own, or the one
        // of the struct / array it is in.
        const QString& units() const
        {
            return _units;
        }
        void setUnits(QString s)
        {
            _units = std::move(s);
        }

        void setDisplayName(QString s)
        {
            _displayName = std::move(s);
        }
        void setTooltip(QString s)
        {
            _tooltip = std::move(s);
        }
        void setArrayElement(bool v)
        {
            _arrayElement = v;
        }
        void setExpandable(bool v)
        {
            _expandable = v;
        }

        // ── Value state ──────────────────────────────────────────────────────────
        const rttr::variant& liveValue() const
        {
            return _liveValue;
        }
        const rttr::variant& localEditValue() const
        {
            return _localEditValue;
        }
        const rttr::variant& effectiveValue() const
        {
            return _hasLocalEdit ? _localEditValue : _liveValue;
        }
        bool hasLocalEdit() const
        {
            return _hasLocalEdit;
        }
        bool isDirty() const
        {
            return _isDirty;
        }
        const QString& cachedDisplay() const
        {
            return _cachedDisplay;
        }

        void setLiveValue(const rttr::variant& v);
        // Update the underlying live value WITHOUT marking the node dirty — used to
        // keep a locally-edited (frozen) leaf's live value current beneath its shown
        // draft, so a later reset snaps straight to the real live value instead of a
        // stale one. Does not touch the displayed value or the cached display.
        void setLiveValueQuiet(const rttr::variant& v)
        {
            _liveValue = v;
        }
        void setLocalEditValue(const rttr::variant& v);
        void setLocalEdit(bool v)
        {
            _hasLocalEdit = v;
            _isDirty = true;
            _cachedDisplay = QString(); // display source flips (live ↔ draft) → recompute
        }
        void clearDirty()
        {
            _isDirty = false;
        }
        void setCachedDisplay(const QString& s) const
        {
            _cachedDisplay = s;
        }

        // Drop every reflected handle and value in this subtree (types become void,
        // properties invalid, values empty) — for a plugin unload: what remains is
        // rpe-owned (names, paths, cached display text), safe to read or destroy
        // after the plugin's module is gone. See rpe/core/TypeRelease.h.
        void releaseReflection();

        // ── Named element (rpe/core/NamedElement.h) ──────────────────────────────
        // An array element shown as ONE row: its name field and (when it is a plain
        // value) its value field are owned here instead of being child rows — the
        // row shows the name and edits the value. They keep their own paths, so
        // updates, edits, freezes and pins land on them as on any field.
        PropertyNode* rowLabel() const
        {
            return _rowLabel;
        }
        PropertyNode* rowValue() const
        {
            return _rowValue;
        }
        // Takes ownership (either may be null).
        void setRowFields(PropertyNode* label, PropertyNode* value);
        // True for a row label / row value (it has no row of its own).
        bool isRowField() const
        {
            return _parent && (_parent->_rowLabel == this || _parent->_rowValue == this);
        }

        // ── Sequential-container bookkeeping ─────────────────────────────────────
        int arraySize() const
        {
            return _arraySize;
        }
        void setArraySize(int s)
        {
            _arraySize = s;
        }

    private:
        QString _name;
        QString _displayName;
        QString _path;
        QString _tooltip;
        QString _units;
        rttr::type _type;
        rttr::property _prop;
        PropertyNode* _parent = nullptr;
        QVector<PropertyNode*> _children;

        rttr::variant _liveValue;
        rttr::variant _localEditValue;
        bool _hasLocalEdit = false;
        bool _isDirty = false;
        bool _arrayElement = false;
        bool _expandable = false;
        bool _category = false;
        mutable QString _cachedDisplay;
        int _arraySize = -1; // -1 = not a sequential node
        PropertyNode* _rowLabel = nullptr; // owned (named element)
        PropertyNode* _rowValue = nullptr; // owned (named element)
    };

} // namespace rpe
