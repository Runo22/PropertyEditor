#include "rpe/ecs/PinnedPropertiesWidget.h"

#include "rpe/core/Log.h"
#include "rpe/core/HintReader.h"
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

#include <rttr/enumeration.h>

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTimer>
#include <QToolTip>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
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
            PinPropRole,                  // QString — a field row's "Component.path" (tests read it: UserRole + 44)
        };

        enum RowKind
        {
            FieldRow = 0,
            EntityGroup = 1,
            ComponentGroup = 2,
        };

        const QString kDefaultGroup = QStringLiteral("rpe/PinnedProperties");
        // The Session group's key: can't clash with a [Title] (titles are trimmed text).
        const QString kSessionGroup = QStringLiteral("\x01session");

        // U+2026 HORIZONTAL ELLIPSIS via an explicit escape: robust against the
        // compiler misreading the source encoding (a raw non-ASCII literal turns
        // into mojibake on MSVC without /utf-8).
        QString placeholderText()
        {
            return QStringLiteral("\u2026");
        }

        // A row whose first value hasn't arrived yet (the simulation not running,
        // or not there yet): it still shows the placeholder.
        bool waitingForValue(const PinnedPropertiesWidget::Row& row, const QString& key,
                             const QHash<QString, rttr::variant>& values)
        {
            return !row.missing && row.text == placeholderText() && !values.contains(key);
        }

        // A value's text: the producer's (made on the simulation thread), else made
        // here; a floating-point value with the pin list file's decimals= / precision=
        // in that many decimals (trailing zeros dropped, like everywhere else).
        QString valueText(const PinnedPropertiesWidget::Row& row, const rttr::variant& value, const QString& made)
        {
            if (row.decimals && !row.whole && value.is_valid())
            {
                const rttr::type t = TypeRenderer::rawType(value.get_type());
                if (t == rttr::type::get<double>() || t == rttr::type::get<float>())
                {
                    bool ok = false;
                    const double d = value.to_double(&ok);
                    if (ok)
                    {
                        return TypeRenderer::floatingText(d, *row.decimals);
                    }
                }
            }
            if (!made.isEmpty())
            {
                return made;
            }
            return row.whole ? TypeRenderer::summaryString(value) : TypeRenderer::toDisplayString(value);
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
            for (const QString& seg : bridge::splitPath(k.path)) // a key / name may contain a dot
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

        // The type of a container's elements (a map's values), as far as RTTR knows it
        // without one: vector<T, …>, array<T, N>, map<K, V, …>. Invalid otherwise.
        rttr::type elementType(rttr::type tIn)
        {
            const rttr::type t = TypeRenderer::rawType(tIn);
            const auto args = t.get_template_arguments();
            auto it = args.begin();
            if (t.is_associative_container() && it != args.end())
            {
                ++it;
            }
            const bool container = t.is_sequential_container() || t.is_associative_container();
            return container && it != args.end() ? *it : rttr::type::get_by_name(std::string());
        }

        // The pinned leaf's RTTR metadata (rpe::hint::Label / Min / Max / Step /
        // Decimals), for the row's name and the editor's limits where the pin list
        // file says nothing — and its unit: as in the property grid, the one of the
        // struct / array it is in when it has none (also of an array's element).
        void readLeafMetadata(const MirrorChannel::PinKey& k, PinnedPropertiesWidget::Row& row)
        {
            rttr::type t = TypeBridge::resolveByName(k.component.toStdString());
            if (!t.is_valid() || k.rawId != 0)
            {
                return;
            }
            const QStringList segs = bridge::splitPath(k.path);
            bool inElement = false;
            for (int i = 0; i < segs.size(); ++i)
            {
                if (segs[i].startsWith(QLatin1Char('[')) || segs[i].startsWith(QLatin1Char('{')))
                {
                    t = elementType(t);
                    if (!t.is_valid())
                    {
                        return;
                    }
                    inElement = true;
                    continue;
                }
                const rttr::property p = TypeRenderer::rawType(t).get_property(segs[i].toStdString());
                if (!p.is_valid())
                {
                    return;
                }
                if (const QString units = hint::readString(p, hint::Units); !units.isEmpty())
                {
                    row.metaUnits = units;
                }
                if (i + 1 < segs.size() || inElement) // (an element's field: only its unit)
                {
                    t = p.get_type();
                    continue;
                }
                row.metaLabel = hint::readString(p, hint::Label);
                row.metaMin = hint::readNumber(p, hint::Min);
                row.metaMax = hint::readNumber(p, hint::Max);
                row.metaStep = hint::readNumber(p, hint::Step);
                if (const auto d = hint::readNumber(p, hint::Decimals))
                {
                    row.metaDecimals = int(*d);
                }
            }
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

        // A value as a combo=… number: arithmetic, bool (0/1) or an enum's integer.
        double comboNumber(const rttr::variant& v, bool* ok)
        {
            *ok = false;
            if (!v.is_valid())
            {
                return 0.0;
            }
            const rttr::type t = TypeRenderer::rawType(v.get_type());
            if (t.is_enumeration())
            {
                *ok = true;
                return double(TypeRenderer::enumBits(v));
            }
            if (t == rttr::type::get<bool>())
            {
                *ok = true;
                return v.to_bool() ? 1.0 : 0.0;
            }
            if (t.is_arithmetic())
            {
                return TypeRenderer::toDouble(v, ok);
            }
            return 0.0;
        }

        // A combo=… number as a value of the field's type (enums travel as their
        // integer, as in setModelData). Invalid when the type isn't a number.
        rttr::variant comboValue(double d, const rttr::type& t)
        {
            if (t.is_enumeration())
            {
                return rttr::variant(static_cast<int64_t>(d));
            }
            if (t == rttr::type::get<bool>())
            {
                return rttr::variant(d != 0.0);
            }
            if (!t.is_arithmetic())
            {
                return rttr::variant();
            }
            const rttr::variant v = bridge::coerce(rttr::variant(d), t);
            return v.get_type() == t ? v : rttr::variant();
        }

        // Where a value is in a combo=… list (-1: not there). With a tolerance: a
        // float field holding 0.1 reads back as 0.100000001.
        int comboIndex(const QVector<double>& combo, double d)
        {
            for (int i = 0; i < combo.size(); ++i)
            {
                if (std::abs(combo[i] - d) <= 1e-6 * std::max(1.0, std::abs(combo[i])))
                {
                    return i;
                }
            }
            return -1;
        }

        // The editor of a combo=… row (told apart from the factory's editors).
        constexpr const char* kPinComboEditor = "rpePinComboEditor";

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
                if (row && (row->missing || waitingForValue(*row, key, *_values)))
                {
                    // Not there right now ("—"), or no value yet ("…"): in the disabled
                    // text colour, so neither reads as a value.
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
                // after pinning) and fall back to the mirrored value's type. Limits:
                // the pin list file's min/max/…, else the property's RTTR hints.
                const rttr::type t = pinLeafType(row, key, *_values);
                if (!t.is_valid())
                {
                    return nullptr;
                }
                if (!row->combo.isEmpty() && comboValue(row->combo.first(), t).is_valid())
                {
                    // combo=…: a list of the values; choosing one commits it.
                    auto* box = new QComboBox(parent);
                    box->setProperty(kPinComboEditor, true);
                    for (double v : row->combo)
                    {
                        // As the cell shows it: an enum's name, true / false, a number.
                        QString label;
                        if (t.is_enumeration())
                        {
                            for (const rttr::variant& ev : t.get_enumeration().get_values())
                            {
                                if (TypeRenderer::enumBits(ev) == static_cast<qint64>(v))
                                {
                                    label = TypeRenderer::toDisplayString(ev);
                                    break;
                                }
                            }
                        }
                        else if (const rttr::variant cv = comboValue(v, t); cv.is_valid())
                        {
                            label = TypeRenderer::toDisplayString(cv);
                        }
                        box->addItem(label.isEmpty() ? QString::number(v) : label, v);
                    }
                    _arm(key);
                    auto* self = const_cast<PinCellDelegate*>(this);
                    QObject::connect(box, QOverload<int>::of(&QComboBox::activated), self, [self, box](int) {
                        emit self->commitData(box);
                        emit self->closeEditor(box);
                    });
                    QTimer::singleShot(0, box, [box] { box->showPopup(); }); // one double-click to choose
                    return box;
                }
                varedit::EditorHints hints;
                hints.min = row->effMin();
                hints.max = row->effMax();
                hints.step = row->step ? row->step : row->metaStep;
                hints.decimals = row->decimals ? row->decimals : row->metaDecimals;
                hints.units = row->metaUnits;
                QWidget* editor = varedit::makeEditor(t, QString(), hints, parent);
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
                if (auto* box = qobject_cast<QComboBox*>(editor); box && box->property(kPinComboEditor).toBool())
                {
                    bool ok = false;
                    const double d = comboNumber(_values->value(key), &ok);
                    const Row* row = _rowAt(index);
                    box->setCurrentIndex(ok && row ? comboIndex(row->combo, d) : -1); // not in the list: none chosen
                    box->setProperty("rpeComboOpening", box->currentIndex());
                    return;
                }
                varedit::setEditorData(editor, _values->value(key));
                varedit::rememberOpeningValue(editor, pinLeafType(_rowAt(index), key, *_values));
            }

            void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override
            {
                TypeUseScope scope;
                const QString key = index.data(PinKeyRole).toString();
                const rttr::type t = pinLeafType(_rowAt(index), key, *_values);
                if (auto* box = qobject_cast<QComboBox*>(editor); box && box->property(kPinComboEditor).toBool())
                {
                    if (box->currentIndex() < 0 || box->currentIndex() == box->property("rpeComboOpening").toInt())
                    {
                        return; // nothing chosen, or the value it opened at
                    }
                    const rttr::variant v = comboValue(box->currentData().toDouble(), t);
                    if (v.is_valid())
                    {
                        _commit(key, v);
                    }
                    return;
                }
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

            // A value cut short by a narrow column: the whole value in the tooltip.
            bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                           const QModelIndex& index) override
            {
                if (event && event->type() == QEvent::ToolTip && index.column() > 0)
                {
                    const QString text = index.data(Qt::DisplayRole).toString();
                    const int room = option.rect.width() - 2 * (view->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, view) + 1);
                    if (!text.isEmpty() && option.fontMetrics.horizontalAdvance(text) > room)
                    {
                        const QString tip = index.data(Qt::ToolTipRole).toString();
                        QToolTip::showText(event->globalPos(), tip.isEmpty() ? text : text + QLatin1Char('\n') + tip, view);
                        return true;
                    }
                }
                return QStyledItemDelegate::helpEvent(event, view, option, index);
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
                    if (nf.pointSizeF() > 0) // a style sheet may size fonts in PIXELS (it's -1 then)
                    {
                        nf.setPointSizeF(nf.pointSizeF() * 0.9);
                    }
                    else if (nf.pixelSize() > 0)
                    {
                        nf.setPixelSize(std::max(1, nf.pixelSize() * 9 / 10));
                    }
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
        _timer->setInterval(kPollMs); // ~30 Hz, same cadence as the browser's mirror poll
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
        _logTimer = new QTimer(this);
        _logTimer->setObjectName(QStringLiteral("pinListLogTimer")); // tests shorten it
        _logTimer->setSingleShot(true);
        _logTimer->setInterval(1000);
        _unconfirmedTimer = new QTimer(this);
        _unconfirmedTimer->setSingleShot(true);
        _unconfirmedTimer->setInterval(1000);
        connect(_unconfirmedTimer, &QTimer::timeout, this, &PinnedPropertiesWidget::_dropUnconfirmed);
        connect(_logTimer, &QTimer::timeout, this, &PinnedPropertiesWidget::_flushLog);
        // Not restarted by every event: a busy folder (logs, temp files) would put
        // the reload off for as long as it stays busy.
        const auto reloadSoon = [this] {
            if (!_reloadTimer->isActive())
            {
                _reloadTimer->start();
            }
        };
        connect(_watcher, &QFileSystemWatcher::fileChanged, this, reloadSoon);
        // The folder too: the file being created, or replaced by a rename.
        connect(_watcher, &QFileSystemWatcher::directoryChanged, this, reloadSoon);
        // Load what was saved last run (view, column split).
        setSettingsGroup(kDefaultGroup);
    }

    PinnedPropertiesWidget::~PinnedPropertiesWidget()
    {
        if (_saveTimer->isActive())
        {
            _saveSettings();
        }
        _releaseChannel(); // or the simulation would mirror these pins for nobody
        removeTypeReleaseHandler(_releaseHandle);
        TypeUseScope scope;
        _lastValues.clear();
        _orphanValues.clear();
        // Destroyed while visible, QWidget's destructor hides it first, and the tree
        // then lays its columns out once more — our members are gone by then.
        _tree->removeEventFilter(this);
        for (QObject* child : findChildren<QObject*>())
        {
            child->disconnect(this);
        }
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
        // The pin list file: open it, choose another, reload, back to the host's.
        _fileButton = new QToolButton(_toolbar);
        _fileButton->setObjectName(QStringLiteral("pinListMenu"));
        _fileButton->setText(QStringLiteral("\u22ef")); // drawn as an icon: _styleFileButton
        _fileButton->setToolTip(tr("Pin list file"));
        _fileButton->setAccessibleName(tr("Pin list file"));
        _fileButton->setAutoRaise(true);
        tl->addWidget(_fileButton);
        connect(_fileButton, &QToolButton::clicked, this, &PinnedPropertiesWidget::_showFileMenu);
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
            const QString closed = _editingKey;
            _editingKey.clear();
            // What arrived meanwhile (or the edit's echo) shows now: nothing is resent.
            const auto row = _rows.constFind(closed);
            if (row != _rows.constEnd())
            {
                _showRowValue(*row);
            }
            if (_viewDirty)
            {
                QMetaObject::invokeMethod(this, [this] { _rebuildView(); }, Qt::QueuedConnection);
            }
        });
        layout->addWidget(_tree, 1);

        // "N lines not found" under the list, with the lines in the tooltip.
        _footer = new QLabel(this);
        _footer->setObjectName(QStringLiteral("pinListFooter"));
        _footer->setStyleSheet(QStringLiteral("padding: 1px 4px;")); // see _styleFooter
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
        if (channel != _channel)
        {
            _releaseChannel();
        }
        _channel = std::move(channel);
        // Targets belong to the producer they came from: the new one sends its own.
        _autoTargets.clear();
        _familyTargets.clear();
        {
            TypeUseScope scope; // the release handler clears it from another thread
            _orphanValues.clear();
        }
        _pushPins();
        _pushRules();
        _syncRows();
        _updateFooter();
        if (_channel)
        {
            // Not shown (a dock that starts closed): slowly until it is.
            _timer->setInterval(isVisible() ? kPollMs : kHiddenPollMs);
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

    QString PinnedPropertiesWidget::Row::label() const
    {
        if (!name.isEmpty())
        {
            return name;
        }
        return !metaLabel.isEmpty() ? metaLabel : field;
    }

    // ── Session pins ─────────────────────────────────────────────────────────────

    QVector<MirrorChannel::PinKey> PinnedPropertiesWidget::pins() const
    {
        QVector<MirrorChannel::PinKey> out;
        out.reserve(_manual.size());
        for (const ManualPin& m : _manual)
        {
            if (!m.waiting)
            {
                out.append(m.key);
            }
        }
        return out;
    }

    int PinnedPropertiesWidget::waitingPinCount() const
    {
        return int(std::count_if(_manual.cbegin(), _manual.cend(), [](const ManualPin& m) { return m.waiting; }));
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
        const MirrorChannel::PinKey key { entity, component, path, rawId };
        for (const ManualPin& m : _manual)
        {
            if (m.key == key)
            {
                return;
            }
        }
        ManualPin m;
        m.key = key;
        m.label = entityLabel;
        m.order = _manualSeq++;
        _manual.append(m);
        _pushPins();
        _pushRules();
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
                _pushRules();
                _syncRows();
                _updateFooter();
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
        _pushRules();
        _syncRows();
        _updateFooter();
    }

    void PinnedPropertiesWidget::_pushPins()
    {
        if (_channel)
        {
            _pinsGeneration = _channel->setPins(pins());
            _channel->setPinValuesPaused(_pinsGeneration, !isVisible());
        }
    }

    void PinnedPropertiesWidget::_releaseChannel()
    {
        if (_channel)
        {
            _channel->releasePins(_pinsGeneration, _rulesGeneration);
        }
    }

    void PinnedPropertiesWidget::_pushRules()
    {
        // A session pin's "family": the entities that have its component (by the
        // same exact-or-similar name match as the file's lines) and field. Watched
        // only — that's how a replacement entity is recognised (see
        // _followReplacements). A pair pin has no name to match: it never follows.
        QVector<MirrorChannel::AutoPinRule> family;
        for (ManualPin& m : _manual)
        {
            m.family = -1;
            if (m.key.rawId != 0)
            {
                continue;
            }
            MirrorChannel::AutoPinRule r { scopedLeaf(m.key.component), m.key.path, QString() };
            r.watchOnly = true;
            int i = family.indexOf(r);
            if (i < 0)
            {
                i = family.size();
                family.append(r);
            }
            m.family = i;
        }
        if (family != _familyRules)
        {
            _familyRules = family;
            _familyTargets.clear();
        }
        if (!_channel)
        {
            _targetsPending = false;
            return;
        }
        _rulesGeneration = _channel->setAutoPins(_rules + _familyRules);
        _targetsPending = true; // the "not found" lines wait for its answer
    }

    void PinnedPropertiesWidget::_takeTargets(const QVector<MirrorChannel::AutoPinTarget>& targets)
    {
        QVector<MirrorChannel::AutoPinTarget> file;
        QHash<int, QVector<MirrorChannel::AutoPinTarget>> family;
        const int n = _rules.size();
        for (const MirrorChannel::AutoPinTarget& t : targets)
        {
            if (t.rule < 0)
            {
                continue;
            }
            if (t.rule < n)
            {
                file.append(t);
            }
            else
            {
                family[t.rule - n].append(t);
            }
        }
        _autoTargets = file;
        _familyTargets = family;
        _targetsPending = false;
    }

    bool PinnedPropertiesWidget::_followReplacements()
    {
        // A live session pin notes which entities had its component when it was
        // taken. When its entity goes, it waits; the first answer from the
        // simulation that lists an entity it didn't know — one created since — gives
        // it that entity (the newest if several came at once). A plugin removing one
        // aircraft and inserting another, with another name and model number, keeps
        // the pin.
        bool changed = false;
        for (ManualPin& m : _manual)
        {
            if (m.family < 0)
            {
                continue;
            }
            const QVector<MirrorChannel::AutoPinTarget> fam = _familyTargets.value(m.family);
            if (!m.waiting)
            {
                if (!m.knownSet)
                {
                    m.known.clear();
                    for (const MirrorChannel::AutoPinTarget& t : fam)
                    {
                        m.known.insert(t.key.entity);
                    }
                    m.known.insert(m.key.entity);
                    m.knownSet = true;
                }
                continue;
            }
            const MirrorChannel::AutoPinTarget* best = nullptr;
            for (const MirrorChannel::AutoPinTarget& t : fam)
            {
                if (!m.known.contains(t.key.entity) && (!best || t.key.entity > best->key.entity))
                {
                    best = &t;
                }
            }
            if (!best)
            {
                continue;
            }
            m.key.entity = best->key.entity;
            m.key.component = best->key.component;
            m.label = best->entityLabel;
            m.waiting = false;
            m.known.clear();
            for (const MirrorChannel::AutoPinTarget& t : fam)
            {
                m.known.insert(t.key.entity);
            }
            m.knownSet = true;
            changed = true;
        }
        if (!changed)
        {
            return false;
        }
        // Two pins may have landed on the same field: keep the first.
        for (int i = 0; i < _manual.size(); ++i)
        {
            for (int j = _manual.size() - 1; j > i; --j)
            {
                if (!_manual[i].waiting && !_manual[j].waiting && _manual[i].key == _manual[j].key)
                {
                    _manual.removeAt(j);
                }
            }
        }
        _pushPins();
        _pushRules();
        return true;
    }

    // ── Pin list file ────────────────────────────────────────────────────────────

    namespace
    {
        // "min = 0  max=1" → "min=0 max=1"; "combo=0, 1" → "combo=0,1".
        QString tightenOptions(QString opts)
        {
            for (QChar& c : opts)
            {
                if (c.isSpace())
                {
                    c = QLatin1Char(' '); // a tab between options (aligned in an editor)
                }
            }
            for (const QChar sep : { QLatin1Char('='), QLatin1Char(',') })
            {
                for (int k = opts.indexOf(sep); k >= 0; k = opts.indexOf(sep, k + 1))
                {
                    while (k > 0 && opts[k - 1].isSpace())
                    {
                        opts.remove(--k, 1);
                    }
                    while (k + 1 < opts.size() && opts[k + 1].isSpace())
                    {
                        opts.remove(k + 1, 1);
                    }
                }
            }
            return opts;
        }

        // True if every word is key=value: a second column like that is the options.
        bool looksLikeOptions(const QString& column)
        {
            const QStringList words = tightenOptions(column).split(QLatin1Char(' '), Qt::SkipEmptyParts);
            return !words.isEmpty() && std::all_of(words.cbegin(), words.cend(), [](const QString& w) { return w.indexOf(QLatin1Char('=')) > 0; });
        }

        // "gear[0].load" → "gear.[0].load" (the property-grid path syntax).
        QString dottedIndexes(const QString& field)
        {
            QString out;
            out.reserve(field.size() + 4);
            for (int i = 0; i < field.size(); ++i)
            {
                if (field[i] == QLatin1Char('[') && i > 0 && field[i - 1] != QLatin1Char('.'))
                {
                    out += QLatin1Char('.');
                }
                out += field[i];
            }
            return out;
        }
    } // namespace

    PinnedPropertiesWidget::PinList PinnedPropertiesWidget::parsePinList(const QString& text)
    {
        PinList out;
        QString group;
        QString blockComponent; // from the last "@ Component" line ("" = none)
        const QStringList lines = text.split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i)
        {
            QString line = lines[i];
            if (i == 0 && line.startsWith(QChar(0xFEFF)))
            {
                line.remove(0, 1); // a byte order mark (Notepad may write one)
            }
            // A comment: '#' at the start, or after a space and followed by a space
            // (or the end) — so "Engine #1" stays a name.
            for (int c = 0; c < line.size(); ++c)
            {
                if (line[c] != QLatin1Char('#'))
                {
                    continue;
                }
                const bool atStart = line.left(c).trimmed().isEmpty();
                const bool spaced = c > 0 && line[c - 1].isSpace() && (c + 1 == line.size() || line[c + 1].isSpace());
                if (atStart || spaced)
                {
                    line.truncate(c);
                    break;
                }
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
            if (line.startsWith(QLatin1Char('@')))
            {
                const QString comp = line.mid(1).trimmed();
                const bool bad = std::any_of(comp.cbegin(), comp.cend(), [](QChar ch) {
                    return ch.isSpace() || ch == QLatin1Char('|') || ch == QLatin1Char('.');
                });
                if (!bad)
                {
                    blockComponent = comp; // a bare "@" ends the block
                    continue;
                }
                PinListEntry e;
                e.line = i + 1;
                e.text = line;
                e.group = group;
                e.error = tr("not \"@ Component\"");
                out.entries.append(e);
                blockComponent.clear(); // its lines would name the wrong component
                continue;
            }
            PinListEntry e;
            e.line = i + 1;
            e.text = line;
            e.group = group;
            const QStringList parts = line.split(QLatin1Char('|'));
            const QString target = parts[0].trimmed();
            const int dot = target.indexOf(QLatin1Char('.'));
            // Under "@ Component" the line names the field; unless its first part is
            // that component (a line pasted from "Copy line for pin list"). "@ *"
            // matches any first part, so there every line is a field ("gear.load").
            const bool anyComponent = std::all_of(blockComponent.cbegin(), blockComponent.cend(), [](QChar ch) {
                return ch == QLatin1Char('*') || ch == QLatin1Char('?');
            });
            if (!blockComponent.isEmpty()
                && (dot <= 0 || anyComponent || !MirrorChannel::AutoPinRule::matches(blockComponent, target.left(dot).trimmed())))
            {
                e.component = blockComponent;
                e.field = target;
            }
            else if (dot > 0)
            {
                e.component = target.left(dot).trimmed();
                e.field = target.mid(dot + 1).trimmed();
            }
            e.field = dottedIndexes(e.field);
            const bool spaces = std::any_of(target.cbegin(), target.cend(), [](QChar ch) { return ch.isSpace(); });
            if (e.component.isEmpty() || e.field.isEmpty() || spaces)
            {
                e.error = blockComponent.isEmpty() ? tr("not Component.field") : tr("not a field");
            }
            else if (parts.size() > 3)
            {
                e.error = tr("too many '|' columns");
            }
            // Two columns: the second is the options if it reads like them.
            QString optionsColumn;
            if (parts.size() == 2 && looksLikeOptions(parts[1]))
            {
                optionsColumn = parts[1];
            }
            else
            {
                if (parts.size() > 1)
                {
                    e.name = parts[1].trimmed();
                }
                if (parts.size() > 2)
                {
                    optionsColumn = parts[2];
                }
            }
            if (e.error.isEmpty() && !optionsColumn.trimmed().isEmpty())
            {
                // "min=0 max=100" — spaces around '=' allowed, a decimal comma too.
                const QString opts = tightenOptions(optionsColumn);
                const auto number = [](QString value, bool decimalComma, bool* ok) {
                    if (decimalComma)
                    {
                        value.replace(QLatin1Char(','), QLatin1Char('.'));
                    }
                    const double v = QLocale::c().toDouble(value, ok);
                    *ok = *ok && std::isfinite(v); // no nan / inf
                    return v;
                };
                for (const QString& tok : opts.split(QLatin1Char(' '), Qt::SkipEmptyParts))
                {
                    const int eq = tok.indexOf(QLatin1Char('='));
                    const QString key = eq > 0 ? tok.left(eq).trimmed().toLower() : QString();
                    const QString value = eq > 0 ? tok.mid(eq + 1).trimmed() : QString();
                    if (key == QLatin1String("combo"))
                    {
                        // combo=0,1,2: the values, comma-separated (so no decimal comma).
                        e.combo.clear();
                        for (const QString& item : value.split(QLatin1Char(','), Qt::KeepEmptyParts))
                        {
                            bool ok = false;
                            const double v = number(item, false, &ok);
                            if (!ok)
                            {
                                e.error = item.isEmpty() ? tr("combo needs values: combo=0,1,2")
                                                         : tr("can't read \"%1\" in combo (write combo=0,1,2)").arg(item);
                                break;
                            }
                            if (!e.combo.contains(v))
                            {
                                e.combo.append(v);
                            }
                        }
                        if (!e.error.isEmpty())
                        {
                            break;
                        }
                        continue;
                    }
                    bool ok = false;
                    const double v = number(value, true, &ok);
                    if (key.isEmpty() || !ok)
                    {
                        e.error = tr("can't read \"%1\" (write min=0 max=100)").arg(tok.trimmed());
                        break;
                    }
                    if (key == QLatin1String("min"))
                    {
                        e.min = v;
                    }
                    else if (key == QLatin1String("max"))
                    {
                        e.max = v;
                    }
                    else if (key == QLatin1String("step"))
                    {
                        e.step = v;
                    }
                    else if (key == QLatin1String("decimals") || key == QLatin1String("precision"))
                    {
                        e.decimals = static_cast<int>(std::clamp(v, 0.0, 15.0)); // clamp before the cast
                    }
                    else
                    {
                        e.error = tr("unknown \"%1\" (min, max, step, decimals, precision or combo)").arg(key);
                        break;
                    }
                }
                if (e.error.isEmpty() && e.min && e.max && *e.min > *e.max)
                {
                    e.error = tr("min is above max");
                }
            }
            if (!e.error.isEmpty())
            {
                e.combo.clear();
            }
            e.valid = e.error.isEmpty();
            out.entries.append(e);
        }
        return out;
    }

    QString PinnedPropertiesWidget::pinListLine(const QString& component, const QString& path)
    {
        return scopedLeaf(component) + QLatin1Char('.') + path;
    }

    void PinnedPropertiesWidget::setPinListFile(const QString& path)
    {
        _defaultPinListPath = path.isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(path));
        _usePinListPath();
    }

    void PinnedPropertiesWidget::setUserPinListFile(const QString& path)
    {
        const QString clean = path.isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(path));
        if (clean == _userPinListPath)
        {
            return;
        }
        _userPinListPath = clean;
        _scheduleSave();
        _usePinListPath();
    }

    void PinnedPropertiesWidget::_usePinListPath()
    {
        const QString path = _userPinListPath.isEmpty() ? _defaultPinListPath : _userPinListPath;
        if (path == _pinListPath)
        {
            return;
        }
        _pinListPath = path;
        if (!_watcher->files().isEmpty())
        {
            _watcher->removePaths(_watcher->files());
        }
        if (!_watcher->directories().isEmpty())
        {
            _watcher->removePaths(_watcher->directories());
        }
        reloadPinList();
        _updateFooter(); // another file that reads the same (or is missing too) changes nothing else
        emit pinListChanged();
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
                for (int k = 0; k < _rules.size() && rule < 0; ++k)
                {
                    if (_rules[k].component == e.component && _rules[k].field == e.field && _rules[k].entity.isEmpty())
                    {
                        rule = k;
                    }
                }
                if (rule < 0)
                {
                    rule = _rules.size();
                    _rules.append(MirrorChannel::AutoPinRule { e.component, e.field, QString() });
                }
                // The most decimals any of its lines asks for: the producer sends a
                // value again when it changes at that precision.
                if (e.decimals)
                {
                    _rules[rule].decimals = std::max(_rules[rule].decimals, *e.decimals);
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
        }
        _syncRows(); // names, groups or limits may have changed too
        _updateFooter();
        emit pinListChanged();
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
        // While the producer hasn't answered the last rule list (any pin, unpin or
        // save sends one) a rule keeps what its last answer said, so the footer
        // doesn't flicker; a rule it hasn't answered yet counts as found.
        const auto ruleKey = [](const MirrorChannel::AutoPinRule& r) {
            return r.component + QChar(0x1f) + r.field + QChar(0x1f) + r.entity;
        };
        const bool resolved = _channel && !_targetsPending;
        if (resolved)
        {
            _lastNotFoundRules.clear();
            for (int r = 0; r < _rules.size(); ++r)
            {
                if (!found[r])
                {
                    _lastNotFoundRules.insert(ruleKey(_rules[r]));
                }
            }
        }
        for (int i = 0; i < _pinList.entries.size(); ++i)
        {
            const int rule = _entryRule.value(i, -1);
            const bool notFound = rule >= 0
                && (resolved ? !found[rule] : (_channel && _lastNotFoundRules.contains(ruleKey(_rules[rule]))));
            if (rule < 0 || notFound)
            {
                out.append(_pinList.entries[i]);
            }
        }
        return out;
    }

    void PinnedPropertiesWidget::_noteLogState()
    {
        LogState now;
        now.path = _pinListPath;
        now.isDefault = !_pinListPath.isEmpty() && _pinListPath == _defaultPinListPath;
        now.fileOk = _pinListFileOk;
        now.entries = _pinList.entries;
        for (const PinListEntry& e : unmatchedPinListLines())
        {
            if (e.valid)
            {
                now.unmatched.append(e.line);
            }
        }
        if (now == _logPending && (_logTimer->isActive() || (_loggedOnce && now == _logged)))
        {
            return; // nothing new (polls call this all the time)
        }
        _logPending = now;
        if (!isVisible())
        {
            _logWaitsForShow = true; // a closed dock: logged when it's shown
            return;
        }
        _logTimer->start(); // restart: log it once it has stayed like this a moment
    }

    void PinnedPropertiesWidget::_flushLog()
    {
        if (!isVisible())
        {
            _logWaitsForShow = true;
            return;
        }
        const LogState now = _logPending; // a copy: the host's handler may run events that change it
        const LogState last = _logged;
        const bool first = !_loggedOnce;
        _logged = now;
        _loggedOnce = true;
        if (!first && now == last)
        {
            return;
        }
        const char* cat = "rpe.pinlist";
        const QString path = QDir::toNativeSeparators(now.path);
        const QString name = QFileInfo(now.path).fileName();
        const bool pathChanged = first || now.path != last.path;
        const auto lines = [](int n) { return n == 1 ? QStringLiteral("1 line") : QStringLiteral("%1 lines").arg(n); };
        if (now.path.isEmpty())
        {
            if (pathChanged && !first)
            {
                rpe::log(LogLevel::Info, cat, QStringLiteral("no pin list file"));
            }
            return;
        }
        if (!now.fileOk)
        {
            if (pathChanged || last.fileOk)
            {
                rpe::log(LogLevel::Warning, cat, QStringLiteral("can't read the pin list file %1: it shows nothing until it can be read").arg(path));
            }
            return;
        }
        const bool recovered = !pathChanged && !last.fileOk;
        if (pathChanged || recovered || now.entries != last.entries)
        {
            QVector<const PinListEntry*> bad;
            for (const PinListEntry& e : now.entries)
            {
                if (!e.valid)
                {
                    bad.append(&e);
                }
            }
            QString read = QStringLiteral("%1 read").arg(lines(now.entries.size()));
            if (!bad.isEmpty())
            {
                read += QStringLiteral(", %1 malformed (they show nothing)").arg(bad.size());
            }
            // One line. The whole path when the file is new, not the host's, or just
            // came back; the host's file read again goes by its name.
            QString text;
            if (pathChanged)
            {
                text = QStringLiteral("pin list file %1: %2").arg(path, read);
            }
            else if (recovered)
            {
                text = QStringLiteral("the pin list file can be read again: %1: %2").arg(path, read);
            }
            else
            {
                text = QStringLiteral("%1: %2").arg(now.isDefault ? name : path, read);
            }
            rpe::log(bad.isEmpty() ? LogLevel::Info : LogLevel::Warning, cat, text);
            constexpr int kMaxLines = 20; // a file that's all wrong doesn't flood the log
            for (int i = 0; i < bad.size() && i < kMaxLines; ++i)
            {
                rpe::log(LogLevel::Warning, cat, QStringLiteral("%1:%2: %3 (%4)").arg(name).arg(bad[i]->line).arg(bad[i]->text, bad[i]->error));
            }
            if (bad.size() > kMaxLines)
            {
                rpe::log(LogLevel::Warning, cat, QStringLiteral("%1: \u2026and %2 more malformed").arg(name).arg(bad.size() - kMaxLines));
            }
        }
        // Lines that show nothing (no entity has that component / field now): trace
        // only. Entities come and go, so some lines always show nothing for a while.
        for (int line : now.unmatched)
        {
            if (!pathChanged && last.unmatched.contains(line) && now.entries == last.entries)
            {
                continue; // already said
            }
            for (const PinListEntry& e : now.entries)
            {
                if (e.line == line)
                {
                    rpe::log(LogLevel::Trace, cat, QStringLiteral("%1:%2: %3 shows nothing (no entity has it now)").arg(name).arg(line).arg(e.text));
                    break;
                }
            }
        }
    }

    void PinnedPropertiesWidget::_updateFooter()
    {
        _noteLogState();
        // What needs fixing (no file, malformed lines) in the normal text colour;
        // lines no entity has now, and session pins waiting, dimmed: with entities
        // coming and going they're often there and aren't a fault.
        QStringList fix;
        QStringList quiet;
        QStringList tip;
        if (!_pinListPath.isEmpty())
        {
            tip << QDir::toNativeSeparators(_pinListPath);
            if (!_pinListFileOk)
            {
                fix << tr("Pin list file not found");
            }
            else
            {
                int malformed = 0;
                int absent = 0;
                const QVector<PinListEntry> missing = unmatchedPinListLines();
                constexpr int kMaxTipLines = 25; // hundreds of lines: a tooltip taller than the screen
                for (const PinListEntry& e : missing)
                {
                    ++(e.valid ? absent : malformed);
                    if (malformed + absent <= kMaxTipLines)
                    {
                        tip << (e.valid ? tr("Line %1: %2").arg(e.line).arg(e.text)
                                        : tr("Line %1: %2  (%3)").arg(e.line).arg(e.text, e.error));
                    }
                }
                if (missing.size() > kMaxTipLines)
                {
                    tip << tr("\u2026and %1 more").arg(missing.size() - kMaxTipLines);
                }
                if (malformed > 0)
                {
                    fix << (malformed == 1 ? tr("1 malformed line") : tr("%1 malformed lines").arg(malformed));
                }
                if (absent > 0)
                {
                    quiet << (absent == 1 ? tr("1 line not found") : tr("%1 lines not found").arg(absent));
                }
            }
        }
        const int waiting = waitingPinCount();
        if (waiting > 0)
        {
            quiet << (waiting == 1 ? tr("1 session pin waiting for its entity") : tr("%1 session pins waiting for their entity").arg(waiting));
            tip << tr("A session pin whose entity was deleted moves to the next entity created with the same kind of component.");
        }
        if (fix.isEmpty() && quiet.isEmpty())
        {
            _footer->hide();
            return;
        }
        const bool dim = fix.isEmpty();
        if (_footer->property("rpeDim").toBool() != dim || _footer->styleSheet().isEmpty())
        {
            _footer->setProperty("rpeDim", dim);
            _styleFooter();
        }
        _footer->setText((fix + quiet).join(QStringLiteral(" \u00b7 ")));
        _footer->setToolTip(tip.join(QLatin1Char('\n')));
        _footer->show();
    }

    void PinnedPropertiesWidget::_styleFooter()
    {
        QString css = QStringLiteral("padding: 1px 4px;");
        if (_footer->property("rpeDim").toBool())
        {
            const QPalette& pal = palette();
            const QColor c = mix(pal.color(QPalette::Window), pal.color(QPalette::WindowText), 0.55);
            css += QStringLiteral(" color: %1;").arg(c.name());
        }
        _footer->setStyleSheet(css);
    }

    // The "more" button's three dots, drawn (U+22EF is a few pixels in most fonts).
    void PinnedPropertiesWidget::_styleFileButton()
    {
        const int h = qMax(12, fontMetrics().height());
        const qreal dpr = devicePixelRatioF();
        QPixmap pm(QSize(h, h) * dpr);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(_fileButton->palette().color(QPalette::ButtonText));
            const qreal d = qMax<qreal>(2.5, h / 5.5); // dot diameter
            const qreal gap = d * 0.9;
            const qreal x0 = (h - (3 * d + 2 * gap)) / 2.0;
            for (int i = 0; i < 3; ++i)
            {
                p.drawEllipse(QRectF(x0 + i * (d + gap), (h - d) / 2.0, d, d));
            }
        }
        _fileButton->setIcon(QIcon(pm));
        _fileButton->setIconSize(QSize(h, h));
    }

    void PinnedPropertiesWidget::showEvent(QShowEvent* event)
    {
        QWidget::showEvent(event);
        _styleFileButton(); // polished now: the style sheet's colours are in
        if (_timer->interval() != kPollMs)
        {
            _timer->setInterval(kPollMs);
            pollNow(); // catch up at once
        }
        _pauseValues(false);
        if (_logWaitsForShow)
        {
            _logWaitsForShow = false;
            _logTimer->start(); // only what changed since it was last logged
        }
    }

    void PinnedPropertiesWidget::hideEvent(QHideEvent* event)
    {
        QWidget::hideEvent(event);
        // Hidden (a closed dock, another tab): nothing to show, so poll slowly — what
        // the rows are is still followed — and leave the values alone meanwhile.
        _timer->setInterval(kHiddenPollMs);
        _pauseValues(true);
    }

    void PinnedPropertiesWidget::_pauseValues(bool paused)
    {
        _unconfirmedTimer->stop();
        _unconfirmed.clear();
        if (!_channel)
        {
            return;
        }
        _channel->setPinValuesPaused(_pinsGeneration, paused);
        if (!paused)
        {
            // The values shown are from before; the simulation sends every one again,
            // within a frame. What it doesn't (it isn't running) isn't known.
            for (auto it = _rows.cbegin(); it != _rows.cend(); ++it)
            {
                if (it->missing || it->text != placeholderText())
                {
                    _unconfirmed.insert(it.key());
                }
            }
            _unconfirmedTimer->start();
        }
    }

    void PinnedPropertiesWidget::_dropUnconfirmed()
    {
        TypeUseScope scope; // _lastValues may hold a plugin's values
        const QSet<QString> keys = _unconfirmed;
        _unconfirmed.clear();
        for (const QString& k : keys)
        {
            const auto row = _rows.find(k);
            if (row == _rows.end() || k == _editingKey)
            {
                continue;
            }
            _lastValues.remove(k);
            row->missing = false;
            row->text = placeholderText();
            row->suffix.clear();
            _showRowValue(*row);
        }
    }

    void PinnedPropertiesWidget::changeEvent(QEvent* event)
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange)
        {
            if (_fileButton)
            {
                _styleFileButton();
            }
            if (_footer)
            {
                _styleFooter();
            }
        }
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

    void PinnedPropertiesWidget::_showFileMenu()
    {
        QMenu menu(this);
        QAction* open = menu.addAction(tr("Open in editor"));
        open->setEnabled(QFileInfo::exists(_pinListPath));
        connect(open, &QAction::triggered, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(_pinListPath)); });
        connect(menu.addAction(tr("Choose file\u2026")), &QAction::triggered, this, [this] {
            const QString start = _pinListPath.isEmpty() ? QString() : QFileInfo(_pinListPath).absolutePath();
            const QString f = QFileDialog::getOpenFileName(this, tr("Choose pin list file"), start,
                                                           tr("Pin list (*.txt);;All files (*)"));
            if (!f.isEmpty())
            {
                setUserPinListFile(f);
            }
        });
        QAction* reload = menu.addAction(tr("Reload"));
        reload->setEnabled(!_pinListPath.isEmpty());
        connect(reload, &QAction::triggered, this, &PinnedPropertiesWidget::reloadPinList);
        QAction* def = menu.addAction(tr("Use default"));
        def->setEnabled(!_userPinListPath.isEmpty());
        def->setToolTip(_defaultPinListPath.isEmpty() ? tr("No file") : QDir::toNativeSeparators(_defaultPinListPath));
        connect(def, &QAction::triggered, this, [this] { setUserPinListFile(QString()); });
        menu.addSeparator();
        QAction* where = menu.addAction(_pinListPath.isEmpty() ? tr("No pin list file") : QDir::toNativeSeparators(_pinListPath));
        where->setEnabled(false);
        menu.setToolTipsVisible(true);
        menu.exec(_fileButton->mapToGlobal(QPoint(0, _fileButton->height())));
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
        readLeafMetadata(row.key, row);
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
        const auto clearFileAttrs = [](Row& r) {
            r.rule = -1;
            r.line = 0;
            r.group.clear();
            r.name.clear();
            r.min = r.max = r.step = std::nullopt;
            r.decimals = std::nullopt;
            r.combo.clear();
        };
        // Session pins (not the ones waiting for a replacement).
        for (const ManualPin& m : _manual)
        {
            if (m.waiting)
            {
                continue;
            }
            const QString k = _key(m.key);
            Row r = _rows.value(k);
            if (!_rows.contains(k))
            {
                r.key = m.key;
                _initRow(r);
            }
            r.entityLabel = m.label;
            r.manualOrder = m.order;
            clearFileAttrs(r);
            next.insert(k, r);
        }
        // The pin list file's targets (a field pinned both ways shows once, as the
        // file's), with the name, group and limits of the field's first line.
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
            const int entry = _entryRule.indexOf(t.rule);
            if (entry >= 0)
            {
                const PinListEntry& e = _pinList.entries[entry];
                it->line = e.line;
                it->group = e.group;
                it->name = e.name;
                it->min = e.min;
                it->max = e.max;
                it->step = e.step;
                it->decimals = e.decimals;
                it->combo = e.combo;
            }
        }

        bool changed = next.size() != _rows.size();
        for (auto it = next.cbegin(); !changed && it != next.cend(); ++it)
        {
            const auto old = _rows.constFind(it.key());
            changed = old == _rows.constEnd() || old->rule != it->rule || old->manualOrder != it->manualOrder
                || old->entityLabel != it->entityLabel || old->line != it->line || old->group != it->group
                || old->name != it->name || old->min != it->min || old->max != it->max || old->combo != it->combo
                || old->key.rawId != it->key.rawId;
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
                    _orphanValues.insert(it.key(), it.value()); // its row may come with the next targets
                    continue;
                }
                _takeValue(it.key(), *row, it.value());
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
        item->setText(col, row.shown());
        QString tip = row.readOnly;
        if (waitingForValue(row, k, _lastValues))
        {
            tip = tr("No value yet: it shows when the simulation sends one.") + (tip.isEmpty() ? QString() : QLatin1Char('\n') + tip);
        }
        if (row.missing)
        {
            tip = tr("Not there right now \u2014 an index past the end, or a key that's gone. "
                     "It shows again when it's back.");
        }
        // Outside its min / max (the pin list file's, else the RTTR hints): red.
        QBrush fg;
        const std::optional<double> lo = row.effMin();
        const std::optional<double> hi = row.effMax();
        if (!row.missing && !row.whole && (lo || hi))
        {
            const rttr::variant v = _lastValues.value(k);
            if (v.is_valid() && TypeRenderer::rawType(v.get_type()).is_arithmetic())
            {
                bool ok = false;
                const double d = TypeRenderer::toDouble(v, &ok);
                if (ok && ((lo && d < *lo) || (hi && d > *hi)))
                {
                    fg = QBrush(QColor(0xE5, 0x48, 0x4D));
                    const QString range = QStringLiteral("%1 \u2026 %2")
                                              .arg(lo ? QString::number(*lo) : QStringLiteral("\u2212\u221e"),
                                                   hi ? QString::number(*hi) : QStringLiteral("\u221e"));
                    tip = tr("Out of range (%1)").arg(range) + (tip.isEmpty() ? QString() : QLatin1Char('\n') + tip);
                }
            }
        }
        if (!row.missing && !row.whole && !row.combo.isEmpty() && fg.style() == Qt::NoBrush)
        {
            const rttr::variant v = _lastValues.value(k);
            bool ok = false;
            const double d = v.is_valid() ? comboNumber(v, &ok) : 0.0;
            if (ok && comboIndex(row.combo, d) < 0)
            {
                fg = QBrush(QColor(0xE5, 0x48, 0x4D));
                QStringList values;
                for (double c : row.combo)
                {
                    values << QString::number(c);
                }
                tip = tr("Not one of %1").arg(values.join(QStringLiteral(", "))) + (tip.isEmpty() ? QString() : QLatin1Char('\n') + tip);
            }
        }
        item->setForeground(col, fg);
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
        if (f != item->flags())
        {
            item->setFlags(f); // (always repaints the whole row, so only on a change)
        }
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
        // The selected row (by its pin), to select again: the tree is rebuilt whenever
        // a target comes or goes, which must not take the row you're on away from you.
        QStringList selected; // the clicked cell's pin first, then the row's others
        int selectedColumn = -1;
        if (QTreeWidgetItem* cur = _tree->currentItem(); cur && cur->isSelected())
        {
            selectedColumn = _tree->currentColumn();
            for (int c = 1; c < _tree->columnCount(); ++c)
            {
                const QString k = cur->data(c, PinKeyRole).toString();
                if (!k.isEmpty())
                {
                    c == selectedColumn ? selected.prepend(k) : selected.append(k);
                }
            }
        }
        _updating = true;
        _tree->clear();
        _cells.clear();

        // Order: the file's rows in file order (a line's rows where its first line
        // is), the session pins after them in pinning order. Groups: the file's
        // [Title]s where they first come; rows with no group before them; the
        // Session group last. Entities by name.
        const auto sortKey = [](const Row& r) { return r.rule >= 0 ? r.rule : 1000000 + r.manualOrder; };
        const auto groupOf = [](const Row& r) { return r.rule >= 0 ? r.group : kSessionGroup; };
        // One line of the list per file line (whatever component version each
        // entity has), or per session pin's component + path.
        const auto slotOf = [](const Row& r) {
            return r.rule >= 0 ? QStringLiteral("r%1").arg(r.rule) : QStringLiteral("s|%1|%2").arg(r.key.component, r.key.path);
        };
        const auto groupTitle = [this](const QString& g) { return g == kSessionGroup ? tr("Session") : g; };
        std::map<QPair<QString, qulonglong>, QVector<const Row*>, bool (*)(const QPair<QString, qulonglong>&, const QPair<QString, qulonglong>&)>
            byEntity(entityLess);
        for (const Row& r : _rows)
        {
            byEntity[{ r.entityLabel, r.key.entity }].append(&r);
        }
        using Group = QPair<QString, QVector<const Row*>>; // group key, rows
        const auto groupRows = [&](QVector<const Row*> rows) {
            std::stable_sort(rows.begin(), rows.end(), [&](const Row* a, const Row* b) {
                return sortKey(*a) != sortKey(*b) ? sortKey(*a) < sortKey(*b) : a->key.path < b->key.path;
            });
            QVector<Group> groups;
            for (const Row* r : rows)
            {
                const QString g = groupOf(*r);
                auto it = std::find_if(groups.begin(), groups.end(), [&](const Group& x) { return x.first == g; });
                if (it == groups.end())
                {
                    groups.append({ g, { r } });
                }
                else
                {
                    it->second.append(r);
                }
            }
            // No group first, Session last; the rest in the order they came.
            std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
                const auto rank = [](const QString& g) { return g.isEmpty() ? 0 : (g == kSessionGroup ? 2 : 1); };
                return rank(a.first) < rank(b.first);
            });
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
        // The field's tooltip: which entity / component / path, and where in the
        // pin list file it comes from.
        const auto fieldTip = [&](const Row& r, bool withEntity) {
            QString tip = withEntity ? QStringLiteral("#%1  %2.%3").arg(r.key.entity).arg(r.key.component, r.key.path)
                                     : QStringLiteral("%1.%2").arg(r.key.component, r.key.path);
            if (r.rule >= 0 && r.line > 0)
            {
                tip += QLatin1Char('\n') + tr("From the pin list file, line %1").arg(r.line);
            }
            else if (r.manualOrder >= 0)
            {
                tip += QLatin1Char('\n') + tr("Session pin (until the app closes)");
            }
            return tip;
        };
        const auto makeField = [&](QTreeWidgetItem* parent, const Row& r, bool withEntity) {
            auto* it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(_tree);
            it->setText(0, r.label());
            it->setToolTip(0, fieldTip(r, withEntity));
            it->setData(0, PinKindRole, FieldRow);
            it->setData(0, PinRuleRole, r.rule >= 0);
            it->setData(0, PinPropRole, r.compLabel + QLatin1Char('.') + r.field);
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
                    QTreeWidgetItem* parent = eItem;
                    if (!g.first.isEmpty())
                    {
                        parent = makeGroup(eItem, ComponentGroup, groupTitle(g.first), groupTitle(g.first),
                                           QStringLiteral("g|%1|%2").arg(label, g.first), QString());
                    }
                    for (const Row* r : g.second)
                    {
                        placeValue(makeField(parent, *r, true), 1, *r);
                    }
                }
            }
        }
        else
        {
            // One value column per entity; one row per file line / session field.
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
            for (const Group& g : groupRows(all))
            {
                QTreeWidgetItem* parent = nullptr;
                if (!g.first.isEmpty())
                {
                    parent = makeGroup(nullptr, ComponentGroup, groupTitle(g.first), groupTitle(g.first),
                                       QStringLiteral("g||") + g.first, QString());
                }
                QVector<QString> lineKeys;
                QHash<QString, QHash<qulonglong, const Row*>> bySlot;
                for (const Row* r : g.second)
                {
                    const QString s = slotOf(*r);
                    if (!bySlot.contains(s))
                    {
                        lineKeys.append(s);
                    }
                    bySlot[s].insert(r->key.entity, r);
                }
                for (const QString& s : lineKeys)
                {
                    const QHash<qulonglong, const Row*>& cells = bySlot[s];
                    const Row* first = nullptr;
                    for (const auto& e : entities)
                    {
                        if (const Row* r = cells.value(e.second))
                        {
                            first = r;
                            break;
                        }
                    }
                    QTreeWidgetItem* fItem = makeField(parent, *first, false);
                    bool anyRule = false;
                    for (int i = 0; i < entities.size(); ++i)
                    {
                        if (const Row* r = cells.value(entities[i].second))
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
        for (const QString& k : std::as_const(selected))
        {
            const auto cell = _cells.constFind(k);
            if (cell != _cells.constEnd())
            {
                // Its value cell if that's where you were (columns move with entities).
                _tree->setCurrentItem(cell->first, selectedColumn > 0 ? cell->second : 0);
                break;
            }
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
                // A match inside a closed group would stay out of sight: open while
                // filtering, back to how the user left it when the filter goes.
                const bool closed = _collapsed.contains(it->data(0, PinGroupRole).toString());
                it->setExpanded(!closed || (any && !text.isEmpty()));
            }
            it->setHidden(!show);
            return show;
        };
        const bool was = _updating;
        _updating = true; // opening for the filter isn't the user opening it
        for (int i = 0; i < _tree->topLevelItemCount(); ++i)
        {
            apply(_tree->topLevelItem(i), false);
        }
        _updating = was;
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
        // A session pin whose target is gone — the entity was destroyed or the
        // component removed — waits for a replacement entity (a pair pin can't
        // follow: it goes). The file's rows go by themselves: the lines stop
        // resolving to them.
        bool pinsChanged = false;
        for (const auto& k : _channel->pollDeadPins())
        {
            for (int i = 0; i < _manual.size(); ++i)
            {
                if (_manual[i].waiting || !(_manual[i].key == k))
                {
                    continue;
                }
                if (_manual[i].family >= 0)
                {
                    _manual[i].waiting = true;
                }
                else
                {
                    _manual.removeAt(i);
                }
                pinsChanged = true;
                break;
            }
        }
        if (pinsChanged)
        {
            _pushPins();
            _pushRules(); // a fresh answer: who has the component now
        }
        QVector<MirrorChannel::AutoPinTarget> targets;
        quint64 generation = 0;
        if (_channel->pollAutoPinTargets(targets, &generation) && generation == _rulesGeneration)
        {
            _takeTargets(targets);
            _followReplacements();
            pinsChanged = true;
        }
        if (pinsChanged)
        {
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
            // With an editor open on the row the value is kept but not shown:
            // overwriting the cell would commit/close (and delete) the editor
            // mid-edit — losing a value being picked from a modal file/color dialog.
            // _showRowValue skips that cell; it's shown when the editor closes.
            _takeValue(k, *row, u); // under pollNow's read section
        }
        // Bound the orphans: a value whose row never came (a stale target).
        if (_orphanValues.size() > 4096)
        {
            _orphanValues.clear();
        }
    }

    void PinnedPropertiesWidget::_takeValue(const QString& key, Row& row, const MirrorChannel::PinValue& u)
    {
        _unconfirmed.remove(key);
        row.missing = u.missing;
        if (u.missing)
        {
            // The path doesn't resolve now (the array got shorter, the key went): no
            // stale value, no editor, until it's back.
            row.text = QStringLiteral("\u2014");
            row.suffix.clear();
            _lastValues.remove(key);
        }
        else
        {
            if (!row.whole && TypeRenderer::isExpandable(u.value.get_type()))
            {
                _markWhole(row, u.value.get_type());
            }
            // The text made on the simulation thread when it came with one: a
            // string_view in the copy points into that thread's memory.
            row.text = valueText(row, u.value, u.text);
            row.suffix = TypeRenderer::withUnits(QString(), u.value, row.metaUnits);
            _lastValues.insert(key, u.value);
        }
        _showRowValue(row);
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
            const rttr::variant shownValue = bridge::coerce(v, pinLeafType(&row.value(), key, _lastValues));
            row->text = valueText(*row, shownValue, TypeRenderer::toDisplayString(shownValue));
            row->suffix = TypeRenderer::withUnits(QString(), shownValue, row->metaUnits);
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
            const QString name = r.label();
            connect(menu.addAction(tr("Copy value")), &QAction::triggered, this, [r] { QApplication::clipboard()->setText(r.text); });
            connect(menu.addAction(tr("Copy name")), &QAction::triggered, this, [name] { QApplication::clipboard()->setText(name); });
            connect(menu.addAction(tr("Copy \"name = value\"")), &QAction::triggered, this,
                    [name, r] { QApplication::clipboard()->setText(name + QStringLiteral(" = ") + r.shown()); });
            menu.addSeparator();
            // A row from the pin list file goes away by deleting its line there.
            if (r.rule < 0)
            {
                connect(menu.addAction(tr("Unpin")), &QAction::triggered, this, [this, r] {
                    unpin(r.key.entity, r.key.component, r.key.path);
                });
            }
            if (r.key.rawId == 0)
            {
                connect(menu.addAction(tr("Copy line for pin list")), &QAction::triggered, this, [r] {
                    QApplication::clipboard()->setText(pinListLine(r.key.component, r.key.path));
                });
            }
        }
        if (!_manual.isEmpty())
        {
            menu.addSeparator();
            connect(menu.addAction(tr("Unpin all session pins")), &QAction::triggered, this, &PinnedPropertiesWidget::clearPins);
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
        o.insert(QStringLiteral("pinListFile"), _userPinListPath);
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
        if (o.contains(QStringLiteral("pinListFile")))
        {
            _userPinListPath = o.value(QStringLiteral("pinListFile")).toString();
            _usePinListPath();
        }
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
        // A file chosen in the widget ("Choose file…") wins over the host's.
        _userPinListPath = s.value(QStringLiteral("pinListFile")).toString();
        const QString mode = s.value(QStringLiteral("viewMode")).toString();
        if (!mode.isEmpty())
        {
            const ViewMode m = mode == QLatin1String("sideBySide") ? ViewMode::SideBySide : ViewMode::ByEntity;
            const QSignalBlocker block(_viewCombo);
            _viewCombo->setCurrentIndex(m == ViewMode::SideBySide ? 1 : 0);
            _mode = m;
        }
        s.endGroup();
        _usePinListPath();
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
        // Qt keeps what an INI file holds in a cache of its own until the process
        // exits. A QStringLiteral's text stays in this module, which the host may
        // unload before that (a plugin): Qt then reads freed memory and crashes at
        // exit. So every string given to QSettings is a copy on the heap.
        const auto own = [](const QString& text) { return QString(text.constData(), text.size()); };
        s.beginGroup(own(_settingsGroup));
        s.setValue(own(QStringLiteral("viewMode")), own(viewModeName(_mode)));
        s.setValue(own(QStringLiteral("propertyColumn")), _split[0]);
        s.setValue(own(QStringLiteral("propertyColumnSideBySide")), _split[1]);
        if (_userPinListPath.isEmpty())
        {
            s.remove(own(QStringLiteral("pinListFile")));
        }
        else
        {
            s.setValue(own(QStringLiteral("pinListFile")), own(_userPinListPath));
        }
        s.endGroup();
        s.sync();
        if (s.status() != QSettings::NoError && !_saveWarned)
        {
            _saveWarned = true;
            rpe::logf(rpe::LogLevel::Warning, "rpe.settings", "PinnedPropertiesWidget could not save its settings to %s (QSettings status %d)",
                     qPrintable(s.fileName()), static_cast<int>(s.status()));
        }
    }

} // namespace rpe
