#include "rpe/ecs/ComponentListWidget.h"

#include "PickerKeys.h"
#include "rpe/ecs/RowActions.h"
#include "rpe/core/TypeRelease.h"
#include "rpe/gui/PropertyDelegate.h" // paintItemReservingRight, selectedTextColor
#include "rpe/core/TypeBridge.h"
#include "rpe/ecs/ComponentScan.h"

#include <QAction>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QMouseEvent>
#include <QApplication>
#include <QPainter>
#include <QSignalBlocker>
#include <QPixmap>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

// rpe_gui is a STATIC library; its embedded .qrc is only auto-registered if some
// referenced symbol pulls in the resource object. Force it once at startup.
static const bool g_rpeResourcesInited = [] {
    Q_INIT_RESOURCE(rpe_resources);
    return true;
}();

namespace rpe
{

    namespace
    {
        // Cached icons (loaded from the embedded Qt resource — :/rpe/icons/*.png).
        const QPixmap& removePixmap()
        {
            static const QPixmap pm(QStringLiteral(":/rpe/icons/remove.png"));
            return pm;
        }
        // The trash in one colour, for a SELECTED row: its red is hard to see on the
        // accent colour.
        const QPixmap& removePixmap(const QColor& c)
        {
            static QPixmap pm;
            static QRgb made = 0;
            if (pm.isNull() || made != c.rgba())
            {
                pm = removePixmap();
                QPainter p(&pm);
                p.setCompositionMode(QPainter::CompositionMode_SourceIn);
                p.fillRect(pm.rect(), c);
                made = c.rgba();
            }
            return pm;
        }
        const QPixmap& confirmPixmap()
        {
            static const QPixmap pm(QStringLiteral(":/rpe/icons/confirm.png"));
            return pm;
        }

        // Scope segments of a component path, for either separator:
        // "plugins.output.hud.Speed" / "plugins::output::hud::Speed" →
        // [plugins, output, hud, Speed]. flecs escapes a literal dot inside a name
        // as "\." — that is part of the segment, not a split point.
        QStringList scopeSegments(const QString& path)
        {
            QStringList out;
            QString cur;
            int depth = 0; // inside template arguments "<…>" nothing splits
            for (int i = 0; i < path.size(); ++i)
            {
                const QChar c = path.at(i);
                if (c == QLatin1Char('<') || c == QLatin1Char('>'))
                {
                    depth += c == QLatin1Char('<') ? 1 : -1;
                    cur += c;
                }
                else if (depth > 0)
                {
                    cur += c;
                }
                else if (c == QLatin1Char('\\') && i + 1 < path.size() && path.at(i + 1) == QLatin1Char('.'))
                {
                    cur += QLatin1Char('.');
                    ++i;
                }
                else if (c == QLatin1Char('.'))
                {
                    out << cur;
                    cur.clear();
                }
                else if (c == QLatin1Char(':') && i + 1 < path.size() && path.at(i + 1) == QLatin1Char(':'))
                {
                    out << cur;
                    cur.clear();
                    ++i;
                }
                else
                {
                    cur += c;
                }
            }
            out << cur;
            out.removeAll(QString()); // a leading "::" (root) yields an empty segment
            return out;
        }

        // Leaf (unscoped) name for display, from a full path "game.Transform" /
        // "game::Transform" → "Transform".
        QString componentLeaf(const QString& path)
        {
            return scopedLeaf(path); // template-aware: never cuts inside "<…>"
        }

        // Item-data roles shared by the list rows. UserRole keeps its historical
        // meaning (full path in mirror mode / int index in direct mode).
        enum CompItemRole
        {
            CompKindRole = Qt::UserRole + 1,  // int (MirrorChannel::RowKind)
            CompRawIdRole = Qt::UserRole + 2, // qulonglong flecs id
            CompKeyRole = Qt::UserRole + 3,   // QString selection key, same in both modes
                                              // (path, or "Rel (Target)" for a pair)
        };

        // Row display text: data/tag rows show the leaf name; pairs "Rel \u2192 Target".
        QString rowDisplay(const MirrorChannel::ComponentRow& r)
        {
            if (r.kind == MirrorChannel::RowKind::Pair || r.kind == MirrorChannel::RowKind::PairData)
            {
                return componentLeaf(r.name) + QStringLiteral(" \u2192 ") + componentLeaf(r.pairTarget);
            }
            return componentLeaf(r.name);
        }

        // Sort: data first, then tags, then pairs; each group alphabetically by the
        // displayed leaf, full name (then pair target) as deterministic tiebreaks.
        // Visual order: data, data-carrying pairs, tags, dataless pairs.
        int rowRank(MirrorChannel::RowKind k)
        {
            switch (k)
            {
            case MirrorChannel::RowKind::Data: return 0;
            case MirrorChannel::RowKind::PairData: return 1;
            case MirrorChannel::RowKind::Tag: return 2;
            case MirrorChannel::RowKind::Pair: return 3;
            }
            return 4;
        }

        bool rowLess(const MirrorChannel::ComponentRow& a, const MirrorChannel::ComponentRow& b)
        {
            if (a.kind != b.kind)
            {
                return rowRank(a.kind) < rowRank(b.kind);
            }
            const int l = componentLeaf(a.name).compare(componentLeaf(b.name), Qt::CaseInsensitive);
            if (l != 0)
            {
                return l < 0;
            }
            const int f = a.name.compare(b.name, Qt::CaseInsensitive);
            if (f != 0)
            {
                return f < 0;
            }
            return a.pairTarget.compare(b.pairTarget, Qt::CaseInsensitive) < 0;
        }

        // Per-row remove affordance with a two-step confirm. A row's trailing icon
        // is normally the trash (remove.png). Clicking it once "arms" that row: the
        // icon becomes a warning-coloured button (confirm.png). Clicking again
        // removes. Selecting another row, clicking elsewhere, or focus loss reverts
        // the armed row (handled by the owning widget clearing `confirmKey`).
        // Plain delegate (no Q_OBJECT) — the widget supplies callbacks.
        class RemoveButtonDelegate : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;

            bool enabled = false;
            // Search matches per component key (setMatchCounts): a count pill on
            // matching rows, the others dimmed. Off while no search is active.
            QHash<QString, int> matchCounts;
            bool matchActive = false;
            // The row armed for delete, by its key (the full path): two components
            // that share the shown leaf name must not confirm for each other.
            QString confirmKey;
            QListWidget* list = nullptr;
            std::function<void(const QString&, int kind, qulonglong rawId)> onRemove;

            static QRect glyphRect(const QStyleOptionViewItem& opt)
            {
                const int s = opt.rect.height();
                return QRect(opt.rect.right() - s, opt.rect.top(), s, s);
            }
            void repaint() const
            {
                if (list)
                    list->viewport()->update();
            }
            void clearConfirm()
            {
                if (!confirmKey.isEmpty())
                {
                    confirmKey.clear();
                    repaint();
                }
            }

            void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override
            {
                const int kind = index.data(CompKindRole).toInt();

                // Room kept clear on the right: the trash icon, a tag/pair chip, a
                // match-count pill.
                const int matches = matchActive ? matchCounts.value(index.data(CompKeyRole).toString(), 0) : 0;
                const QString pill = matches > 0 ? QString::number(matches) : QString();
                QFont pillFont = opt.font;
                pillFont.setBold(true);
                // A style sheet may size fonts in PIXELS (pointSizeF() is then -1).
                if (pillFont.pointSizeF() > 0)
                    pillFont.setPointSizeF(pillFont.pointSizeF() * 0.85);
                else if (pillFont.pixelSize() > 0)
                    pillFont.setPixelSize(std::max(1, pillFont.pixelSize() * 85 / 100));
                const int pillW = pill.isEmpty() ? 0 : QFontMetrics(pillFont).horizontalAdvance(pill) + 12;
                int textReserve = enabled ? opt.rect.height() : 0;
                if (kind != 0)
                    textReserve += opt.rect.height() + 30;
                if (matchActive)
                    textReserve += pillW + 8;

                QStyleOptionViewItem o(opt);
                initStyleOption(&o, index);
                // Presence rows (tag / dataless pair): nothing to inspect — italic and
                // faded, so they read as state, not data. Rows without a search match
                // fade further, so the eye goes to the ones that have. Faded with the
                // painter's OPACITY, not the palette: a style sheet's ::item colour
                // would override a palette tweak.
                qreal opacity = 1.0;
                if (kind == 1 || kind == 2)
                {
                    o.font.setItalic(true);
                    opacity = 0.6;
                }
                if (matchActive && matches == 0 && !(opt.state & QStyle::State_Selected))
                    opacity = std::min(opacity, 0.4);
                p->save();
                p->setOpacity(opacity);
                paintItemReservingRight(p, o, textReserve);
                p->restore();
                if (!pill.isEmpty())
                {
                    // Right to left: the trash, the tag/pair chip, then this pill.
                    const int reserve = (enabled ? opt.rect.height() : 0) + (kind != 0 ? 32 + 4 : 0);
                    const QRect r(opt.rect.right() - reserve - pillW - 6, opt.rect.center().y() - 8, pillW, 16);
                    const bool sel = opt.state & QStyle::State_Selected;
                    p->save();
                    p->setRenderHint(QPainter::Antialiasing, true);
                    p->setPen(Qt::NoPen);
                    // The ACTIVE accent: the list is usually unfocused while you type
                    // in the property filter, and an inactive highlight is grey.
                    const QColor accent = opt.palette.color(QPalette::Active, QPalette::Highlight);
                    const QColor onAccent = opt.palette.color(QPalette::Active, QPalette::HighlightedText);
                    p->setBrush(sel ? onAccent : accent);
                    p->drawRoundedRect(r, 8, 8);
                    p->setPen(sel ? accent : onAccent);
                    p->setFont(pillFont);
                    p->drawText(r, Qt::AlignCenter, pill);
                    p->restore();
                }

                if (kind != 0)
                {
                    // Badge chip ("tag" / "pair"), right-aligned before the trash.
                    const QString label = kind == 1 ? QStringLiteral("tag") : QStringLiteral("pair");
                    const int reserve = enabled ? opt.rect.height() : 0;
                    QRect badge(opt.rect.right() - reserve - 32, opt.rect.top() + 3,
                                30, opt.rect.height() - 6);
                    p->save();
                    p->setRenderHint(QPainter::Antialiasing, true);
                    const QColor ink = (opt.state & QStyle::State_Selected) ? selectedTextColor(opt)
                                                                            : opt.palette.color(QPalette::Text);
                    QColor bg = ink;
                    bg.setAlpha(28);
                    p->setPen(Qt::NoPen);
                    p->setBrush(bg);
                    p->drawRoundedRect(badge, 4, 4);
                    QColor fg = ink;
                    fg.setAlpha(170);
                    p->setPen(fg);
                    QFont bf = opt.font;
                    if (bf.pointSizeF() > 0) // pixel-sized under a style sheet: pointSizeF() is -1
                        bf.setPointSizeF(bf.pointSizeF() * 0.8);
                    else if (bf.pixelSize() > 0)
                        bf.setPixelSize(std::max(1, bf.pixelSize() * 8 / 10));
                    p->setFont(bf);
                    p->drawText(badge, Qt::AlignCenter, label);
                    p->restore();
                }
                if (!enabled)
                    return;

                // Draw the icon at 70% of the row-height square, centred. The
                // clickable area (glyphRect) stays full height for an easy hit target.
                const QRect cell = glyphRect(opt);
                const int isz = cell.height() * 70 / 100;
                const QRect btn(cell.x() + (cell.width() - isz) / 2, cell.y() + (cell.height() - isz) / 2, isz, isz);
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                p->setRenderHint(QPainter::SmoothPixmapTransform, true);
                if (!confirmKey.isEmpty() && index.data(CompKeyRole).toString() == confirmKey)
                {
                    // Armed: warning-coloured button + white check ("click to confirm").
                    p->setPen(Qt::NoPen);
                    p->setBrush(QColor(0xD9, 0x53, 0x4F));
                    p->drawRoundedRect(btn, 3, 3);
                    p->drawPixmap(btn, confirmPixmap());
                }
                else
                {
                    const bool hover = opt.state & QStyle::State_MouseOver;
                    const bool selected = opt.state & QStyle::State_Selected;
                    const QColor ink = selected ? selectedTextColor(opt) : opt.palette.color(QPalette::Text);
                    if (hover)
                    {
                        QColor bg = ink;
                        bg.setAlpha(32);
                        p->setPen(Qt::NoPen);
                        p->setBrush(bg);
                        p->drawRoundedRect(btn, 3, 3);
                    }
                    p->setOpacity(hover ? 1.0 : 0.7);
                    p->drawPixmap(btn, selected ? removePixmap(ink) : removePixmap());
                }
                p->restore();
            }

            bool editorEvent(QEvent* ev, QAbstractItemModel*, const QStyleOptionViewItem& opt, const QModelIndex& index) override
            {
                if (!enabled || ev->type() != QEvent::MouseButtonRelease)
                    return false;
                auto* me = static_cast<QMouseEvent*>(ev);
                const QString key = index.data(CompKeyRole).toString();
                if (me->button() == Qt::LeftButton && glyphRect(opt).contains(me->pos()))
                {
                    if (!confirmKey.isEmpty() && key == confirmKey)
                    {
                        confirmKey.clear();
                        if (onRemove)
                        {
                            onRemove(key, index.data(CompKindRole).toInt(),
                                     index.data(CompRawIdRole).toULongLong()); // second click → remove
                        }
                    }
                    else
                    {
                        confirmKey = key; // first click → arm confirm
                    }
                    repaint();
                    return true; // consume — no selection change / edit
                }
                clearConfirm(); // clicked a row but not its button → revert
                return false;
            }
        };
    } // namespace

    ComponentListWidget::ComponentListWidget(QWidget* parent)
        : QWidget(parent)
    {
        // A plugin unloading: forget its types (any thread; plain data only). Its
        // rows stay until the next listing; selecting one then binds nothing.
        _releaseHandle = addTypeReleaseHandler([this](const std::vector<rttr::type>& released) {
            for (ComponentInfo& c : _components)
            {
                if (isReleased(c.rttrType, released))
                {
                    c.rttrType = rttr::type::get_by_name(std::string());
                }
            }
        });
        _setupUi();
    }

    void ComponentListWidget::_setupUi()
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);

        // Header row: "Components" + a labelled "Add" button.
        auto* headerRow = new QHBoxLayout();
        headerRow->setContentsMargins(0, 0, 0, 0);
        auto* header = new QLabel(tr("Components"), this);
        header->setStyleSheet(QStringLiteral("font-weight: bold; padding: 2px 4px;"));
        headerRow->addWidget(header, 1);

        _addBtn = new QToolButton(this);
        _addBtn->setText(tr("Add"));
        _addBtn->setIcon(QIcon(QStringLiteral(":/rpe/icons/add.png")));
        _addBtn->setIconSize(QSize(14, 14)); // proportional to the label
        _addBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        // A little breathing room so the "+ Add" isn't cramped against the glyph/edges.
        _addBtn->setStyleSheet(QStringLiteral("QToolButton { padding: 2px 6px; }"));
        _addBtn->setToolTip(tr("Add a component to the selected entity"));
        _addBtn->setAutoRaise(true);
        _addBtn->setVisible(false); // shown only when editing is enabled
        headerRow->addWidget(_addBtn, 0);
        layout->addLayout(headerRow);

        _filterEdit = new QLineEdit(this);
        _filterEdit->setPlaceholderText(tr("Filter components\u2026"));
        _filterEdit->setClearButtonEnabled(true);
        layout->addWidget(_filterEdit);
        connect(_filterEdit, &QLineEdit::textChanged, this, [this] {
            _applyFilter();
            _ensureSelectionVisible(); // don't leave the selection on a row the filter hid
        });

        _list = new QListWidget(this);
        _list->setMouseTracking(true); // so the row icon can highlight on hover
        auto* del = new RemoveButtonDelegate(_list);
        del->list = _list;
        del->onRemove = [this](const QString& name, int /*kind*/, qulonglong rawId) {
            // Prefer the flecs id for EVERY row that carries one (data, tag and pair
            // rows all do): it removes exactly the clicked component. By name (the
            // row's full path) only for rows with no id.
            if (rawId != 0)
                emit removeComponentIdRequested(rawId);
            else if (!name.isEmpty())
                emit removeComponentRequested(name);
        };
        _list->setItemDelegate(del);
        _rowDelegate = del;
        // Revert a pending delete-confirm when the list loses focus (clicked away).
        _list->installEventFilter(this);
        _list->viewport()->installEventFilter(this);
        _list->setContextMenuPolicy(Qt::CustomContextMenu);
        layout->addWidget(_list, 1);

        connect(_list, &QListWidget::currentItemChanged, this, &ComponentListWidget::_onSelectionChanged);
        connect(_list, &QListWidget::customContextMenuRequested, this, &ComponentListWidget::_onContextMenu);
        connect(_addBtn, &QToolButton::clicked, this, &ComponentListWidget::_onAddClicked);
        _addBtn->installEventFilter(this); // hover → addPickerWanted (see eventFilter)

        // Filter, then walk the results without leaving the box (arrows select,
        // Enter hands focus to the list, Esc clears the filter). Installed after
        // the textChanged filter above so it walks the freshly filtered rows.
        picker::driveList(_filterEdit, _list);
        picker::returnToSearchOnTab(_list, _filterEdit); // Tab out of the rows = refine

        // Tab walks the panel the way it reads — Add → filter — and then leaves for
        // the next panel; the rows are entered with Enter or the arrows instead.
        setTabOrder(_addBtn, _filterEdit);
    }

    ComponentListWidget::~ComponentListWidget()
    {
        removeTypeReleaseHandler(_releaseHandle);
    }

    void ComponentListWidget::setContextActions(const QVector<MenuAction>& actions)
    {
        _contextActions = actions;
    }

    void ComponentListWidget::setContextMenuHook(std::function<void(const QString&, qulonglong, QMenu&)> hook)
    {
        _menuHook = std::move(hook);
    }

    void ComponentListWidget::_onContextMenu(const QPoint& pos)
    {
        QListWidgetItem* item = _list->itemAt(pos);
        if (!item)
        {
            return;
        }
        // CompKeyRole, not UserRole: in direct mode UserRole is a row index.
        const QString key = item->data(CompKeyRole).toString();
        const qulonglong rawId = item->data(CompRawIdRole).toULongLong();
        static_cast<RemoveButtonDelegate*>(_rowDelegate)->clearConfirm();

        QMenu menu(this);
        if (_editingEnabled)
        {
            // Same removal identity as the trash glyph: by id when the row has one,
            // else by name (see the delegate's onRemove routing).
            QAction* rm = menu.addAction(QIcon(QStringLiteral(":/rpe/icons/remove.png")), tr("Remove component"));
            const QString name = item->data(Qt::DisplayRole).toString();
            connect(rm, &QAction::triggered, this, [this, key, rawId, name] {
                if (rawId != 0)
                    emit removeComponentIdRequested(rawId);
                else if (!name.isEmpty())
                    emit removeComponentRequested(name);
            });
        }
        if (!_contextActions.isEmpty())
        {
            if (_editingEnabled)
                menu.addSeparator();
            for (const MenuAction& a : _contextActions)
            {
                if (a.label.isEmpty() || !a.callback)
                    continue;
                QMenu* into = subMenu(menu, a.menu);
                QAction* act = a.icon.isNull() ? into->addAction(a.label) : into->addAction(a.icon, a.label);
                const auto cb = a.callback;
                connect(act, &QAction::triggered, this, [cb, key, rawId] { cb(key, rawId); });
            }
        }
        if (_menuHook)
        {
            _menuHook(key, rawId, menu);
        }
        if (!menu.isEmpty())
        {
            menu.exec(_list->viewport()->mapToGlobal(pos));
        }
    }

    bool ComponentListWidget::eventFilter(QObject* obj, QEvent* ev)
    {
        // Pointer on the Add button: ask for a fresh catalog now, so it has usually
        // landed by the time the click opens the picker.
        if (obj == _addBtn && ev->type() == QEvent::Enter)
        {
            emit addPickerWanted();
        }
        if ((obj == _list || obj == _list->viewport()) && ev->type() == QEvent::FocusOut)
        {
            static_cast<RemoveButtonDelegate*>(_rowDelegate)->clearConfirm();
        }
        return QWidget::eventFilter(obj, ev);
    }

    void ComponentListWidget::setComponentEditingEnabled(bool on)
    {
        _editingEnabled = on;
        _addBtn->setVisible(on);
        auto* del = static_cast<RemoveButtonDelegate*>(_rowDelegate);
        del->enabled = on;
        del->clearConfirm();
        _list->viewport()->update();
    }

    namespace
    {
        // Add-picker item data. Qt::UserRole holds the text an option matches the
        // filter on (picker::isOption needs it set); these say what it does.
        enum AddItemRole
        {
            AddKindRole = Qt::UserRole + 20,
            AddRelRole,    // qulonglong relationship
            AddTargetRole, // qulonglong target
            AddPathRole,   // QString component path / target path
            AddPairRole,   // qulonglong the pair id (an Existing option)
        };
        enum class AddKind
        {
            Component,   // add AddPathRole by itself
            PairTarget,  // add (AddRelRole, AddTargetRole)
            OtherTarget, // open the target step for AddRelRole
            TypedPath,   // add (relationship, the typed path)
            Back,        // (not an option) back to the component step
            Existing,    // a pair the entity already has: picking it selects its row
        };

        // A pair the entity already has, shown where it would be offered — rather
        // than missing from the list — marked, and picking it goes to its row.
        void makeExisting(QTreeWidgetItem* item, qulonglong pairId)
        {
            item->setText(0, item->text(0) + QObject::tr("  (already added)"));
            QFont f = item->font(0);
            f.setItalic(true);
            item->setFont(0, f);
            item->setData(0, AddKindRole, static_cast<int>(AddKind::Existing));
            item->setData(0, AddPairRole, pairId);
            item->setToolTip(0, item->toolTip(0) + QObject::tr("\nAlready on this entity \u2014 Enter / click selects it"));
        }

        void setItalic(QTreeWidgetItem* item)
        {
            QFont f = item->font(0);
            f.setItalic(true);
            item->setFont(0, f);
        }

        // Option labels: the leaf, unless siblings share it — then the full path.
        QStringList targetLabels(const QVector<MirrorChannel::PairTarget>& targets)
        {
            QHash<QString, int> leafCount;
            for (const auto& t : targets)
            {
                ++leafCount[componentLeaf(t.path)];
            }
            QStringList out;
            for (const auto& t : targets)
            {
                const QString leaf = componentLeaf(t.path);
                out << (leafCount.value(leaf) > 1 ? t.path : leaf);
            }
            return out;
        }
    } // namespace

    void ComponentListWidget::setAddableComponents(const QStringList& names)
    {
        QVector<MirrorChannel::CatalogEntry> entries;
        entries.reserve(names.size());
        for (const QString& n : names)
        {
            MirrorChannel::CatalogEntry entry;
            entry.path = n;
            entries.append(entry);
        }
        setAddableEntries(entries);
    }

    void ComponentListWidget::setAddableEntries(const QVector<MirrorChannel::CatalogEntry>& entries)
    {
        if (entries == _addable)
        {
            return;
        }
        _addable = entries;
        if (!_addPopup || !_addTree)
        {
            return;
        }
        // The picker is open (the catalog the producer rescanned for it just came
        // in): rebuild it in place, keeping the open relationships and the
        // highlighted option.
        const auto identity = [](const QTreeWidgetItem* it) {
            return it ? it->data(0, AddKindRole).toString() + QLatin1Char('|') + it->data(0, AddRelRole).toString()
                    + QLatin1Char('|') + it->data(0, AddTargetRole).toString() + QLatin1Char('|')
                    + it->data(0, AddPathRole).toString()
                      : QString();
        };
        const QString current = identity(_addTree->currentItem());
        QSet<qulonglong> open;
        for (QTreeWidgetItemIterator it(_addTree); *it; ++it)
        {
            if ((*it)->isExpanded() && (*it)->childCount() > 0 && (*it)->child(0)->data(0, AddRelRole).isValid())
            {
                open.insert((*it)->child(0)->data(0, AddRelRole).toULongLong());
            }
        }
        _fillAddTree();
        _filterAddTree();
        QTreeWidgetItem* again = nullptr;
        for (QTreeWidgetItemIterator it(_addTree); *it; ++it)
        {
            QTreeWidgetItem* item = *it;
            if (item->childCount() > 0 && item->child(0)->data(0, AddRelRole).isValid()
                && open.contains(item->child(0)->data(0, AddRelRole).toULongLong()))
            {
                item->setExpanded(true);
            }
            if (!again && !current.isEmpty() && !item->isHidden() && identity(item) == current)
            {
                again = item;
            }
        }
        if (again)
        {
            _addTree->setCurrentItem(again);
        }
        else
        {
            picker::highlightFirst(_addTree);
        }
    }


    void ComponentListWidget::setTargetCandidatesProvider(std::function<TargetCandidates()> provider)
    {
        _targetProvider = std::move(provider);
    }

    QSet<qulonglong> ComponentListWidget::_presentIds() const
    {
        QSet<qulonglong> ids;
        for (int i = 0; i < _list->count(); ++i)
        {
            const qulonglong id = _list->item(i)->data(CompRawIdRole).toULongLong();
            if (id != 0)
            {
                ids.insert(id);
            }
        }
        return ids;
    }

    QHash<quint32, QString> ComponentListWidget::_presentTargets() const
    {
        QHash<quint32, QString> out;
        for (int i = 0; i < _list->count(); ++i)
        {
            const QListWidgetItem* item = _list->item(i);
            const qulonglong id = item->data(CompRawIdRole).toULongLong();
            if (ECS_IS_PAIR(static_cast<ecs_id_t>(id)))
            {
                const QString text = item->text();
                const int arrow = text.indexOf(QStringLiteral(" \u2192 "));
                out.insert(static_cast<quint32>(ECS_PAIR_FIRST(static_cast<ecs_id_t>(id))),
                           arrow >= 0 ? text.mid(arrow + 3) : text);
            }
        }
        return out;
    }

    void ComponentListWidget::_fillAddTree()
    {
        QTreeWidget* tree = _addTree;
        if (!tree)
        {
            return;
        }
        tree->clear();
        if (_addTargetRel != 0)
        {
            _fillTargetStep();
            return;
        }
        const QSet<qulonglong> present = _presentIds();
        const QHash<quint32, QString> hasTarget = _presentTargets();

        // A namespace TREE: every scope segment is its own level, so
        // "plugins.output.hud.Speed" files under plugins ▸ output ▸ hud. The leaf
        // is shown; the full catalogued path is carried for the add request. Tags
        // and relationships get their own roots ("Tags" last), nested the same way;
        // unscoped data components go under "(global)".
        QHash<QString, QTreeWidgetItem*> groups; // key: root label + "\n" + scope prefix
        auto groupFor = [&](const QString& rootLabel, const QStringList& scope) {
            QTreeWidgetItem* parent = nullptr;
            QString key = rootLabel;
            auto node = [&](const QString& label) {
                QTreeWidgetItem*& g = groups[key];
                if (!g)
                {
                    g = parent ? new QTreeWidgetItem(parent, { label }) : new QTreeWidgetItem(tree, { label });
                    g->setFlags(Qt::ItemIsEnabled);
                    g->setExpanded(true);
                }
                parent = g;
            };
            if (!rootLabel.isEmpty())
            {
                node(rootLabel);
            }
            for (const QString& seg : scope)
            {
                key += QLatin1Char('\n') + seg;
                node(seg);
            }
            return parent;
        };
        const QString relRootLabel = tr("Relationships");
        const QString tagRootLabel = tr("Tags");
        int offered = 0;
        for (const MirrorChannel::CatalogEntry& entry : std::as_const(_addable))
        {
            const QString& full = entry.path;
            QStringList scope = scopeSegments(full);
            // (A segment is already one name: only its template arguments shorten.)
            const QString seg = scope.isEmpty() ? full : scope.takeLast();
            const QString leaf = seg.contains(QLatin1Char('<')) ? scopedLeaf(seg) : seg;

            // By itself — unless it's a relationship only, or already there.
            if (entry.pair != MirrorChannel::PairUse::Only && !(entry.id != 0 && present.contains(entry.id)))
            {
                QTreeWidgetItem* g = entry.tag ? groupFor(tagRootLabel, scope)
                                               : groupFor(scope.isEmpty() ? tr("(global)") : QString(), scope);
                auto* item = new QTreeWidgetItem(g, { leaf });
                item->setData(0, Qt::UserRole, full);
                item->setData(0, AddKindRole, static_cast<int>(AddKind::Component));
                item->setData(0, AddPathRole, full);
                if (entry.tag)
                {
                    setItalic(item);
                }
                ++offered;
            }
            if (entry.pair == MirrorChannel::PairUse::None || entry.id == 0)
            {
                continue;
            }

            // As a relationship: its targets, then "Other target…".
            const quint32 relLo = static_cast<quint32>(entry.id);
            const QVector<MirrorChannel::PairTarget>& targets = entry.targets;
            const auto pairOf = [&](qulonglong target) {
                return static_cast<qulonglong>(ecs_pair(static_cast<ecs_entity_t>(entry.id), static_cast<ecs_entity_t>(target)));
            };
            const bool other = !entry.targetsFixed || entry.moreTargets;
            if (targets.isEmpty() && !other)
            {
                continue; // nothing to pick
            }
            auto* rel = new QTreeWidgetItem(groupFor(relRootLabel, scope), { leaf });
            rel->setFlags(Qt::ItemIsEnabled);
            rel->setToolTip(0, entry.exclusive
                                   ? tr("%1 \u2014 exclusive: a new target replaces the current one").arg(full)
                                   : full);
            const QString replaces = (entry.exclusive && hasTarget.contains(relLo))
                ? tr("  (replaces %1)").arg(hasTarget.value(relLo))
                : QString();
            // The targets that can be added, then "Other target…", then the ones the
            // entity already has (shown only when the filter asks for them).
            const QStringList labels = targetLabels(targets);
            const auto addTarget = [&](int i, bool there) {
                auto* item = new QTreeWidgetItem(rel, { QStringLiteral("\u2192 ") + labels[i] + (there ? QString() : replaces) });
                item->setToolTip(0, QStringLiteral("(%1, %2)").arg(full, targets[i].path));
                item->setData(0, Qt::UserRole, full + QLatin1Char(' ') + targets[i].path);
                item->setData(0, AddKindRole, static_cast<int>(AddKind::PairTarget));
                item->setData(0, AddRelRole, entry.id);
                item->setData(0, AddTargetRole, targets[i].id);
                if (there)
                {
                    makeExisting(item, pairOf(targets[i].id));
                }
                ++offered;
            };
            for (int i = 0; i < targets.size(); ++i)
            {
                if (!present.contains(pairOf(targets[i].id)))
                {
                    addTarget(i, false);
                }
            }
            if (other)
            {
                auto* item = new QTreeWidgetItem(rel, { tr("Other target\u2026") });
                setItalic(item);
                item->setData(0, Qt::UserRole, full + QLatin1Char(' ') + tr("Other target\u2026"));
                item->setData(0, AddKindRole, static_cast<int>(AddKind::OtherTarget));
                item->setData(0, AddRelRole, entry.id);
                ++offered;
            }
            for (int i = 0; i < targets.size(); ++i)
            {
                if (present.contains(pairOf(targets[i].id)))
                {
                    addTarget(i, true);
                }
            }
            rel->setExpanded(false); // opened by a click, or by a filter that matches inside
        }
        if (offered == 0)
        {
            tree->clear();
            auto* none = new QTreeWidgetItem(tree, { tr("(no components available)") });
            none->setFlags(Qt::NoItemFlags);
            return;
        }
        // Relationships, then Tags, last: they are the odd ones out next to the
        // data namespaces.
        for (const QString& root : { relRootLabel, tagRootLabel })
        {
            if (QTreeWidgetItem* r = groups.value(root))
            {
                tree->takeTopLevelItem(tree->indexOfTopLevelItem(r));
                tree->addTopLevelItem(r);
                r->setExpanded(true);
            }
        }
    }

    void ComponentListWidget::_fillTargetStep()
    {
        QTreeWidget* tree = _addTree;
        const MirrorChannel::CatalogEntry* entry = nullptr;
        for (const auto& e : std::as_const(_addable))
        {
            if (e.id == _addTargetRel)
            {
                entry = &e;
                break;
            }
        }
        if (!entry)
        {
            _setAddStep(0); // the relationship left the catalog
            return;
        }
        const QSet<qulonglong> present = _presentIds();
        const auto has = [&](qulonglong target) {
            const ecs_id_t pairId = ecs_pair(static_cast<ecs_entity_t>(entry->id), static_cast<ecs_entity_t>(target));
            return present.contains(static_cast<qulonglong>(pairId));
        };

        auto* back = new QTreeWidgetItem(tree, { QStringLiteral("\u2190 ") + componentLeaf(entry->path) + tr(" \u2014 choose a target") });
        back->setFlags(Qt::ItemIsEnabled);
        back->setData(0, AddKindRole, static_cast<int>(AddKind::Back));
        back->setToolTip(0, tr("Back to the components (Backspace in an empty filter)"));
        QFont bf = back->font(0);
        bf.setBold(true);
        back->setFont(0, bf);

        const auto option = [&](QTreeWidgetItem* parent, qulonglong id, const QString& label, const QString& path) {
            auto* item = new QTreeWidgetItem(parent, { label });
            item->setToolTip(0, path);
            item->setData(0, Qt::UserRole, path + QLatin1Char(' ') + label);
            item->setData(0, AddKindRole, static_cast<int>(AddKind::PairTarget));
            item->setData(0, AddRelRole, entry->id);
            item->setData(0, AddTargetRole, id);
            item->setData(0, AddPathRole, path);
            if (has(id))
            {
                makeExisting(item, static_cast<qulonglong>(ecs_pair(static_cast<ecs_entity_t>(entry->id),
                                                                    static_cast<ecs_entity_t>(id))));
            }
        };

        // The entity's own pairs are listed too — marked, and LAST in their group,
        // after what can be added.
        QSet<qulonglong> listed;
        QVector<MirrorChannel::PairTarget> suggested;
        for (const bool own : { false, true })
        {
            for (const auto& t : entry->targets)
            {
                if (has(t.id) == own)
                {
                    suggested.append(t);
                }
            }
        }
        for (const auto& t : suggested)
        {
            listed.insert(t.id);
        }
        if (!suggested.isEmpty())
        {
            auto* g = new QTreeWidgetItem(tree, { entry->targetsFixed ? tr("Valid targets") : tr("In use") });
            g->setFlags(Qt::ItemIsEnabled);
            const QStringList labels = targetLabels(suggested);
            for (int i = 0; i < suggested.size(); ++i)
            {
                option(g, suggested[i].id, labels[i], suggested[i].path);
            }
            g->setExpanded(true);
        }
        // Any target (a OneOf relationship takes only its scope's children, all of
        // which are suggested already — a typed path still works past the cap). A
        // relationship WITHOUT data (a tag: Left, Right…) takes its pair's data from
        // the target, so the targets that carry data come first; one WITH data
        // ((HotRequest, Left)) has its target as a mere label — tags, then entities.
        if (!entry->targetsFixed && _targetProvider)
        {
            TargetCandidates candidates = _targetProvider();
            std::sort(candidates.begin(), candidates.end(), [](const auto& x, const auto& y) {
                return x.path.compare(y.path, Qt::CaseInsensitive) < 0;
            });
            QHash<QString, int> leafCount; // a shared leaf shows its full path
            for (const auto& c : std::as_const(candidates))
            {
                ++leafCount[scopedLeaf(c.path)];
            }
            constexpr int kMaxCandidates = 2000;
            int n = 0;
            enum class Group
            {
                Data,
                Tags,
                Entities
            };
            const auto groupOf = [](const MirrorChannel::TargetEntry& c) {
                return c.carriesData ? Group::Data : (c.tag ? Group::Tags : Group::Entities);
            };
            const auto fill = [&](Group which, const QString& title) {
                QTreeWidgetItem* g = nullptr;
                for (const bool own : { false, true }) // the entity's own pairs last
                {
                    for (const auto& c : std::as_const(candidates))
                    {
                        if (groupOf(c) != which || c.id == 0 || listed.contains(c.id) || has(c.id) != own)
                        {
                            continue;
                        }
                        if (++n > kMaxCandidates)
                        {
                            return; // the typed-path option below reaches the rest
                        }
                        if (!g)
                        {
                            g = new QTreeWidgetItem(tree, { title });
                            g->setFlags(Qt::ItemIsEnabled);
                            g->setExpanded(true);
                        }
                        const QString leaf = scopedLeaf(c.path);
                        option(g, c.id, leafCount.value(leaf) > 1 ? c.path : leaf, c.path);
                    }
                }
            };
            if (!entry->carriesData)
            {
                fill(Group::Data, tr("Components (carry the data)"));
            }
            fill(Group::Tags, tr("Tags"));
            fill(Group::Entities, tr("Entities"));
        }
        // Whatever was typed, as a path ("elements.Fire", "#123") — last, so Enter
        // takes a listed match first; shown while there is text (see the filter).
        auto* typed = new QTreeWidgetItem(tree, { QString() });
        setItalic(typed);
        typed->setData(0, Qt::UserRole, QString());
        typed->setData(0, AddKindRole, static_cast<int>(AddKind::TypedPath));
        typed->setData(0, AddRelRole, entry->id);
        typed->setHidden(true);
    }

    void ComponentListWidget::_filterAddTree()
    {
        QTreeWidget* tree = _addTree;
        if (!tree || !_addSearch)
        {
            return;
        }
        const QString s = _addSearch->text().trimmed();
        // An option matches on its match text (full path; a target also on its
        // relationship's), so typing a namespace ("hud") narrows to that branch; a
        // group stays visible while any descendant does, and opens while filtering.
        std::function<bool(QTreeWidgetItem*)> apply = [&](QTreeWidgetItem* item) -> bool {
            const AddKind kind = static_cast<AddKind>(item->data(0, AddKindRole).toInt());
            if (item->data(0, AddKindRole).isValid() && kind == AddKind::Back)
            {
                return true;
            }
            if (item->data(0, AddKindRole).isValid() && kind == AddKind::TypedPath)
            {
                item->setText(0, tr("Use \u201C%1\u201D as the target").arg(s));
                item->setData(0, AddPathRole, s);
                item->setData(0, Qt::UserRole, s);
                item->setHidden(s.isEmpty());
                return !s.isEmpty();
            }
            const QVariant full = item->data(0, Qt::UserRole);
            if (!full.isNull())
            {
                // A pair the entity already has shows, among a relationship's
                // targets, only when typed for — browsing, the list offers what can
                // be ADDED. (The target step shows it, last, as it is.)
                const bool typedOnly = item->data(0, AddKindRole).isValid() && kind == AddKind::Existing && _addTargetRel == 0;
                const bool match = s.isEmpty() ? !typedOnly
                                               : (full.toString().contains(s, Qt::CaseInsensitive)
                                                  || item->text(0).contains(s, Qt::CaseInsensitive));
                item->setHidden(!match);
                return match;
            }
            if (item->childCount() == 0)
            {
                return !item->isHidden(); // placeholder row
            }
            bool any = false;
            for (int j = 0; j < item->childCount(); ++j)
            {
                any = apply(item->child(j)) || any;
            }
            item->setHidden(!any);
            // Namespaces stay open; a relationship opens only while filtering. (The
            // target step's groups — In use, Tags, … — are not relationships: open.)
            const bool isRelation = _addTargetRel == 0 && item->childCount() > 0
                && item->child(0)->data(0, AddRelRole).isValid();
            item->setExpanded(any && (!isRelation || !s.isEmpty()));
            return any;
        };
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
        {
            apply(tree->topLevelItem(i));
        }
    }

    void ComponentListWidget::_setAddStep(qulonglong relation)
    {
        _addTargetRel = relation;
        if (_addSearch)
        {
            _addSearch->blockSignals(true);
            _addSearch->clear();
            _addSearch->blockSignals(false);
            _addSearch->setPlaceholderText(relation != 0 ? tr("Filter targets, or type a path\u2026")
                                                         : tr("Filter components\u2026"));
        }
        _fillAddTree();
        _filterAddTree();
        if (_addTree)
        {
            picker::highlightFirst(_addTree);
        }
    }

    void ComponentListWidget::_activateAddItem(QTreeWidgetItem* item)
    {
        if (!item || !item->data(0, AddKindRole).isValid())
        {
            return;
        }
        QPointer<QWidget> popup = _addPopup;
        const auto close = [&popup] {
            if (popup)
            {
                popup->close();
            }
        };
        const qulonglong rel = item->data(0, AddRelRole).toULongLong();
        switch (static_cast<AddKind>(item->data(0, AddKindRole).toInt()))
        {
        case AddKind::Component:
        {
            const QString full = item->data(0, AddPathRole).toString();
            close(); // first: a handler may rebuild this list
            emit addComponentRequested(full);
            break;
        }
        case AddKind::PairTarget:
        {
            const qulonglong target = item->data(0, AddTargetRole).toULongLong();
            const QString path = item->data(0, AddPathRole).toString();
            close();
            emit addPairRequested(rel, target, path);
            break;
        }
        case AddKind::TypedPath:
        {
            const QString path = item->data(0, AddPathRole).toString().trimmed();
            if (!path.isEmpty())
            {
                close();
                emit addPairRequested(rel, 0, path);
            }
            break;
        }
        case AddKind::OtherTarget:
            _setAddStep(rel);
            break;
        case AddKind::Back:
            _setAddStep(0);
            break;
        case AddKind::Existing:
        {
            const qulonglong pairId = item->data(0, AddPairRole).toULongLong();
            close();
            _revealPresent(pairId); // nothing added: it's there already
            break;
        }
        }
    }

    void ComponentListWidget::_revealPresent(qulonglong rawId)
    {
        for (int i = 0; i < _list->count(); ++i)
        {
            QListWidgetItem* item = _list->item(i);
            if (item->data(CompRawIdRole).toULongLong() != rawId)
            {
                continue;
            }
            if (!item->isHidden())
            {
                _list->scrollToItem(item);
            }
            if (item->flags() & Qt::ItemIsSelectable)
            {
                _list->setCurrentItem(item); // a pair with data: open it in the editor
            }
            return;
        }
    }

    void ComponentListWidget::_onAddClicked()
    {
        emit addPickerWanted();
        // A small popup: a filter box over a tree of addable components grouped by
        // namespace. Qt::Popup closes on click-outside; WA_DeleteOnClose frees it.
        auto* popup = new QFrame(this, Qt::Popup);
        popup->setObjectName(QStringLiteral("rpeAddPopup")); // so a stylesheet can target it
        popup->setAttribute(Qt::WA_DeleteOnClose);
        popup->setFrameShape(QFrame::StyledPanel);
        auto* lay = new QVBoxLayout(popup);
        lay->setContentsMargins(4, 4, 4, 4);
        lay->setSpacing(4);

        auto* search = new QLineEdit(popup);
        search->setPlaceholderText(tr("Filter components\u2026"));
        search->setClearButtonEnabled(true);
        lay->addWidget(search);

        auto* tree = new QTreeWidget(popup);
        tree->setHeaderHidden(true);
        tree->setRootIsDecorated(true);
        lay->addWidget(tree);

        _addPopup = popup;
        _addTree = tree;
        _addSearch = search;
        _addTargetRel = 0;
        _fillAddTree();
        _filterAddTree(); // the entity's own pairs wait for a filter

        const auto activate = [this](QTreeWidgetItem* item) { _activateAddItem(item); };
        connect(tree, &QTreeWidget::itemClicked, this, [activate](QTreeWidgetItem* item, int) {
            if (item && item->data(0, AddKindRole).isValid())
            {
                activate(item);
            }
            else if (item && item->childCount() > 0)
            {
                item->setExpanded(!item->isExpanded()); // a relationship opens on a click
            }
        });
        connect(tree, &QTreeWidget::itemActivated, this, [activate](QTreeWidgetItem* item, int) { activate(item); });
        connect(search, &QLineEdit::textChanged, this, [this] { _filterAddTree(); });

        // Type, then drive the tree from the filter box: arrows walk the matches,
        // Enter adds the highlighted one (the topmost match by default), Esc
        // closes. Connected AFTER the filter above so the re-highlight it installs
        // sees the freshly filtered tree.
        picker::driveTree(search, tree, popup, activate);
        // Backspace in an empty filter leaves the target step.
        auto* back = new picker::KeyRouter(search);
        back->onKey = [this, search](QKeyEvent* ke) {
            if (ke->key() == Qt::Key_Backspace && search->text().isEmpty() && _addTargetRel != 0)
            {
                _setAddStep(0);
                return true;
            }
            return false;
        };
        search->installEventFilter(back);

        popup->setMinimumWidth(qMax(200, _list->width()));

        // Position it under the button, then clamp fully inside the screen so it
        // never overflows the window edge. The button is right-aligned in the
        // header, so prefer aligning the popup's RIGHT edge to the button's (grows
        // leftward), and flip above if there's no room below.
        const QPoint anchorBR = _addBtn->mapToGlobal(_addBtn->rect().bottomRight());
        const QScreen* scr = QGuiApplication::screenAt(anchorBR);
        const QRect avail = (scr ? scr : QGuiApplication::primaryScreen())->availableGeometry();
        popup->setMaximumHeight(qMax(140, avail.height() - 40));
        popup->adjustSize();
        const QSize sz = popup->size();

        int x = anchorBR.x() - sz.width();
        int y = anchorBR.y();
        if (y + sz.height() > avail.bottom())
        {
            const int aboveY = _addBtn->mapToGlobal(_addBtn->rect().topRight()).y() - sz.height();
            if (aboveY >= avail.top())
                y = aboveY;
        }
        x = qBound(avail.left(), x, avail.right() - sz.width() + 1);
        y = qBound(avail.top(), y, avail.bottom() - sz.height() + 1);
        popup->move(x, y);
        popup->show();
        search->setFocus();
    }

    void ComponentListWidget::setEntity(flecs::world* world, flecs::entity e)
    {
        {
            // _components holds rttr::type handles a type release (a plugin
            // unloading, on another thread) rewrites: touch it only in a read
            // section — never held across the world guard or a signal.
            TypeUseScope scope;
            _components.clear();
        }
        _mirrorRows.clear();

        // Collect under the guard (entity/component reads touch the world);
        // populate the widget afterwards without holding it.
        QStringList names;
        QStringList keys;       // parallel to names: the selection key menus report
        QVector<int> dataKinds; // 0 = component, 3 = data-carrying pair (badge)
        QVector<MirrorChannel::ComponentRow> extraRows; // tags + dataless pairs
        withGuard(_guard, [&] {
            TypeUseScope scope; // inside the guard: never wait for a release holding it
            if (!world || !e.is_alive())
            {
                return;
            }
            e.each([&](flecs::id id) {
                // Pairs. flecs' ecs_get_typeid says which side carries data (the
                // relation first, else the target): such pairs become SELECTABLE,
                // editable rows; dataless ones stay badges. flecs-internal relations
                // (ChildOf/IsA/Identifier under the flecs scope) stay hidden.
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

                    const ecs_entity_t tid = ecs_get_typeid(world->c_ptr(), id.raw_id());
                    if (tid != 0)
                    {
                        const flecs::entity typeEnt = world->entity(tid);
                        const flecs::string tp = typeEnt.path(".", "");
                        const flecs::Component* tcd = typeEnt.try_get<flecs::Component>();
                        const rttr::type rt = resolveComponentType(tp.c_str() ? QString::fromUtf8(tp.c_str()) : QString(), tcd ? tcd->size : 0);
                        if (rt.is_valid())
                        {
                            _components.append(ComponentInfo { id, rt });
                            names.append(componentLeaf(relPath) + QStringLiteral(" \u2192 ") + componentLeaf(target));
                            keys.append(relPath + QStringLiteral(" (") + target + QLatin1Char(')'));
                            dataKinds.append(3);
                            return;
                        }
                    }
                    extraRows.append({ relPath, target, MirrorChannel::RowKind::Pair,
                                       static_cast<qulonglong>(id.raw_id()), QString() });
                    return;
                }
                if (!id.is_entity())
                {
                    return;
                }
                flecs::entity comp = id.entity();
                const char* raw = comp.name();
                if (!raw || raw[0] == '\0')
                {
                    return;
                }
                const flecs::string fp = comp.path(".", "");
                const QString fullPath = fp.c_str() ? QString::fromUtf8(fp.c_str()) : QString();
                if (isFlecsBuiltinPath(fullPath))
                {
                    return;
                }

                // Zero-size tags (and plain attached entities) become TAG rows: pure
                // presence, nothing to inspect — and get_mut on a dataless id asserts
                // in debug flecs, so they must never enter the data path.
                const flecs::Component* cd = comp.try_get<flecs::Component>();
                if (!cd || cd->size <= 0)
                {
                    extraRows.append({ fullPath, QString(), MirrorChannel::RowKind::Tag,
                                       static_cast<qulonglong>(id.raw_id()), QString() });
                    return;
                }

                // Only components we can actually inspect/edit (a TypeBridge wrapper
                // turns the raw component pointer into an RTTR instance). By the FULL
                // path, as in mirror mode: by the leaf, two components that share it
                // (game::Stats, ai::Stats) both got the same one's type.
                const rttr::type t = resolveComponentType(fullPath, cd->size);
                if (!t.is_valid())
                {
                    return;
                }

                _components.append(ComponentInfo { id, t });
                names.append(QString::fromUtf8(raw));
                keys.append(fullPath);
                dataKinds.append(0);
            });
        });

        // Sort names and their parallel ComponentInfos together, alphabetically by
        // the displayed leaf name (item UserRole stays the index into _components).
        {
            TypeUseScope scope;
            QVector<int> order(names.size());
            for (int i = 0; i < names.size(); ++i)
            {
                order[i] = i;
            }
            std::sort(order.begin(), order.end(), [&](int a, int b) {
                const int c = componentLeaf(names[a]).compare(componentLeaf(names[b]), Qt::CaseInsensitive);
                // Full name breaks leaf ties (e.g. physics::Collider vs render::Collider)
                // so the order is deterministic — std::sort isn't stable.
                return c != 0 ? c < 0 : names[a].compare(names[b], Qt::CaseInsensitive) < 0;
            });
            QStringList sortedNames;
            QStringList sortedKeys;
            QVector<ComponentInfo> sortedInfos;
            QVector<int> sortedKinds;
            sortedNames.reserve(names.size());
            sortedInfos.reserve(_components.size());
            sortedKinds.reserve(dataKinds.size());
            for (int i : order)
            {
                sortedNames.append(names[i]);
                sortedKeys.append(keys[i]);
                sortedInfos.append(_components[i]);
                sortedKinds.append(dataKinds[i]);
            }
            names = sortedNames;
            keys = sortedKeys;
            _components = sortedInfos;
            dataKinds = sortedKinds;
        }

        std::sort(extraRows.begin(), extraRows.end(), rowLess);

        // Remember the selected component (by displayed name) so it survives the
        // rebuild — e.g. after a sibling component is removed, or when switching to an
        // entity that also has it — instead of snapping back to the first row.
        const QString prevSelName = _list->currentItem() ? _list->currentItem()->text() : QString();
        const QString prevSelKey = _list->currentItem() ? _list->currentItem()->data(CompKeyRole).toString() : QString();
        const int prevSelRow = _list->currentRow();
        // Same entity re-listed (a component was added/removed) vs another entity.
        const qulonglong entityId = e.is_valid() ? static_cast<qulonglong>(e.id()) : 0;
        const bool sameEntity = entityId != 0 && entityId == _listedEntity;
        _listedEntity = entityId;
        if (auto* del = static_cast<RemoveButtonDelegate*>(_rowDelegate); del && !sameEntity)
        {
            del->clearConfirm(); // a first click on another entity's row confirms nothing here
        }

        QVector<qulonglong> rawIds;
        {
            TypeUseScope scope;
            for (const ComponentInfo& c : std::as_const(_components))
            {
                rawIds.append(static_cast<qulonglong>(c.id.raw_id()));
            }
        }
        _list->blockSignals(true);
        _list->clear();
        for (int i = 0; i < names.size(); ++i)
        {
            auto* item = new QListWidgetItem(names[i], _list);
            item->setData(Qt::UserRole, i);
            item->setData(CompKeyRole, keys[i]);
            item->setData(CompKindRole, dataKinds[i]);
            item->setData(CompRawIdRole, i < rawIds.size() ? rawIds[i] : 0ull);
            item->setToolTip(keys[i] != names[i] ? keys[i] : QString());
        }
        for (const auto& r : extraRows)
        {
            auto* item = new QListWidgetItem(rowDisplay(r), _list);
            item->setData(CompKeyRole, r.key());
            item->setData(CompKindRole, static_cast<int>(r.kind));
            item->setData(CompRawIdRole, r.rawId);
            item->setFlags(Qt::ItemIsEnabled); // presence row: removable, not selectable
        }
        _list->blockSignals(false);
        // Reselect the previously-selected component if it's still here (only the
        // DATA rows — the first names.size() items — are selectable); else default to
        // the first, or deselect when there are no data rows.
        QListWidgetItem* reselect = nullptr;
        for (int i = 0; i < names.size() && !prevSelKey.isEmpty(); ++i)
        {
            if (keys[i] == prevSelKey)
            {
                reselect = _list->item(i);
                break;
            }
            if (!reselect && !sameEntity && _list->item(i)->text() == prevSelName)
            {
                reselect = _list->item(i); // another entity: its namesake, unless the exact one follows
            }
        }
        if (reselect)
        {
            _list->setCurrentItem(reselect);
        }
        else if (!names.isEmpty())
        {
            // The host's preferred component if present, else the first DATA row
            // (the data rows are the first names.size() items).
            QVector<QListWidgetItem*> dataRows;
            for (int i = 0; i < names.size(); ++i)
            {
                dataRows.append(_list->item(i));
            }
            QListWidgetItem* preferred = _preferredItem(dataRows);
            if (sameEntity && !prevSelName.isEmpty())
            {
                // The selected component was removed from this entity → the row that
                // took its place (else the last), as in mirror mode — not a jump away.
                _list->setCurrentRow(std::min(std::max(prevSelRow, 0), static_cast<int>(names.size()) - 1));
            }
            else if (preferred)
            {
                _list->setCurrentItem(preferred);
            }
            else
            {
                _list->setCurrentRow(0); // auto-select first DATA row → drives the editor
            }
        }
        else
        {
            emit componentDeselected();
        }
        _applyFilter();
        _ensureSelectionVisible();
    }

    void ComponentListWidget::setWorldAccess(AccessGuard guard)
    {
        _guard = std::move(guard);
    }

    void ComponentListWidget::setComponentNames(const QStringList& namesIn)
    {
        QVector<MirrorChannel::ComponentRow> rows;
        rows.reserve(namesIn.size());
        for (const QString& n : namesIn)
        {
            rows.append(MirrorChannel::ComponentRow { n, QString(), MirrorChannel::RowKind::Data, 0, QString() });
        }
        setComponentRows(rows);
    }

    void ComponentListWidget::setComponentRows(const QVector<MirrorChannel::ComponentRow>& rowsIn)
    {
        // Data components first (alphabetical), then tags, then pairs.
        QVector<MirrorChannel::ComponentRow> rows = rowsIn;
        std::sort(rows.begin(), rows.end(), rowLess);

        if (rows == _mirrorRows)
        {
            _entitySwitch = false; // same composition: the selection simply stays
            return;                // unchanged → keep selection, no flicker
        }
        // Drop a pending delete-confirm if its row is no longer shown, or the rows
        // are another entity's.
        if (auto* del = static_cast<RemoveButtonDelegate*>(_rowDelegate); del && !del->confirmKey.isEmpty())
        {
            bool stillThere = false;
            for (const auto& r : rows)
                stillThere |= (r.key() == del->confirmKey);
            if (!stillThere || _entitySwitch)
                del->clearConfirm();
        }
        _mirrorRows = rows;
        {
            TypeUseScope scope;
            _components.clear(); // mirror mode has no world-backed infos
        }

        // Preserve selection across the rebuild by PATH (Qt::UserRole). Also remember
        // its row, so if that component was DELETED we can select the neighbour that
        // took its place rather than snapping back to the top of the list.
        const QString prevSelPath = _list->currentItem() ? _list->currentItem()->data(Qt::UserRole).toString() : QString();
        const QString prevSelLeaf = componentLeaf(prevSelPath); // for same-leaf carry-over across entities
        const int prevSelRow = _list->currentRow();

        _list->blockSignals(true);
        _list->clear();
        QListWidgetItem* reselect = nullptr;
        QListWidgetItem* leafMatch = nullptr; // same leaf name, different namespace (entity switch)
        QVector<QListWidgetItem*> selectables; // in row order
        for (const auto& r : rows)
        {
            auto* item = new QListWidgetItem(rowDisplay(r), _list);
            item->setData(Qt::UserRole, r.key()); // unique identity (string) → mirror mode
            item->setData(CompKeyRole, r.key());
            item->setData(CompKindRole, static_cast<int>(r.kind));
            item->setData(CompRawIdRole, r.rawId);
            const bool selectable = r.kind == MirrorChannel::RowKind::Data
                || r.kind == MirrorChannel::RowKind::PairData;
            if (selectable)
            {
                selectables.append(item);
                if (r.key() == prevSelPath)
                {
                    reselect = item;
                }
                else if (!leafMatch && !prevSelLeaf.isEmpty() && componentLeaf(r.name) == prevSelLeaf)
                {
                    // The exact component isn't here, but one with the SAME leaf name is
                    // (e.g. switching to an entity whose "Stats" is a DIFFERENT namespaced
                    // type). Prefer it over the first row, and — crucially — its own full
                    // path drives resolution, so the RIGHT type binds, not the old one.
                    leafMatch = item;
                }
                if (r.kind == MirrorChannel::RowKind::PairData)
                {
                    item->setToolTip(QStringLiteral("(%1, %2) \u2014 pair carrying %3")
                                         .arg(r.name, r.pairTarget, r.typeName));
                }
                else if (r.name != item->text())
                {
                    item->setToolTip(r.name); // the row shows the leaf only
                }
            }
            else
            {
                // Presence rows: nothing to inspect — enabled (so the trash works)
                // but never selectable/current.
                item->setFlags(Qt::ItemIsEnabled);
                item->setToolTip(r.kind == MirrorChannel::RowKind::Pair
                                     ? QStringLiteral("(%1, %2) \u2014 relationship pair (no data)").arg(r.name, r.pairTarget)
                                     : QStringLiteral("%1 \u2014 tag (no data)").arg(r.name));
            }
        }
        _list->blockSignals(false);

        if (reselect)
        {
            // The selected component survived → keep it.
            _list->setCurrentItem(reselect);
        }
        else if (leafMatch)
        {
            // Same leaf on the newly-selected entity → follow it to that entity's own
            // (correctly-typed) component instead of carrying over the old namespace.
            _list->setCurrentItem(leafMatch);
        }
        else if (QListWidgetItem* preferred = (prevSelPath.isEmpty() || _entitySwitch) ? _preferredItem(selectables) : nullptr)
        {
            // Nothing to carry over (first entity, or the new one lacks the component
            // you were on): the host's preferred component, if this entity has one.
            _list->setCurrentItem(preferred);
        }
        else if (!prevSelPath.isEmpty() && !selectables.isEmpty())
        {
            // A component WAS selected but is gone (deleted) → select its neighbour:
            // the first selectable at or after its old row (the one that shifted up
            // into the slot), else the last selectable (it was the last). Snapping to
            // the top instead would yank the inspector away from where the user was.
            QListWidgetItem* pick = selectables.last();
            for (QListWidgetItem* it : selectables)
            {
                if (_list->row(it) >= prevSelRow)
                {
                    pick = it;
                    break;
                }
            }
            _list->setCurrentItem(pick);
        }
        else
        {
            emit componentDeselected();
        }
        _entitySwitch = false;
        _applyFilter(); // re-apply over the rebuilt rows
        _ensureSelectionVisible();
    }

    // The chosen row must be one the user can actually SEE: the text filter is applied
    // after the rows are rebuilt, so a pick made before it can land on a hidden row —
    // and even a visible pick leaves the view wherever the rebuild left it (typically
    // scrolled to the end). Re-home the selection onto the first visible selectable
    // when it's filtered out, then scroll it into view.
    void ComponentListWidget::_ensureSelectionVisible()
    {
        QListWidgetItem* cur = _list->currentItem();
        if (cur && cur->isHidden())
        {
            cur = nullptr; // filtered out → fall through to the first visible row
        }
        if (!cur)
        {
            for (int i = 0; i < _list->count(); ++i)
            {
                QListWidgetItem* it = _list->item(i);
                if (!it->isHidden() && (it->flags() & Qt::ItemIsSelectable))
                {
                    cur = it;
                    break;
                }
            }
            if (!cur)
            {
                _list->setCurrentItem(nullptr); // nothing matches the filter
                return;
            }
            _list->setCurrentItem(cur);
        }
        _list->scrollToItem(cur, QAbstractItemView::EnsureVisible);
    }

    void ComponentListWidget::_applyFilter()
    {
        const QString f = _filterEdit ? _filterEdit->text().trimmed() : QString();
        // The full path too, as in the Add picker: a namespace ("hud") finds its
        // components although the row shows only the last part. Either separator.
        const auto dotted = [](QString s) { return s.replace(QStringLiteral("::"), QStringLiteral(".")); };
        const QString path = dotted(f);
        for (int i = 0; i < _list->count(); ++i)
        {
            QListWidgetItem* it = _list->item(i);
            it->setHidden(!f.isEmpty() && !it->text().contains(f, Qt::CaseInsensitive)
                          && !dotted(it->data(CompKeyRole).toString()).contains(path, Qt::CaseInsensitive));
        }
    }

    void ComponentListWidget::setMatchCounts(const QHash<QString, int>& countsByKey, bool active)
    {
        auto* d = static_cast<RemoveButtonDelegate*>(_rowDelegate);
        if (d->matchActive == active && d->matchCounts == countsByKey)
        {
            return;
        }
        d->matchCounts = active ? countsByKey : QHash<QString, int>();
        d->matchActive = active;
        _list->viewport()->update();
    }

    void ComponentListWidget::setPreferredComponents(const QStringList& names)
    {
        _preferred.clear();
        for (const QString& n : names)
        {
            const QString t = n.trimmed();
            if (!t.isEmpty())
            {
                _preferred.append(t);
            }
        }
    }

    void ComponentListWidget::beginEntitySwitch()
    {
        _entitySwitch = true;
    }

    QListWidgetItem* ComponentListWidget::_preferredItem(const QVector<QListWidgetItem*>& items) const
    {
        // "game::Player" and "game.Player" are the same name; a trailing part
        // ("Player", "npc.Guard") matches at a scope boundary only.
        auto norm = [](QString s) { return s.replace(QStringLiteral("::"), QStringLiteral(".")); };
        for (const QString& want : _preferred)
        {
            const QString w = norm(want);
            for (QListWidgetItem* it : items)
            {
                const QString key = norm(it->data(CompKeyRole).toString());
                if (key.compare(w, Qt::CaseSensitive) == 0 || key.endsWith(QLatin1Char('.') + w))
                {
                    return it;
                }
            }
        }
        return nullptr;
    }

    int ComponentListWidget::matchCount(const QString& key) const
    {
        return static_cast<RemoveButtonDelegate*>(_rowDelegate)->matchCounts.value(key, 0);
    }

    bool ComponentListWidget::matchCountsActive() const
    {
        return static_cast<RemoveButtonDelegate*>(_rowDelegate)->matchActive;
    }

    QVector<QPair<QString, QString>> ComponentListWidget::dataComponents() const
    {
        QVector<QPair<QString, QString>> out;
        for (int i = 0; i < _list->count(); ++i)
        {
            const QListWidgetItem* it = _list->item(i);
            if (it->flags() & Qt::ItemIsSelectable)
            {
                out.append({ it->data(CompKeyRole).toString(), it->text() });
            }
        }
        return out;
    }

    ComponentInfo ComponentListWidget::componentInfo(const QString& key) const
    {
        TypeUseScope scope;
        for (int i = 0; i < _list->count(); ++i)
        {
            const QListWidgetItem* it = _list->item(i);
            const QVariant ud = it->data(Qt::UserRole);
            if (it->data(CompKeyRole).toString() == key && ud.type() == QVariant::Int)
            {
                const int idx = ud.toInt();
                if (idx >= 0 && idx < _components.size())
                {
                    return _components[idx];
                }
            }
        }
        ComponentInfo none;
        none.rttrType = rttr::type::get_by_name(std::string());
        return none;
    }

    QString ComponentListWidget::currentComponentKey() const
    {
        const QListWidgetItem* it = _list->currentItem();
        return it ? it->data(CompKeyRole).toString() : QString();
    }

    void ComponentListWidget::setCurrentKeySilently(const QString& key)
    {
        for (int i = 0; i < _list->count(); ++i)
        {
            if (_list->item(i)->data(CompKeyRole).toString() == key)
            {
                const QSignalBlocker block(_list);
                _list->setCurrentRow(i);
                _list->viewport()->update();
                return;
            }
        }
    }

    QString ComponentListWidget::currentComponentName() const
    {
        auto* item = _list->currentItem();
        if (!item)
        {
            return {};
        }
        // Mirror mode stores the full path (string) in UserRole; direct mode stores
        // an int index. Return the path in mirror mode, else the displayed leaf.
        const QVariant ud = item->data(Qt::UserRole);
        return ud.type() == QVariant::String ? ud.toString() : item->text();
    }

    void ComponentListWidget::clearEntity()
    {
        _listedEntity = 0;
        {
            TypeUseScope scope;
            _components.clear();
        }
        _mirrorRows.clear();
        _list->clear();
        emit componentDeselected();
    }

    void ComponentListWidget::_onSelectionChanged()
    {
        // Selecting a different component reverts any pending delete-confirm.
        static_cast<RemoveButtonDelegate*>(_rowDelegate)->clearConfirm();
        auto* item = _list->currentItem();
        if (!item)
        {
            emit componentDeselected();
            return;
        }
        // Mirror mode: UserRole holds the full path (string) → emit that so the
        // browser resolves the exact type. Direct mode: UserRole holds an int index
        // into _components → emit the world-backed info.
        const QVariant ud = item->data(Qt::UserRole);
        if (ud.type() == QVariant::String)
        {
            emit componentNameSelected(ud.toString());
        }
        else
        {
            emit componentNameSelected(item->text());
            const int idx = ud.toInt();
            ComponentInfo info;
            bool have = false;
            {
                TypeUseScope scope; // copy under the read section, emit outside it
                if (idx >= 0 && idx < _components.size())
                {
                    info = _components[idx];
                    have = true;
                }
            }
            if (have)
            {
                emit componentSelected(info);
            }
        }
    }

} // namespace rpe
