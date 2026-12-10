#include "rpe/ecs/PinnedPropertiesWidget.h"

#include "rpe/core/NamedElement.h"
#include "rpe/core/ReadOnly.h"
#include "rpe/core/RttrBridge.h"
#include "rpe/core/TypeBridge.h"
#include "rpe/core/TypeRelease.h"
#include "rpe/core/TypeRenderer.h"
#include "rpe/ecs/ComponentScan.h"
#include "rpe/ecs/EcsMirror.h"
#include "rpe/gui/PropertyDelegate.h"
#include "rpe/gui/PropertyModel.h" // Q_DECLARE_METATYPE(rttr::variant)
#include "rpe/gui/VariantEditorFactory.h"

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <map>

namespace rpe
{

    namespace
    {
        enum ItemRole
        {
            PinKindRole = Qt::UserRole + 40, // int (RowKind) — column 0
            PinKeyRole,                      // QString — a value cell's row key
            PinRuleRole,                  // bool — column 0 of a field row put here by a rule
            PinGroupRole,                 // QString — a group's collapse key
        };

        enum RowKind
        {
            FieldRow = 0,
            EntityGroup = 1,
            ComponentGroup = 2,
        };

        const QString kDefaultGroup = QStringLiteral("rpe/PinnedProperties");

        // U+2026 HORIZONTAL ELLIPSIS via an explicit escape: robust against the
        // compiler misreading the source encoding (a raw non-ASCII literal turns
        // into mojibake on MSVC without /utf-8).
        QString placeholderText()
        {
            return QStringLiteral("\u2026");
        }

        QColor mix(const QColor& a, const QColor& b, double t)
        {
            return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                    a.blueF() + (b.blueF() - a.blueF()) * t);
        }

        // Resolve a pinned leaf's DECLARED rttr type from its component name + dot
        // path, WITHOUT a live value. This lets an editor open the instant a property
        // is pinned — before the first mirror value lands — instead of showing a dead
        // "…" cell that can't be edited. Returns an invalid type when it can't resolve
        // (unbridged component, or an array/map [index] segment we don't walk here);
        // callers then fall back to the live value's type.
        rttr::type pinDeclaredType(const MirrorChannel::PinKey& k)
        {
            const rttr::type invalid = rttr::type::get_by_name(std::string());
            rttr::type t = TypeBridge::resolveByName(k.component.toStdString());
            if (!t.is_valid())
            {
                return invalid;
            }
            for (const QString& seg : k.path.split(QLatin1Char('.'), Qt::SkipEmptyParts))
            {
                if (seg.startsWith(QLatin1Char('['))) // array index / map key — not walked
                {
                    return invalid;
                }
                const rttr::property p = TypeRenderer::rawType(t).get_property(seg.toStdString());
                if (!p.is_valid())
                {
                    return invalid;
                }
                t = p.get_type();
            }
            return TypeRenderer::rawType(t);
        }

        using LastValues = QHash<QString, rttr::variant>;
        using Row = PinnedPropertiesWidget::Row;

        // The type an editor for this row should be built from: the DECLARED type when
        // resolvable (so pins are editable before any value arrives), otherwise the
        // last mirrored value's type. Invalid when neither is available.
        rttr::type pinLeafType(const Row* row, const QString& key, const LastValues& values)
        {
            if (!row)
            {
                return rttr::type::get_by_name(std::string());
            }
            const rttr::type dt = pinDeclaredType(row->key);
            if (dt.is_valid() && dt != rttr::type::get<void>())
            {
                return dt;
            }
            const rttr::variant last = values.value(key);
            if (last.is_valid())
            {
                return TypeRenderer::rawType(last.get_type());
            }
            return rttr::type::get_by_name(std::string()); // invalid
        }

        // QTreeWidget with its index ↔ item mapping reachable by the delegate.
        class PinTree : public QTreeWidget
        {
        public:
            using QTreeWidget::QTreeWidget;
            QTreeWidgetItem* item(const QModelIndex& index) const
            {
                return itemFromIndex(index);
            }
        };

        // ─────────────────────────────────────────────────────────────────────────
        //  PinCellDelegate — paints the group bands and the field names, and gives
        //  value cells the same type-specialized inline editor as the property grid
        //  (bool → check box, number → spin box, enum → combo, QColor → picker,
        //  path → file/dir picker, string → line edit…). A committed value goes
        //  straight to the channel as a pin edit.
        // ─────────────────────────────────────────────────────────────────────────
        class PinCellDelegate : public QStyledItemDelegate
        {
        public:
            using RowAt = std::function<const Row*(const QModelIndex&)>;
            using Commit = std::function<void(const QString& key, const rttr::variant&)>;
            using Arm = std::function<void(const QString& key)>;

            PinCellDelegate(PinTree* tree, const LastValues* values, RowAt rowAt, Commit commit, Arm arm, QObject* parent)
                : QStyledItemDelegate(parent)
                , _tree(tree)
                , _values(values)
                , _rowAt(std::move(rowAt))
                , _commit(std::move(commit))
                , _arm(std::move(arm))
            {
            }

            void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
            {
                const QModelIndex first = index.siblingAtColumn(0);
                const int kind = first.data(PinKindRole).toInt();
                if (kind == EntityGroup || kind == ComponentGroup)
                {
                    _paintGroup(painter, option, index, kind);
                    return;
                }
                if (index.column() == 0)
                {
                    _paintField(painter, option, index);
                    return;
                }
                const QString key = index.data(PinKeyRole).toString();
                const Row* row = key.isEmpty() ? nullptr : _rowAt(index);
                if (row && row->missing)
                {
                    // Not there right now: the "—" in the disabled text colour.
                    QStyleOptionViewItem o(option);
                    o.palette.setColor(QPalette::Text, o.palette.color(QPalette::Disabled, QPalette::Text));
                    QStyledItemDelegate::paint(painter, o, index);
                    return;
                }
                if (!row || row->readOnly.isEmpty())
                {
                    QStyledItemDelegate::paint(painter, option, index);
                    return;
                }
                // Same read-only look as the property grid: full-cell background, the
                // value in the remaining width, a faint lock at the right edge.
                QStyleOptionViewItem o(option);
                initStyleOption(&o, index);
                paintItemReservingRight(painter, o, readOnlyLockWidth(option));
                paintReadOnlyLock(painter, option);
            }

            QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
            {
                QSize s = QStyledItemDelegate::sizeHint(option, index);
                if (index.column() == 0 && index.data(PinKindRole).toInt() == FieldRow)
                {
                    s.rwidth() += kMarkWidth; // the rule mark before the name
                }
                return s;
            }

            QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
            {
                TypeUseScope scope; // see rpe/core/TypeRelease.h
                const QString key = index.data(PinKeyRole).toString();
                const Row* row = key.isEmpty() ? nullptr : _rowAt(index);
                if (!row || !row->readOnly.isEmpty() || row->missing)
                {
                    return nullptr; // read-only, a summary, or not there now: never an editor
                }
                // Drive the editor from the leaf's declared type (resolvable straight
                // after pinning) and fall back to the mirrored value's type. No hint
                // metadata in the pin list → default numeric ranges.
                const rttr::type t = pinLeafType(row, key, *_values);
                if (!t.is_valid())
                {
                    return nullptr;
                }
                QWidget* editor = varedit::makeEditor(t, QString(), {}, parent);
                if (editor)
                {
                    // An editor is actually open on this row now: pause live refresh
                    // for it until it closes (see the closeEditor connection).
                    _arm(key);
                    varedit::commitOnFocusLeave(const_cast<PinCellDelegate*>(this), editor);
                }
                return editor;
            }

            void setEditorData(QWidget* editor, const QModelIndex& index) const override
            {
                // Seed from the live value if one has arrived; otherwise the editor
                // opens at its type default (empty line edit, 0, first enum, …).
                TypeUseScope scope;
                const QString key = index.data(PinKeyRole).toString();
                varedit::setEditorData(editor, _values->value(key));
                varedit::rememberOpeningValue(editor, pinLeafType(_rowAt(index), key, *_values));
            }

            void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override
            {
                TypeUseScope scope;
                const QString key = index.data(PinKeyRole).toString();
                const rttr::type t = pinLeafType(_rowAt(index), key, *_values);
                rttr::variant edit;
                {
                    const rttr::variant v = varedit::readEditorData(editor, t);
                    if (!v.is_valid() || varedit::unchangedSinceOpen(editor, v))
                    {
                        return; // left unchanged → no write (see unchangedSinceOpen)
                    }
                    // An enum travels as its integer (see PropertyDelegate::setModelData).
                    edit = v.get_type().is_enumeration() ? rttr::variant(static_cast<int64_t>(TypeRenderer::enumBits(v))) : v;
                }
                _commit(key, edit);
            }

            void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex&) const override
            {
                editor->setGeometry(option.rect);
            }

        private:
            static constexpr int kMarkWidth = 14;

            // A group header: a band across the row, the entity bold / the component
            // dim, with a dim note at the right (entity id).
            void _paintGroup(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index, int kind) const
            {
                const QPalette& pal = option.palette;
                const QColor base = pal.color(QPalette::Base);
                const QColor text = pal.color(QPalette::Text);
                p->save();
                p->fillRect(option.rect, mix(base, text, kind == EntityGroup ? 0.10 : 0.05));
                if (option.state & QStyle::State_Selected)
                {
                    QColor hl = pal.color(QPalette::Highlight);
                    hl.setAlphaF(0.35);
                    p->fillRect(option.rect, hl);
                }
                QFont f = option.font;
                f.setBold(kind == EntityGroup);
                const QRect r = option.rect.adjusted(4, 0, -6, 0);
                int noteW = 0;
                const QString note = index.data(Qt::UserRole + 60).toString();
                const QColor dim = mix(base, text, 0.55);
                if (!note.isEmpty())
                {
                    QFont nf = option.font;
                    nf.setPointSizeF(nf.pointSizeF() * 0.9);
                    p->setFont(nf);
                    p->setPen(dim);
                    noteW = QFontMetrics(nf).horizontalAdvance(note) + 12;
                    if (noteW < r.width() / 2)
                    {
                        p->drawText(r, Qt::AlignVCenter | Qt::AlignRight, note);
                    }
                    else
                    {
                        noteW = 0;
                    }
                }
                p->setFont(f);
                p->setPen(kind == EntityGroup ? text : dim);
                const QString label = index.data(Qt::DisplayRole).toString();
                p->drawText(r.adjusted(0, 0, -noteW, 0), Qt::AlignVCenter | Qt::AlignLeft,
                            QFontMetrics(f).elidedText(label, Qt::ElideMiddle, r.width() - noteW));
                p->restore();
            }

            // A field name: a small teal diamond when an auto-pin rule put it here,
            // then the name, elided at the LEFT so its end (the leaf) stays visible.
            void _paintField(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const
            {
                QStyleOptionViewItem o(option);
                initStyleOption(&o, index);
                const QString name = o.text;
                o.text.clear();
                const QWidget* w = o.widget;
                QStyle* style = w ? w->style() : QApplication::style();
                style->drawControl(QStyle::CE_ItemViewItem, &o, p, w);

                p->save();
                QRect r = o.rect.adjusted(4, 0, -4, 0);
                if (index.data(PinRuleRole).toBool())
                {
                    const int s = 4;
                    const QPoint c(r.left() + s + 1, r.center().y() + 1);
                    QPolygon d;
                    d << QPoint(c.x(), c.y() - s) << QPoint(c.x() + s, c.y()) << QPoint(c.x(), c.y() + s) << QPoint(c.x() - s, c.y());
                    p->setRenderHint(QPainter::Antialiasing);
                    p->setPen(Qt::NoPen);
                    p->setBrush(QColor(0x4D, 0xB6, 0xAC)); // the "pinned" teal of the property grid
                    p->drawPolygon(d);
                }
                r.setLeft(r.left() + kMarkWidth);
                const bool selected = o.state & QStyle::State_Selected;
                p->setPen(o.palette.color(selected ? QPalette::HighlightedText : QPalette::Text));
                p->setFont(o.font);
                p->drawText(r, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(o.font).elidedText(name, Qt::ElideLeft, r.width()));
                p->restore();
            }

            PinTree* _tree;
            const LastValues* _values;
            RowAt _rowAt;
            Commit _commit;
            Arm _arm;
        };

        QString viewModeName(PinnedPropertiesWidget::ViewMode m)
        {
            return m == PinnedPropertiesWidget::ViewMode::SideBySide ? QStringLiteral("sideBySide") : QStringLiteral("byEntity");
        }

        // Entity order in the list: by label (case-insensitive), then id.
        bool entityLess(const QPair<QString, qulonglong>& a, const QPair<QString, qulonglong>& b)
        {
            const int c = QString::compare(a.first, b.first, Qt::CaseInsensitive);
            return c != 0 ? c < 0 : a.second < b.second;
        }
    } // namespace

    // ─────────────────────────────────────────────────────────────────────────────

    PinnedPropertiesWidget::PinnedPropertiesWidget(QWidget* parent)
        : QWidget(parent)
    {
        _setupUi();
        // A plugin unloading: drop the last values (a value read through a plugin's
        // property calls into it when destroyed). The rows keep their text; the next
        // poll refills the values.
        _releaseHandle = addTypeReleaseHandler([this](const std::vector<rttr::type>&) {
            _lastValues.clear();
            _orphanValues.clear();
        });
        _timer = new QTimer(this);
        _timer->setInterval(33); // ~30 Hz, same cadence as the browser's mirror poll
        connect(_timer, &QTimer::timeout, this, &PinnedPropertiesWidget::pollNow);
        _saveTimer = new QTimer(this);
        _saveTimer->setSingleShot(true);
        _saveTimer->setInterval(400);
        connect(_saveTimer, &QTimer::timeout, this, [this] { _saveSettings(); });
        // The pin list file: read again shortly after it changes — editors save in
        // steps (truncate + write, or write a temp file and rename it over).
        _watcher = new QFileSystemWatcher(this);
        _reloadTimer = new QTimer(this);
        _reloadTimer->setSingleShot(true);
        _reloadTimer->setInterval(150);
        connect(_reloadTimer, &QTimer::timeout, this, &PinnedPropertiesWidget::reloadPinList);
        connect(_watcher, &QFileSystemWatcher::fileChanged, this, [this] { _reloadTimer->start(); });
        // The folder too: the file being created, or replaced by a rename.
        connect(_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { _reloadTimer->start(); });
        // Load what was saved last run (view, column split).
        setSettingsGroup(kDefaultGroup);
    }

    PinnedPropertiesWidget::~PinnedPropertiesWidget()
    {
        if (_saveTimer->isActive())
        {
            _saveSettings();
        }
        removeTypeReleaseHandler(_releaseHandle);
        TypeUseScope scope;
        _lastValues.clear();
        _orphanValues.clear();
    }

    void PinnedPropertiesWidget::_setupUi()
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);

        _title = new QLabel(tr("Pinned properties"), this);
        _title->setStyleSheet(QStringLiteral("font-weight: bold; padding: 2px 4px;"));
        layout->addWidget(_title);

        _toolbar = new QWidget(this);
        auto* tl = new QHBoxLayout(_toolbar);
        tl->setContentsMargins(0, 0, 0, 0);
        tl->setSpacing(6);
        _filter = new QLineEdit(_toolbar);
        _filter->setObjectName(QStringLiteral("pinFilter"));
        _filter->setPlaceholderText(tr("Filter\u2026"));
        _filter->setClearButtonEnabled(true);
        tl->addWidget(_filter, 1);
        _viewCombo = new QComboBox(_toolbar);
        _viewCombo->setObjectName(QStringLiteral("pinViewMode"));
        _viewCombo->addItem(tr("By entity"));
        _viewCombo->addItem(tr("Side by side"));
        _viewCombo->setToolTip(tr("By entity: each entity with its components.\nSide by side: one value column per entity."));
        tl->addWidget(_viewCombo);
        layout->addWidget(_toolbar);

        auto* tree = new PinTree(this);
        _tree = tree;
        _tree->setColumnCount(2);
        _tree->setHeaderLabels({ tr("Property"), tr("Value") });
        _tree->setRootIsDecorated(true);
        _tree->setIndentation(12);
        _tree->setAlternatingRowColors(true);
        _tree->setUniformRowHeights(true);
        _tree->setTextElideMode(Qt::ElideMiddle);
        _tree->header()->setStretchLastSection(true);
        _tree->header()->setSectionResizeMode(QHeaderView::Interactive);
        _tree->header()->setMinimumSectionSize(50);
        _tree->header()->setSectionsMovable(false);
        _tree->header()->setTextElideMode(Qt::ElideLeft); // entity columns: keep the distinguishing end
        _tree->setContextMenuPolicy(Qt::CustomContextMenu);
        // No built-in edit triggers: editing is started explicitly below, ONLY for
        // value cells — otherwise a double-click on a name could rename it.
        _tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        auto* delegate = new PinCellDelegate(
            tree,
            &_lastValues,
            [this, tree](const QModelIndex& idx) { return _rowAt(tree->item(idx), idx.column()); },
            [this](const QString& key, const rttr::variant& v) { _commitValueEdit(key, v); },
            [this](const QString& key) { _editingKey = key; }, // an editor opened
            _tree);
        _tree->setItemDelegate(delegate);
        // The editor is closed (commit or cancel) → live polling may refresh the row
        // again, and a rebuild that waited for it runs. Covers modal-picker editors
        // too: they stay open across the dialog.
        connect(delegate, &QAbstractItemDelegate::closeEditor, this, [this] {
            _editingKey.clear();
            if (_viewDirty)
            {
                QMetaObject::invokeMethod(this, [this] { _rebuildView(); }, Qt::QueuedConnection);
            }
        });
        layout->addWidget(_tree, 1);

        // "N lines not found" under the list, with the lines in the tooltip.
        _footer = new QLabel(this);
        _footer->setObjectName(QStringLiteral("pinListFooter"));
        _footer->setStyleSheet(QStringLiteral("padding: 1px 4px;"));
        _footer->setTextInteractionFlags(Qt::NoTextInteraction);
        _footer->hide();
        layout->addWidget(_footer);

        connect(_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
            // Only value cells are editable. The delegate decides whether a usable
            // editor can be built and, if so, arms the live-refresh pause — so a leaf
            // is editable the moment it's pinned, not only once a value has arrived.
            if (item && column > 0 && !item->data(column, PinKeyRole).toString().isEmpty())
            {
                _tree->editItem(item, column);
            }
        });
        connect(_tree, &QTreeWidget::customContextMenuRequested, this, &PinnedPropertiesWidget::_onContextMenu);
        connect(_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* it) {
            if (!_updating)
            {
                _collapsed.insert(it->data(0, PinGroupRole).toString());
            }
        });
        connect(_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* it) {
            if (!_updating)
            {
                _collapsed.remove(it->data(0, PinGroupRole).toString());
            }
        });
        // The Property column keeps its share of the width when the dock is resized;
        // dragging the divider sets a new share (saved).
        _tree->installEventFilter(this);
        connect(_tree->header(), &QHeaderView::sectionResized, this, [this](int logical, int, int size) {
            const int w = _tree->viewport()->width();
            if (_settingColumns || _updating || logical != 0 || w <= 0)
            {
                return;
            }
            _split[_mode == ViewMode::SideBySide ? 1 : 0] = std::clamp(double(size) / w, 0.1, 0.9);
            _scheduleSave();
        });
        connect(_filter, &QLineEdit::textChanged, this, [this] { _applyFilter(); });
        connect(_viewCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            setViewMode(i == 1 ? ViewMode::SideBySide : ViewMode::ByEntity);
        });
    }

    bool PinnedPropertiesWidget::eventFilter(QObject* watched, QEvent* event)
    {
        if (watched == _tree && event->type() == QEvent::Resize)
        {
            QMetaObject::invokeMethod(this, [this] { _applyColumnSplit(); }, Qt::QueuedConnection);
        }
        return QWidget::eventFilter(watched, event);
    }

    void PinnedPropertiesWidget::setTitleVisible(bool visible)
    {
        _title->setVisible(visible);
    }

    void PinnedPropertiesWidget::setToolbarVisible(bool visible)
    {
        _toolbar->setVisible(visible);
    }

    void PinnedPropertiesWidget::setMirror(EcsMirror* mirror)
    {
        setChannel(mirror ? mirror->channel() : nullptr);
    }

    void PinnedPropertiesWidget::setChannel(std::shared_ptr<MirrorChannel> channel)
    {
        _channel = std::move(channel);
        // Targets belong to the producer they came from: the new one sends its own.
        _autoTargets.clear();
        _orphanValues.clear();
        _pushPins();
        _pushRules();
        _syncRows();
        _updateFooter();
        if (_channel)
        {
            _timer->start();
        }
        else
        {
            _timer->stop();
        }
    }

    QString PinnedPropertiesWidget::_key(const MirrorChannel::PinKey& k)
    {
        return QStringLiteral("%1|%2|%3").arg(k.entity).arg(k.component, k.path);
    }

    // ── Pins ─────────────────────────────────────────────────────────────────────

    QVector<MirrorChannel::PinKey> PinnedPropertiesWidget::pins() const
    {
        QVector<MirrorChannel::PinKey> out;
        out.reserve(_manual.size());
        for (const ManualPin& m : _manual)
        {
            out.append(m.key);
        }
        return out;
    }

    bool PinnedPropertiesWidget::isPinned(qulonglong entity, const QString& component, const QString& path) const
    {
        return _rows.contains(_key({ entity, component, path, 0 }));
    }

    QSet<QString> PinnedPropertiesWidget::pinnedPaths(qulonglong entity, const QString& component) const
    {
        QSet<QString> out;
        for (const Row& r : _rows)
        {
            if (r.key.entity == entity && r.key.component == component)
            {
                out.insert(r.key.path);
            }
        }
        return out;
    }

    void PinnedPropertiesWidget::pin(qulonglong entity, const QString& entityLabel, const QString& component,
                                     const QString& path, qulonglong rawId)
    {
        if (entity == 0 || component.isEmpty() || path.isEmpty())
        {
            return;
        }
        for (const ManualPin& m : _manual)
        {
            if (m.key == MirrorChannel::PinKey { entity, component, path, 0 })
            {
                return;
            }
        }
        _manual.append({ { entity, component, path, rawId }, entityLabel });
        _pushPins();
        _syncRows();
    }

    void PinnedPropertiesWidget::unpin(qulonglong entity, const QString& component, const QString& path)
    {
        const MirrorChannel::PinKey k { entity, component, path, 0 };
        for (int i = 0; i < _manual.size(); ++i)
        {
            if (_manual[i].key == k)
            {
                _manual.removeAt(i);
                _pushPins();
                _syncRows();
                return;
            }
        }
    }

    void PinnedPropertiesWidget::clearPins()
    {
        if (_manual.isEmpty())
        {
            return;
        }
        _manual.clear();
        _pushPins();
        _syncRows();
    }

    void PinnedPropertiesWidget::_pushPins()
    {
        if (_channel)
        {
            _channel->setPins(pins());
        }
    }

    // ── Pin list file ────────────────────────────────────────────────────────────

    PinnedPropertiesWidget::PinList PinnedPropertiesWidget::parsePinList(const QString& text)
    {
        PinList out;
        QString group;
        const QStringList lines = text.split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i)
        {
            QString line = lines[i];
            if (i == 0 && line.startsWith(QChar(0xFEFF)))
            {
                line.remove(0, 1); // a byte order mark (Notepad may write one)
            }
            const int hash = line.indexOf(QLatin1Char('#'));
            if (hash >= 0)
            {
                line.truncate(hash);
            }
            line = line.trimmed(); // also the '\r' of a CRLF file
            if (line.isEmpty())
            {
                continue;
            }
            if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
            {
                group = line.mid(1, line.size() - 2).trimmed();
                if (!group.isEmpty() && !out.groups.contains(group))
                {
                    out.groups.append(group);
                }
                continue;
            }
            PinListEntry e;
            e.line = i + 1;
            e.text = line;
            e.group = group;
            const int dot = line.indexOf(QLatin1Char('.'));
            if (dot > 0)
            {
                e.component = line.left(dot).trimmed();
                e.field = line.mid(dot + 1).trimmed();
            }
            e.valid = !e.component.isEmpty() && !e.field.isEmpty();
            out.entries.append(e);
        }
        return out;
    }

    void PinnedPropertiesWidget::setPinListFile(const QString& path)
    {
        const QString clean = path.isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(path));
        if (clean == _pinListPath)
        {
            return;
        }
        _pinListPath = clean;
        if (!_watcher->files().isEmpty())
        {
            _watcher->removePaths(_watcher->files());
        }
        if (!_watcher->directories().isEmpty())
        {
            _watcher->removePaths(_watcher->directories());
        }
        reloadPinList();
    }

    void PinnedPropertiesWidget::_watchPinListFile()
    {
        if (_pinListPath.isEmpty())
        {
            return;
        }
        // A file saved by replacing it (write a temp file, rename it over) drops
        // out of the watcher: add it again each time. The folder tells when the
        // file appears.
        const QFileInfo info(_pinListPath);
        if (info.exists() && !_watcher->files().contains(_pinListPath))
        {
            _watcher->addPath(_pinListPath);
        }
        const QString dir = info.absolutePath();
        if (QFileInfo(dir).isDir() && !_watcher->directories().contains(dir))
        {
            _watcher->addPath(dir);
        }
    }

    void PinnedPropertiesWidget::reloadPinList()
    {
        _reloadTimer->stop();
        _watchPinListFile();
        if (_pinListPath.isEmpty())
        {
            _setPinList({}, true);
            return;
        }
        QFile file(_pinListPath);
        if (!file.open(QIODevice::ReadOnly))
        {
            // Gone, or not there yet (or held by the editor mid-save): no rows from
            // it. The folder watch brings it back when it appears.
            _setPinList({}, false);
            return;
        }
        _setPinList(parsePinList(QString::fromUtf8(file.readAll())), true);
    }

    void PinnedPropertiesWidget::_setPinList(const PinList& list, bool fileOk)
    {
        const bool okChanged = fileOk != _pinListFileOk;
        _pinListFileOk = fileOk;
        if (list.entries == _pinList.entries && list.groups == _pinList.groups)
        {
            if (okChanged)
            {
                _updateFooter();
            }
            return; // saved without a change (or a folder event about another file)
        }
        _pinList = list;
        // One rule per distinct Component.field, in the order of its first line.
        const QVector<MirrorChannel::AutoPinRule> old = _rules;
        _rules.clear();
        _entryRule.clear();
        for (const PinListEntry& e : _pinList.entries)
        {
            int rule = -1;
            if (e.valid)
            {
                const MirrorChannel::AutoPinRule r { e.component, e.field, QString() };
                rule = _rules.indexOf(r);
                if (rule < 0)
                {
                    rule = _rules.size();
                    _rules.append(r);
                }
            }
            _entryRule.append(rule);
        }
        if (_rules != old)
        {
            // Show the change at once — the producer confirms it a pump later:
            // targets of a removed line go, the rest follow their line to its place.
            QVector<MirrorChannel::AutoPinTarget> kept;
            for (MirrorChannel::AutoPinTarget t : _autoTargets)
            {
                const int now = (t.rule >= 0 && t.rule < old.size()) ? _rules.indexOf(old[t.rule]) : -1;
                if (now >= 0)
                {
                    t.rule = now;
                    kept.append(t);
                }
            }
            _autoTargets = kept;
            _pushRules();
            _syncRows();
        }
        _updateFooter();
        emit pinListChanged();
    }

    void PinnedPropertiesWidget::_pushRules()
    {
        if (_channel)
        {
            _channel->setAutoPins(_rules);
            _targetsPending = true; // the "not found" lines wait for its answer
        }
    }

    QVector<PinnedPropertiesWidget::PinListEntry> PinnedPropertiesWidget::unmatchedPinListLines() const
    {
        QVector<PinListEntry> out;
        QVector<bool> found(_rules.size(), false);
        for (const MirrorChannel::AutoPinTarget& t : _autoTargets)
        {
            if (t.rule >= 0 && t.rule < found.size())
            {
                found[t.rule] = true;
            }
        }
        const bool resolved = _channel && !_targetsPending;
        for (int i = 0; i < _pinList.entries.size(); ++i)
        {
            const int rule = _entryRule.value(i, -1);
            if (rule < 0 || (resolved && !found[rule]))
            {
                out.append(_pinList.entries[i]);
            }
        }
        return out;
    }

    void PinnedPropertiesWidget::_updateFooter()
    {
        if (_pinListPath.isEmpty())
        {
            _footer->hide();
            return;
        }
        if (!_pinListFileOk)
        {
            _footer->setText(tr("Pin list file not found"));
            _footer->setToolTip(QDir::toNativeSeparators(_pinListPath));
            _footer->show();
            return;
        }
        const QVector<PinListEntry> missing = unmatchedPinListLines();
        if (missing.isEmpty())
        {
            _footer->hide();
            return;
        }
        _footer->setText(missing.size() == 1 ? tr("1 line not found") : tr("%1 lines not found").arg(missing.size()));
        QStringList tip { QDir::toNativeSeparators(_pinListPath) };
        for (const PinListEntry& e : missing)
        {
            tip << (e.valid ? tr("Line %1: %2").arg(e.line).arg(e.text)
                            : tr("Line %1: %2  (not Component.field)").arg(e.line).arg(e.text));
        }
        _footer->setToolTip(tip.join(QLatin1Char('\n')));
        _footer->show();
    }

    bool PinnedPropertiesWidget::isFromPinList(qulonglong entity, const QString& component, const QString& path) const
    {
        const auto it = _rows.constFind(_key({ entity, component, path, 0 }));
        return it != _rows.constEnd() && it->rule >= 0;
    }

    QSet<QString> PinnedPropertiesWidget::pinListPaths(qulonglong entity, const QString& component) const
    {
        QSet<QString> out;
        for (const Row& r : _rows)
        {
            if (r.rule >= 0 && r.key.entity == entity && r.key.component == component)
            {
                out.insert(r.key.path);
            }
        }
        return out;
    }

    // ── Rows ─────────────────────────────────────────────────────────────────────

    void PinnedPropertiesWidget::_initRow(Row& row) const
    {
        TypeUseScope scope; // resolve and read with no release in between
        const QString& component = row.key.component;
        // Display the leaf component name; the full scoped name stays in the key.
        // A pair's key is "Rel (Target)": both shortened, never cut inside them.
        const int open = component.endsWith(QLatin1Char(')')) ? component.indexOf(QStringLiteral(" (")) : -1;
        row.compLabel = open > 0 ? scopedLeaf(component.left(open)) + QStringLiteral(" (")
                + scopedLeaf(component.mid(open + 2, component.size() - open - 3)) + QLatin1Char(')')
                                 : scopedLeaf(component);
        // A named element by its name: "stats.{armor}.value" shows "stats.armor".
        const rttr::type root = row.key.rawId != 0 ? rttr::type::get<void>() : TypeBridge::resolveByName(component.toUtf8().constData());
        row.field = root.is_valid() ? displayPath(root, row.key.path) : row.key.path;
        // Same rule as the property grid (rpe::readOnlyReason): a getter-only
        // property, one marked read-only, or a locked type stays non-editable here
        // too — otherwise the watch list would be the back door around it.
        row.readOnly = row.key.rawId != 0 ? QString() : readOnlyReason(root, row.key.path);
        row.text = placeholderText(); // until the first value lands
        // A whole array / struct (when its declared type says so now; else the
        // first value will).
        const rttr::type dt = pinDeclaredType(row.key);
        if (dt.is_valid() && TypeRenderer::isExpandable(dt))
        {
            _markWhole(row, dt);
        }
    }

    void PinnedPropertiesWidget::_markWhole(Row& row, rttr::type type) const
    {
        // Shown as a one-line summary of its content, never edited here (a field of
        // it can be pinned on its own for that).
        row.whole = true;
        if (row.readOnly.isEmpty())
        {
            const bool container = TypeRenderer::isSequential(type) || TypeRenderer::isAssociative(type);
            row.readOnly = container ? tr("The whole array \u2014 pin one of its elements to edit it")
                                     : tr("The whole struct \u2014 pin one of its fields to edit it");
        }
    }

    void PinnedPropertiesWidget::_syncRows()
    {
        QHash<QString, Row> next;
        // Pins added by hand.
        for (int i = 0; i < _manual.size(); ++i)
        {
            const QString k = _key(_manual[i].key);
            Row r = _rows.value(k);
            if (!_rows.contains(k))
            {
                r.key = _manual[i].key;
                _initRow(r);
            }
            r.entityLabel = _manual[i].label;
            r.manualOrder = i;
            r.rule = -1;
            next.insert(k, r);
        }
        // Auto-pin targets (a field pinned both ways shows once, as the rule's).
        for (const MirrorChannel::AutoPinTarget& t : _autoTargets)
        {
            const QString k = _key(t.key);
            auto it = next.find(k);
            if (it == next.end())
            {
                Row r = _rows.value(k);
                if (!_rows.contains(k))
                {
                    r.key = t.key;
                    _initRow(r);
                }
                r.manualOrder = -1;
                it = next.insert(k, r);
            }
            it->entityLabel = t.entityLabel;
            it->rule = t.rule;
        }

        bool changed = next.size() != _rows.size();
        for (auto it = next.cbegin(); !changed && it != next.cend(); ++it)
        {
            const auto old = _rows.constFind(it.key());
            changed = old == _rows.constEnd() || old->rule != it->rule || old->manualOrder != it->manualOrder
                || old->entityLabel != it->entityLabel;
        }
        {
            TypeUseScope scope;
            for (auto it = _lastValues.begin(); it != _lastValues.end();)
            {
                it = next.contains(it.key()) ? std::next(it) : _lastValues.erase(it);
            }
        }
        const bool setChanged = [&] {
            if (next.size() != _rows.size())
                return true;
            for (auto it = next.cbegin(); it != next.cend(); ++it)
                if (!_rows.contains(it.key()))
                    return true;
            return false;
        }();
        _rows = next;
        if (changed)
        {
            _rebuildView();
        }
        // Values that arrived before their row.
        if (!_orphanValues.isEmpty())
        {
            TypeUseScope scope;
            const auto orphans = _orphanValues;
            _orphanValues.clear();
            for (auto it = orphans.cbegin(); it != orphans.cend(); ++it)
            {
                auto row = _rows.find(it.key());
                if (row == _rows.end())
                {
                    continue;
                }
                const MirrorChannel::PinValue& u = it.value();
                row->missing = u.missing;
                if (!u.missing)
                {
                    if (!row->whole && TypeRenderer::isExpandable(u.value.get_type()))
                    {
                        _markWhole(*row, u.value.get_type());
                    }
                    row->text = !u.text.isEmpty() ? u.text
                                                  : (row->whole ? TypeRenderer::summaryString(u.value) : TypeRenderer::toDisplayString(u.value));
                    _lastValues.insert(it.key(), u.value);
                }
                else
                {
                    row->text = QStringLiteral("\u2014");
                    _lastValues.remove(it.key());
                }
                _showRowValue(*row);
            }
        }
        if (setChanged || changed)
        {
            emit pinsChanged();
        }
    }

    const PinnedPropertiesWidget::Row* PinnedPropertiesWidget::_rowAt(QTreeWidgetItem* item, int column) const
    {
        if (!item)
        {
            return nullptr;
        }
        const auto it = _rows.constFind(item->data(column, PinKeyRole).toString());
        return it == _rows.constEnd() ? nullptr : &it.value();
    }

    void PinnedPropertiesWidget::_showRowValue(const Row& row)
    {
        const QString k = _key(row.key);
        const auto cell = _cells.constFind(k);
        if (cell == _cells.constEnd() || k == _editingKey)
        {
            return;
        }
        QTreeWidgetItem* item = cell->first;
        const int col = cell->second;
        const bool was = _updating;
        _updating = true;
        item->setText(col, row.text);
        QString tip = row.readOnly;
        if (row.missing)
        {
            tip = tr("Not there right now \u2014 an index past the end, or a key that's gone. "
                     "It shows again when it's back.");
        }
        item->setToolTip(col, tip);
        // Editability is decided per cell by the delegate; the item flag mirrors it
        // (side by side: it only has to allow it for at least one cell).
        Qt::ItemFlags f = item->flags();
        if (row.readOnly.isEmpty())
        {
            f |= Qt::ItemIsEditable;
        }
        else if (_mode == ViewMode::ByEntity)
        {
            f &= ~Qt::ItemIsEditable;
        }
        item->setFlags(f);
        _updating = was;
    }

    // ── View ─────────────────────────────────────────────────────────────────────

    void PinnedPropertiesWidget::setViewMode(ViewMode mode)
    {
        if (_viewCombo->currentIndex() != (mode == ViewMode::SideBySide ? 1 : 0))
        {
            const QSignalBlocker block(_viewCombo);
            _viewCombo->setCurrentIndex(mode == ViewMode::SideBySide ? 1 : 0);
        }
        if (mode == _mode)
        {
            return;
        }
        _mode = mode;
        _rebuildView();
        _scheduleSave();
    }

    void PinnedPropertiesWidget::_rebuildView()
    {
        if (!_editingKey.isEmpty())
        {
            _viewDirty = true; // would destroy the open editor — after it closes
            return;
        }
        _viewDirty = false;
        TypeUseScope scope;
        const int scroll = _tree->verticalScrollBar()->value();
        _updating = true;
        _tree->clear();
        _cells.clear();

        // Order: a rule's rows by the rule's place in the list; hand-made pins after
        // them, in the order they were pinned. A component group sits where its
        // first row would; entities by name.
        const auto sortKey = [](const Row& r) { return r.rule >= 0 ? r.rule : 1000000 + r.manualOrder; };
        std::map<QPair<QString, qulonglong>, QVector<const Row*>, bool (*)(const QPair<QString, qulonglong>&, const QPair<QString, qulonglong>&)>
            byEntity(entityLess);
        for (const Row& r : _rows)
        {
            byEntity[{ r.entityLabel, r.key.entity }].append(&r);
        }
        // Rows of one entity → component groups in order, each with its rows in order.
        using Group = QPair<QString, QVector<const Row*>>; // component key, rows
        const auto groupRows = [&](QVector<const Row*> rows) {
            std::stable_sort(rows.begin(), rows.end(), [&](const Row* a, const Row* b) {
                return sortKey(*a) != sortKey(*b) ? sortKey(*a) < sortKey(*b) : a->key.path < b->key.path;
            });
            QVector<Group> groups;
            for (const Row* r : rows)
            {
                auto g = std::find_if(groups.begin(), groups.end(), [&](const Group& x) { return x.first == r->key.component; });
                if (g == groups.end())
                {
                    groups.append({ r->key.component, { r } });
                }
                else
                {
                    g->second.append(r);
                }
            }
            return groups;
        };
        const auto makeGroup = [&](QTreeWidgetItem* parent, int kind, const QString& text, const QString& tip,
                                   const QString& groupKey, const QString& note) {
            auto* it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(_tree);
            it->setText(0, text);
            it->setToolTip(0, tip);
            it->setData(0, PinKindRole, kind);
            it->setData(0, PinGroupRole, groupKey);
            it->setData(0, Qt::UserRole + 60, note);
            it->setFlags(Qt::ItemIsEnabled);
            it->setFirstColumnSpanned(true);
            return it;
        };
        // A row from the pin list file says where in the file it comes from.
        const auto ruleNote = [&](int rule) {
            const int i = rule >= 0 ? _entryRule.indexOf(rule) : -1;
            return i >= 0 ? QStringLiteral("\n") + tr("From the pin list file, line %1").arg(_pinList.entries[i].line) : QString();
        };
        const auto makeField = [&](QTreeWidgetItem* parent, const Row& r) {
            auto* it = new QTreeWidgetItem(parent);
            it->setText(0, r.field);
            it->setToolTip(0, QStringLiteral("#%1  %2.%3").arg(r.key.entity).arg(r.key.component, r.key.path) + ruleNote(r.rule));
            it->setData(0, PinKindRole, FieldRow);
            it->setData(0, PinRuleRole, r.rule >= 0);
            it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            return it;
        };
        const auto placeValue = [&](QTreeWidgetItem* it, int col, const Row& r) {
            const QString k = _key(r.key);
            it->setData(col, PinKeyRole, k);
            _cells.insert(k, { it, col });
            _showRowValue(r);
        };

        if (_mode == ViewMode::ByEntity)
        {
            _tree->setColumnCount(2);
            _tree->setHeaderLabels({ tr("Property"), tr("Value") });
            for (auto e = byEntity.cbegin(); e != byEntity.cend(); ++e)
            {
                const QString label = e->first.first;
                auto* eItem = makeGroup(nullptr, EntityGroup, label, QStringLiteral("%1  #%2").arg(label).arg(e->first.second),
                                        QStringLiteral("e|") + label, QStringLiteral("#%1").arg(e->first.second));
                for (const Group& g : groupRows(e->second))
                {
                    auto* cItem = makeGroup(eItem, ComponentGroup, g.second.first()->compLabel, g.first,
                                            QStringLiteral("c|%1|%2").arg(label, g.first), QString());
                    for (const Row* r : g.second)
                    {
                        placeValue(makeField(cItem, *r), 1, *r);
                    }
                }
            }
        }
        else
        {
            // One value column per entity; one row per (component, field).
            QVector<QPair<QString, qulonglong>> entities;
            QVector<const Row*> all;
            for (auto e = byEntity.cbegin(); e != byEntity.cend(); ++e)
            {
                entities.append(e->first);
                all += e->second;
            }
            QStringList headers { tr("Property") };
            for (const auto& e : entities)
            {
                headers << e.first;
            }
            _tree->setColumnCount(headers.size());
            _tree->setHeaderLabels(headers);
            for (int i = 0; i < entities.size(); ++i)
            {
                _tree->headerItem()->setToolTip(i + 1, QStringLiteral("%1  #%2").arg(entities[i].first).arg(entities[i].second));
            }
            // Distinct (component, path) in order; the first row seen names it.
            for (const Group& g : groupRows(all))
            {
                auto* cItem = makeGroup(nullptr, ComponentGroup, g.second.first()->compLabel, g.first,
                                        QStringLiteral("c||") + g.first, QString());
                QVector<QString> paths;
                for (const Row* r : g.second)
                {
                    if (!paths.contains(r->key.path))
                    {
                        paths.append(r->key.path);
                    }
                }
                for (const QString& path : paths)
                {
                    const Row* first = *std::find_if(g.second.cbegin(), g.second.cend(), [&](const Row* r) { return r->key.path == path; });
                    QTreeWidgetItem* fItem = makeField(cItem, *first);
                    fItem->setToolTip(0, QStringLiteral("%1.%2").arg(g.first, path) + ruleNote(first->rule));
                    bool anyRule = false;
                    for (int i = 0; i < entities.size(); ++i)
                    {
                        const auto r = _rows.constFind(_key({ entities[i].second, g.first, path, 0 }));
                        if (r != _rows.constEnd())
                        {
                            placeValue(fItem, i + 1, *r);
                            anyRule = anyRule || r->rule >= 0;
                        }
                    }
                    fItem->setData(0, PinRuleRole, anyRule);
                }
            }
        }

        // Groups open unless the user closed them.
        std::function<void(QTreeWidgetItem*)> expand = [&](QTreeWidgetItem* it) {
            if (it->data(0, PinKindRole).toInt() != FieldRow)
            {
                it->setExpanded(!_collapsed.contains(it->data(0, PinGroupRole).toString()));
            }
            for (int i = 0; i < it->childCount(); ++i)
            {
                expand(it->child(i));
            }
        };
        for (int i = 0; i < _tree->topLevelItemCount(); ++i)
        {
            expand(_tree->topLevelItem(i));
        }
        _updating = false;
        _applyFilter();
        _applyColumnSplit();
        _tree->verticalScrollBar()->setValue(scroll);
    }

    void PinnedPropertiesWidget::_applyFilter()
    {
        const QString text = _filter->text().trimmed();
        // A field shows when its name, component or entity contains the text (a
        // group's match shows everything in it); a group when anything in it shows.
        std::function<bool(QTreeWidgetItem*, bool)> apply = [&](QTreeWidgetItem* it, bool inherited) {
            const bool self = text.isEmpty() || it->text(0).contains(text, Qt::CaseInsensitive)
                || it->toolTip(0).section(QLatin1Char('\n'), 0, 0).contains(text, Qt::CaseInsensitive);
            bool show = inherited || self;
            if (it->childCount() > 0)
            {
                const bool pass = inherited || (self && !text.isEmpty());
                bool any = false;
                for (int i = 0; i < it->childCount(); ++i)
                {
                    any = apply(it->child(i), pass) || any;
                }
                show = any;
            }
            it->setHidden(!show);
            return show;
        };
        for (int i = 0; i < _tree->topLevelItemCount(); ++i)
        {
            apply(_tree->topLevelItem(i), false);
        }
    }

    void PinnedPropertiesWidget::_applyColumnSplit()
    {
        const int w = _tree->viewport()->width();
        if (w <= 0)
        {
            return;
        }
        const int cols = _tree->columnCount();
        const double share = _split[_mode == ViewMode::SideBySide ? 1 : 0];
        const int minProp = 80;
        const int minValue = 60;
        const int prop = std::max(minProp, std::min(int(share * w + 0.5), w - minValue * (cols - 1)));
        _settingColumns = true;
        _tree->header()->resizeSection(0, prop);
        if (cols > 2)
        {
            const int each = std::max(minValue, (w - prop) / (cols - 1));
            for (int c = 1; c < cols - 1; ++c)
            {
                _tree->header()->resizeSection(c, each);
            }
        }
        _settingColumns = false;
    }

    // ── Live values ──────────────────────────────────────────────────────────────

    void PinnedPropertiesWidget::pollNow()
    {
        TypeUseScope scope; // the polled values may come from a plugin's properties
        if (!_channel)
        {
            return;
        }
        // Drop hand-made pins whose target no longer exists — the entity was
        // destroyed or the component removed from it. (Auto-pin targets go by
        // themselves: the rules stop resolving to them.)
        for (const auto& k : _channel->pollDeadPins())
        {
            unpin(k.entity, k.component, k.path);
        }
        QVector<MirrorChannel::AutoPinTarget> targets;
        if (_channel->pollAutoPinTargets(targets))
        {
            _autoTargets = targets;
            _targetsPending = false;
            _syncRows();
            _updateFooter();
        }
        const auto updates = _channel->pollPinValues();
        for (const auto& u : updates)
        {
            const QString k = _key(u.key);
            auto row = _rows.find(k);
            if (row == _rows.end())
            {
                _orphanValues.insert(k, u); // its row comes with the next targets
                continue;
            }
            // Never refresh the row with an editor open: overwriting the cell would
            // commit/close (and delete) the editor mid-edit — losing a value being
            // picked from a modal file/color dialog.
            if (k == _editingKey)
            {
                continue;
            }
            if (u.missing)
            {
                // The path doesn't resolve now (the array got shorter, the key went):
                // no stale value, no editor, until it's back.
                row->missing = true;
                row->text = QStringLiteral("\u2014");
                _lastValues.remove(k);
                _showRowValue(*row);
                continue;
            }
            row->missing = false;
            if (!row->whole && TypeRenderer::isExpandable(u.value.get_type()))
            {
                _markWhole(*row, u.value.get_type());
            }
            // The text made on the simulation thread when it came with one: a
            // string_view in the copy points into that thread's memory.
            row->text = !u.text.isEmpty() ? u.text
                                          : (row->whole ? TypeRenderer::summaryString(u.value) : TypeRenderer::toDisplayString(u.value));
            _lastValues.insert(k, u.value); // under pollNow's read section
            _showRowValue(*row);
        }
        // Bound the orphans: a value whose row never came (a stale target).
        if (_orphanValues.size() > 4096)
        {
            _orphanValues.clear();
        }
    }

    void PinnedPropertiesWidget::_commitValueEdit(const QString& key, const rttr::variant& v)
    {
        auto row = _rows.find(key);
        if (row == _rows.end() || !_channel)
        {
            return;
        }
        // Echo the committed value immediately, then queue it to the sim thread
        // exactly like the property grid. The next mirror poll re-confirms it.
        {
            TypeUseScope scope; // the display value is the property's own type (an enum)
            row->text = TypeRenderer::toDisplayString(bridge::coerce(v, pinLeafType(&row.value(), key, _lastValues)));
        }
        const QString editing = _editingKey;
        _editingKey.clear(); // so the echo shows
        _showRowValue(*row);
        _editingKey = editing;
        _channel->queuePinEdit(row->key, v);
    }

    // ── Context menu ─────────────────────────────────────────────────────────────

    void PinnedPropertiesWidget::_onContextMenu(const QPoint& pos)
    {
        QTreeWidgetItem* item = _tree->itemAt(pos);
        const int column = _tree->columnAt(pos.x());
        // The row a click addresses: the clicked value cell, else the field's first.
        const Row* row = nullptr;
        if (item && item->data(0, PinKindRole).toInt() == FieldRow)
        {
            row = column > 0 ? _rowAt(item, column) : nullptr;
            for (int c = 1; !row && c < _tree->columnCount(); ++c)
            {
                row = _rowAt(item, c);
            }
        }
        QMenu menu(this);
        if (row)
        {
            const Row r = *row; // the menu may change _rows
            connect(menu.addAction(tr("Copy value")), &QAction::triggered, this, [r] { QApplication::clipboard()->setText(r.text); });
            // A row from the pin list file goes away by deleting its line there.
            if (r.rule < 0)
            {
                menu.addSeparator();
                connect(menu.addAction(tr("Unpin")), &QAction::triggered, this, [this, r] {
                    unpin(r.key.entity, r.key.component, r.key.path);
                });
            }
        }
        if (!_manual.isEmpty())
        {
            menu.addSeparator();
            connect(menu.addAction(tr("Unpin all (the pin list file's rows stay)")), &QAction::triggered, this,
                    &PinnedPropertiesWidget::clearPins);
        }
        if (menu.isEmpty())
        {
            return;
        }
        menu.exec(_tree->viewport()->mapToGlobal(pos));
    }

    // ── Persistence ──────────────────────────────────────────────────────────────

    void PinnedPropertiesWidget::setSettingsGroup(const QString& group)
    {
        _settingsGroup = group;
        if (!group.isEmpty())
        {
            _resolveSettingsStore();
            _loadSettings();
        }
    }

    void PinnedPropertiesWidget::setSettingsFile(const QString& path, QSettings::Format format)
    {
        _settingsFile = path;
        _settingsFormat = format;
        if (!_settingsGroup.isEmpty())
        {
            _resolveSettingsStore();
            _loadSettings();
        }
    }

    void PinnedPropertiesWidget::_resolveSettingsStore()
    {
        // Decided once per load, so a load and the saves after it use the same
        // store even if the application names change in between.
        _saveWarned = false;
        if (!_settingsFile.isEmpty())
        {
            _resolvedFile = _settingsFile;
            return;
        }
        if (!QCoreApplication::organizationName().isEmpty())
        {
            _resolvedFile.clear(); // the application's default QSettings
            return;
        }
        // Without an organization name the default QSettings can't keep anything
        // (Windows: no registry key at all; elsewhere it reports AccessError). Use
        // an INI file of our own in the user's config folder instead.
        QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (dir.isEmpty())
        {
            dir = QCoreApplication::applicationDirPath();
        }
        // (QSettings creates the folder on the first save — nothing is made here.)
        _resolvedFile = QDir(dir).filePath(QStringLiteral("rpe-pinned-properties.ini"));
    }

    std::unique_ptr<QSettings> PinnedPropertiesWidget::_openSettings() const
    {
        if (_resolvedFile.isEmpty())
        {
            return std::make_unique<QSettings>();
        }
        const QSettings::Format format = _resolvedFile == _settingsFile ? _settingsFormat : QSettings::IniFormat;
        return std::make_unique<QSettings>(_resolvedFile, format);
    }

    QString PinnedPropertiesWidget::settingsLocation() const
    {
        if (_settingsGroup.isEmpty())
        {
            return QString();
        }
        return _openSettings()->fileName();
    }

    void PinnedPropertiesWidget::_scheduleSave()
    {
        if (!_settingsGroup.isEmpty())
        {
            _saveTimer->start();
        }
    }

    QByteArray PinnedPropertiesWidget::saveState() const
    {
        QJsonObject o;
        o.insert(QStringLiteral("viewMode"), viewModeName(_mode));
        o.insert(QStringLiteral("propertyColumn"), _split[0]);
        o.insert(QStringLiteral("propertyColumnSideBySide"), _split[1]);
        return QJsonDocument(o).toJson(QJsonDocument::Compact);
    }

    bool PinnedPropertiesWidget::restoreState(const QByteArray& state)
    {
        return _applyState(state);
    }

    bool PinnedPropertiesWidget::_applyState(const QByteArray& state)
    {
        QJsonParseError err {};
        const QJsonDocument doc = QJsonDocument::fromJson(state, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject())
        {
            return false;
        }
        const QJsonObject o = doc.object();
        _split[0] = std::clamp(o.value(QStringLiteral("propertyColumn")).toDouble(_split[0]), 0.1, 0.9);
        _split[1] = std::clamp(o.value(QStringLiteral("propertyColumnSideBySide")).toDouble(_split[1]), 0.1, 0.9);
        const QString mode = o.value(QStringLiteral("viewMode")).toString();
        if (!mode.isEmpty())
        {
            const ViewMode m = mode == QLatin1String("sideBySide") ? ViewMode::SideBySide : ViewMode::ByEntity;
            const QSignalBlocker block(_viewCombo);
            _viewCombo->setCurrentIndex(m == ViewMode::SideBySide ? 1 : 0);
            _mode = m;
        }
        _rebuildView();
        return true;
    }

    void PinnedPropertiesWidget::_loadSettings()
    {
        if (_settingsGroup.isEmpty())
        {
            return;
        }
        const std::unique_ptr<QSettings> store = _openSettings();
        QSettings& s = *store;
        s.beginGroup(_settingsGroup);
        _split[0] = std::clamp(s.value(QStringLiteral("propertyColumn"), _split[0]).toDouble(), 0.1, 0.9);
        _split[1] = std::clamp(s.value(QStringLiteral("propertyColumnSideBySide"), _split[1]).toDouble(), 0.1, 0.9);
        const QString mode = s.value(QStringLiteral("viewMode")).toString();
        if (!mode.isEmpty())
        {
            const ViewMode m = mode == QLatin1String("sideBySide") ? ViewMode::SideBySide : ViewMode::ByEntity;
            const QSignalBlocker block(_viewCombo);
            _viewCombo->setCurrentIndex(m == ViewMode::SideBySide ? 1 : 0);
            _mode = m;
        }
        s.endGroup();
        _rebuildView();
    }

    void PinnedPropertiesWidget::_saveSettings() const
    {
        _saveTimer->stop();
        if (_settingsGroup.isEmpty())
        {
            return;
        }
        const std::unique_ptr<QSettings> store = _openSettings();
        QSettings& s = *store;
        s.beginGroup(_settingsGroup);
        s.setValue(QStringLiteral("viewMode"), viewModeName(_mode));
        s.setValue(QStringLiteral("propertyColumn"), _split[0]);
        s.setValue(QStringLiteral("propertyColumnSideBySide"), _split[1]);
        s.endGroup();
        s.sync();
        if (s.status() != QSettings::NoError && !_saveWarned)
        {
            _saveWarned = true;
            qWarning("PinnedPropertiesWidget: could not save its settings to %s (QSettings status %d)",
                     qPrintable(s.fileName()), static_cast<int>(s.status()));
        }
    }

} // namespace rpe
