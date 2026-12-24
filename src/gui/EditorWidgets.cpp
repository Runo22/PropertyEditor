#include "rpe/gui/EditorWidgets.h"

#include "rpe/core/TypeRenderer.h"

#include <QAbstractItemView>
#include <QAction>
#include <QColorDialog>
#include <QEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLocale>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProxyStyle>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QToolButton>

#include <cmath>
#include <limits>

namespace rpe
{

    namespace
    {
        // A filled Material-style folder glyph (amber). Reproduces this two-path SVG
        // bezier-for-bezier on a 48x48 viewBox — a darker back tab (#ffa000) with the
        // lighter body (#ffca28) on top — so no QtSvg dependency is needed:
        //   <path fill="#ffa000" d="M40,12H22l-4-4H8c-2.2,0-4,1.8-4,4v24c0,2.2,1.8,4,4,4
        //         h29.7L44,29V16C44,13.8,42.2,12,40,12z"/>
        //   <path fill="#ffca28" d="M40,12H8c-2.2,0-4,1.8-4,4v20c0,2.2,1.8,4,4,4h32c2.2,0,
        //         4-1.8,4-4V16C44,13.8,42.2,12,40,12z"/>
        // Rendered large and scaled down by the button so it stays crisp on hi-dpi.
        // Built once (the glyph is a constant) and shared.
        QIcon buildFolderIcon()
        {
            // Back tab (#ffa000).
            QPainterPath back;
            back.moveTo(40, 12);
            back.lineTo(22, 12);
            back.lineTo(18, 8);
            back.lineTo(8, 8);
            back.cubicTo(5.8, 8, 4, 9.8, 4, 12);
            back.lineTo(4, 36);
            back.cubicTo(4, 38.2, 5.8, 40, 8, 40);
            back.lineTo(37.7, 40);
            back.lineTo(44, 29);
            back.lineTo(44, 16);
            back.cubicTo(44, 13.8, 42.2, 12, 40, 12);
            back.closeSubpath();

            // Front body (#ffca28), drawn over the tab.
            QPainterPath front;
            front.moveTo(40, 12);
            front.lineTo(8, 12);
            front.cubicTo(5.8, 12, 4, 13.8, 4, 16);
            front.lineTo(4, 36);
            front.cubicTo(4, 38.2, 5.8, 40, 8, 40);
            front.lineTo(40, 40);
            front.cubicTo(42.2, 40, 44, 38.2, 44, 36);
            front.lineTo(44, 16);
            front.cubicTo(44, 13.8, 42.2, 12, 40, 12);
            front.closeSubpath();

            const int s = 96; // hi-res, downscaled by the button for crispness
            QImage img(s, s, QImage::Format_ARGB32);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);

            // The SVG leaves whitespace inside its 48x48 box; scale the glyph's actual
            // bounds to fill the icon (tiny margin) so it isn't rendered small.
            const QRectF b = back.boundingRect().united(front.boundingRect());
            const qreal margin = s * 0.04;
            const qreal scale = (s - 2 * margin) / qMax(b.width(), b.height());
            p.translate(margin + (s - 2 * margin - b.width() * scale) / 2.0,
                        margin + (s - 2 * margin - b.height() * scale) / 2.0);
            p.scale(scale, scale);
            p.translate(-b.left(), -b.top());

            p.fillPath(back, QColor(0xFF, 0xA0, 0x00));
            p.fillPath(front, QColor(0xFF, 0xCA, 0x28));
            p.end();
            return QIcon(QPixmap::fromImage(img));
        }

        const QIcon& folderIcon()
        {
            static const QIcon icon = buildFolderIcon();
            return icon;
        }

        // A filled document glyph (blue-grey) with a folded corner, drawn the SAME way
        // as the folder — same 48 viewBox, same bounds-fill margin — so the two read as
        // a matched set and line up in the file/folder menu.
        QIcon buildFileIcon()
        {
            QPainterPath body; // page, with the top-right corner cut for the fold
            body.moveTo(12, 6);
            body.lineTo(30, 6);
            body.lineTo(38, 14);
            body.lineTo(38, 42);
            body.lineTo(12, 42);
            body.closeSubpath();

            QPainterPath fold; // the folded corner triangle
            fold.moveTo(30, 6);
            fold.lineTo(38, 14);
            fold.lineTo(30, 14);
            fold.closeSubpath();

            QPainterPath lines; // a few "text" rules
            lines.addRect(17, 22, 16, 2);
            lines.addRect(17, 28, 16, 2);
            lines.addRect(17, 34, 11, 2);

            const int s = 96;
            QImage img(s, s, QImage::Format_ARGB32);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);

            const QRectF b = body.boundingRect();
            const qreal margin = s * 0.04;
            const qreal scale = (s - 2 * margin) / qMax(b.width(), b.height());
            p.translate(margin + (s - 2 * margin - b.width() * scale) / 2.0,
                        margin + (s - 2 * margin - b.height() * scale) / 2.0);
            p.scale(scale, scale);
            p.translate(-b.left(), -b.top());

            p.fillPath(body, QColor(0x90, 0xA4, 0xAE));  // blue-grey 300 page
            p.fillPath(fold, QColor(0x60, 0x7D, 0x8B));  // blue-grey 600 corner
            p.fillPath(lines, QColor(0xEC, 0xEF, 0xF1)); // near-white text
            p.end();
            return QIcon(QPixmap::fromImage(img));
        }

        const QIcon& fileIcon()
        {
            static const QIcon icon = buildFileIcon();
            return icon;
        }

        // Bumps the menu icon size (default ~16px looks small next to the label). A
        // proxy over the current style so any active QSS still renders the menu.
        class MenuIconStyle : public QProxyStyle
        {
        public:
            using QProxyStyle::QProxyStyle;
            int pixelMetric(PixelMetric m, const QStyleOption* opt = nullptr, const QWidget* w = nullptr) const override
            {
                if (m == QStyle::PM_SmallIconSize)
                    return 20;
                return QProxyStyle::pixelMetric(m, opt, w);
            }
        };
    } // namespace

    // ── FilePathEditor ─────────────────────────────────────────────────────────────

    FilePathEditor::FilePathEditor(Mode mode, QWidget* parent)
        : QWidget(parent)
        , _mode(mode)
    {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        _edit = new QLineEdit(this);
        _edit->setFrame(false);
        layout->addWidget(_edit, 1);

        // Icon-only, flat browse button — a folder glyph instead of a "…" label.
        // No border/padding so the icon fills the cell height instead of shrinking.
        _button = new QToolButton(this);
        _button->setIcon(folderIcon());
        _button->setIconSize(QSize(16, 16)); // compact enough to fit a tree-cell row
        _button->setAutoRaise(true);
        _button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        _button->setCursor(Qt::ArrowCursor);
        _button->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(_button);

        if (_mode == Mode::FileOrDirectory)
        {
            // The type alone can't say file-vs-folder, so offer both from a tidy
            // popup on the same folder button (no separate split control). The menu
            // indicator arrow is hidden so the button stays a clean icon.
            _button->setStyleSheet(QStringLiteral(
                "QToolButton { border: none; margin: 0; padding: 0; background: transparent; }"
                "QToolButton::menu-indicator { image: none; }"));
            _button->setToolTip(tr("Browse for a file or folder\u2026"));
            auto* menu = new QMenu(_button);
            auto* menuStyle = new MenuIconStyle; // wraps the app style; larger icons
            menuStyle->setParent(menu);
            menu->setStyle(menuStyle);
            QAction* pickFile = menu->addAction(fileIcon(), tr("Choose File\u2026"));
            QAction* pickDir = menu->addAction(folderIcon(), tr("Choose Folder\u2026"));
            connect(pickFile, &QAction::triggered, this, [this] { _pick(Mode::OpenFile); });
            connect(pickDir, &QAction::triggered, this, [this] { _pick(Mode::Directory); });
            _button->setMenu(menu);
            _button->setPopupMode(QToolButton::InstantPopup);
        }
        else
        {
            _button->setStyleSheet(QStringLiteral("QToolButton { border: none; margin: 0; padding: 0; background: transparent; }"));
            _button->setToolTip(tr("Browse\u2026"));
            connect(_button, &QToolButton::clicked, this, &FilePathEditor::_browse);
        }

        setFocusProxy(_edit);
        connect(_edit, &QLineEdit::textChanged, this, &FilePathEditor::pathChanged);
    }

    QString FilePathEditor::path() const
    {
        return _edit->text();
    }

    void FilePathEditor::setPath(const QString& p)
    {
        if (_edit->text() != p)
        {
            _edit->setText(p);
            // Show the START of a long path (the meaningful part) rather than letting
            // it scroll to the end in a narrow value column.
            _edit->setCursorPosition(0);
        }
    }

    void FilePathEditor::_browse()
    {
        _pick(_mode);
    }

    void FilePathEditor::_pick(Mode m)
    {
        QString picked;
        switch (m)
        {
        case Mode::SaveFile:
            picked = QFileDialog::getSaveFileName(this, tr("Save File"), _edit->text(), _filter);
            break;
        case Mode::Directory:
            picked = QFileDialog::getExistingDirectory(this, tr("Select Folder"), _edit->text());
            break;
        case Mode::OpenFile:
        case Mode::FileOrDirectory: // FileOrDirectory drives _pick with a concrete mode
            picked = QFileDialog::getOpenFileName(this, tr("Select File"), _edit->text(), _filter);
            break;
        }
        if (!picked.isEmpty())
        {
            setPath(picked);
        }
    }

    // ── ColorEditor ────────────────────────────────────────────────────────────────

    ColorEditor::ColorEditor(QWidget* parent)
        : QWidget(parent)
    {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(2, 1, 0, 1);
        layout->setSpacing(4);

        _swatch = new QLabel(this);
        _swatch->setMinimumWidth(28);
        _swatch->setFrameShape(QFrame::StyledPanel);
        layout->addWidget(_swatch, 1);

        _button = new QToolButton(this);
        _button->setText(QStringLiteral("\u2026"));
        layout->addWidget(_button);

        connect(_button, &QToolButton::clicked, this, &ColorEditor::_pick);
        _updateSwatch();
    }

    void ColorEditor::setColor(const QColor& c)
    {
        if (_color == c)
        {
            return;
        }
        _color = c;
        _updateSwatch();
        emit colorChanged();
    }

    void ColorEditor::_updateSwatch()
    {
        _swatch->setStyleSheet(QStringLiteral("background-color: %1; border: 1px solid #555;")
                                   .arg(_color.name(QColor::HexArgb)));
        _swatch->setText(_color.name());
    }

    void ColorEditor::_pick()
    {
        const QColor c = QColorDialog::getColor(_color, this, tr("Select Color"), QColorDialog::ShowAlphaChannel);
        if (c.isValid())
        {
            setColor(c);
        }
    }

    // ── FlagsEditor ────────────────────────────────────────────────────────────

    namespace
    {
        constexpr int kFlagBitsRole = Qt::UserRole + 1; // qint64 bit value per row
    }

    DecimalSpinBox::DecimalSpinBox(QWidget* parent)
        : QDoubleSpinBox(parent)
    {
        QLocale c = QLocale::c();
        c.setNumberOptions(QLocale::OmitGroupSeparator | QLocale::RejectGroupSeparator);
        setLocale(c); // "." — the grid's own number format
    }

    QValidator::State DecimalSpinBox::validate(QString& text, int& pos) const
    {
        // "," is a decimal point too (what a ","-locale keyboard types). The C
        // locale would otherwise read it as a thousands separator: "0,5" → 5.
        text = _dotted(text);
        return QDoubleSpinBox::validate(text, pos);
    }

    QString DecimalSpinBox::_dotted(QString text) const
    {
        const int number = !suffix().isEmpty() && text.endsWith(suffix()) ? text.size() - suffix().size() : text.size();
        return text.left(number).replace(QLatin1Char(','), QLatin1Char('.')) + text.mid(number);
    }

    namespace
    {
        constexpr int kAutoDecimals = 4;
    }

    void DecimalSpinBox::setAutoDecimals()
    {
        _autoDecimals = true;
        setDecimals(TypeRenderer::kSmallValueDecimals);
    }

    void DecimalSpinBox::showValue(double value)
    {
        if (_autoDecimals && std::isfinite(value))
        {
            // Below 0.001 four decimals would drop most of the value, or all of it.
            const bool small = value != 0.0 && std::abs(value) < 1e-3;
            value = QString::number(value, 'f', small ? TypeRenderer::kSmallValueDecimals : kAutoDecimals).toDouble();
        }
        setValue(value);
    }

    QString DecimalSpinBox::textFromValue(double value) const
    {
        QString s = QDoubleSpinBox::textFromValue(value);
        if (_autoDecimals)
        {
            const QString four = QString::number(value, 'f', kAutoDecimals);
            if (four.toDouble() == value)
            {
                return four;
            }
            // The digits beyond the fourth as far as there are any.
            const int least = s.indexOf(QLatin1Char('.')) + 1 + kAutoDecimals;
            while (s.size() > least && s.endsWith(QLatin1Char('0')))
            {
                s.chop(1);
            }
        }
        return s;
    }

    double DecimalSpinBox::valueFromText(const QString& text) const
    {
        return QDoubleSpinBox::valueFromText(_dotted(text));
    }

    void polishChoiceList(QComboBox* combo)
    {
        if (!combo)
        {
            return;
        }
        combo->setItemDelegate(new QStyledItemDelegate(combo));
        combo->setMaxVisibleItems(12);
        QAbstractItemView* list = combo->view();
        list->setTextElideMode(Qt::ElideRight);
        // Never narrower than its longest choice (the cell can be narrower).
        list->setMinimumWidth(list->sizeHintForColumn(0) + 2 * list->frameWidth() + 24);
    }

    FlagsEditor::FlagsEditor(QWidget* parent)
        : QComboBox(parent)
    {
        _model = new QStandardItemModel(this);
        setModel(_model);
        // The line area shows the combined text; the popup holds the checkboxes.
        setEditable(true);
        lineEdit()->setReadOnly(true);
        lineEdit()->setFocusPolicy(Qt::NoFocus);
        // Keep the popup open while toggling: swallow the release that would close it
        // and toggle the row's check state ourselves.
        view()->viewport()->installEventFilter(this);
    }

    void FlagsEditor::setFlags(const QList<QPair<QString, qint64>>& flags)
    {
        _model->clear();
        for (const auto& f : flags)
        {
            if (f.second == 0)
            {
                continue; // clearing all boxes already means "zero"
            }
            auto* item = new QStandardItem(f.first);
            item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            item->setData(Qt::Unchecked, Qt::CheckStateRole);
            item->setData(QVariant::fromValue<qlonglong>(f.second), kFlagBitsRole);
            _model->appendRow(item);
        }
        polishChoiceList(this);
        _refreshText();
    }

    qlonglong FlagsEditor::bits() const
    {
        return _bits;
    }

    void FlagsEditor::setBits(qlonglong bits)
    {
        // The value itself is kept, not just the checked boxes: a bit no flag names
        // must survive an edit of the others.
        _bits = bits;
        for (int i = 0; i < _model->rowCount(); ++i)
        {
            QStandardItem* it = _model->item(i);
            const qlonglong b = it->data(kFlagBitsRole).toLongLong();
            it->setCheckState((b != 0 && (bits & b) == b) ? Qt::Checked : Qt::Unchecked);
        }
        _refreshText();
    }

    void FlagsEditor::_refreshText()
    {
        QStringList on;
        qlonglong rest = _bits;
        for (int i = 0; i < _model->rowCount(); ++i)
        {
            const QStandardItem* it = _model->item(i);
            if (it->checkState() == Qt::Checked)
            {
                on << it->text();
                rest &= ~it->data(kFlagBitsRole).toLongLong();
            }
        }
        if (rest != 0)
        {
            on << QStringLiteral("0x%1").arg(static_cast<qulonglong>(rest), 0, 16); // bits no flag names
        }
        lineEdit()->setText(on.isEmpty() ? QStringLiteral("0") : on.join(QStringLiteral(" | ")));
    }

    bool FlagsEditor::eventFilter(QObject* obj, QEvent* ev)
    {
        if (obj == view()->viewport() && ev->type() == QEvent::MouseButtonRelease)
        {
            auto* me = static_cast<QMouseEvent*>(ev);
            const QModelIndex idx = view()->indexAt(me->pos());
            if (idx.isValid())
            {
                // Toggle the row's bits and read every box back from the result: an
                // umbrella flag ("All") goes off with any of its members, and on with
                // the last one.
                const QStandardItem* it = _model->itemFromIndex(idx);
                const qlonglong b = it->data(kFlagBitsRole).toLongLong();
                setBits(it->checkState() == Qt::Checked ? (_bits & ~b) : (_bits | b));
                emit bitsChanged();
                return true; // consume: don't let the view close the popup
            }
        }
        return QComboBox::eventFilter(obj, ev);
    }

    // ── SliderEditor ─────────────────────────────────────────────────────────────

    SliderEditor::SliderEditor(QAbstractSpinBox* spin, double min, double max, double step, QWidget* parent)
        : QWidget(parent)
        , _spin(spin)
        , _min(min)
        , _max(max)
    {
        // One slider tick per Step when that gives a sensible resolution; otherwise
        // a fine fixed resolution (the spin box keeps the exact value either way).
        const double span = _max - _min;
        const double wanted = step > 0 ? span / step : 0;
        _ticks = (wanted >= 1 && wanted <= 10000) ? static_cast<int>(std::lround(wanted)) : 1000;
        _step = span / _ticks;

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);

        _slider = new QSlider(Qt::Horizontal, this);
        _slider->setRange(0, _ticks);
        _slider->setFocusPolicy(Qt::NoFocus); // focus stays in the spin box
        _slider->setPageStep(qMax(1, _ticks / 10));
        layout->addWidget(_slider, 1);

        _spin->setParent(this);
        _spin->setFrame(false);
        _spin->setMinimumWidth(qMax(56, _spin->sizeHint().width()));
        layout->addWidget(_spin, 0);

        setFocusProxy(_spin);
        setAutoFillBackground(true); // cover the cell's value text

        if (auto* d = qobject_cast<QDoubleSpinBox*>(_spin))
        {
            connect(d, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this] { _syncSliderFromSpin(); });
        }
        else if (auto* i = qobject_cast<QSpinBox*>(_spin))
        {
            connect(i, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] { _syncSliderFromSpin(); });
        }
        connect(_slider, &QSlider::valueChanged, this, [this](int pos) { _syncSpinFromSlider(pos); });
        _syncSliderFromSpin();
    }

    double SliderEditor::_spinValue() const
    {
        if (auto* d = qobject_cast<QDoubleSpinBox*>(_spin))
        {
            return d->value();
        }
        if (auto* i = qobject_cast<QSpinBox*>(_spin))
        {
            return i->value();
        }
        return _min;
    }

    void SliderEditor::_setSpinValue(double v)
    {
        if (auto* d = qobject_cast<QDoubleSpinBox*>(_spin))
        {
            d->setValue(v);
        }
        else if (auto* i = qobject_cast<QSpinBox*>(_spin))
        {
            i->setValue(static_cast<int>(std::lround(v)));
        }
    }

    void SliderEditor::_syncSliderFromSpin()
    {
        if (_syncing)
        {
            return;
        }
        _syncing = true;
        const double t = _step > 0 ? (_spinValue() - _min) / _step : 0;
        _slider->setValue(qBound(0, static_cast<int>(std::lround(t)), _ticks));
        _syncing = false;
    }

    void SliderEditor::_syncSpinFromSlider(int pos)
    {
        if (_syncing)
        {
            return;
        }
        _syncing = true;
        // The ends land exactly on Min/Max, not on an accumulated rounding error.
        _setSpinValue(pos >= _ticks ? _max : _min + pos * _step);
        _syncing = false;
    }

    // ── VectorEditor ─────────────────────────────────────────────────────────────

    QColor VectorEditor::axisColor(const QString& name)
    {
        const QString n = name.trimmed().toLower();
        if (n == QLatin1String("x") || n == QLatin1String("r"))
        {
            return QColor(0xD9, 0x4F, 0x4F); // red
        }
        if (n == QLatin1String("y") || n == QLatin1String("g"))
        {
            return QColor(0x5A, 0xA8, 0x4C); // green
        }
        if (n == QLatin1String("z") || n == QLatin1String("b"))
        {
            return QColor(0x4A, 0x86, 0xD8); // blue
        }
        if (n == QLatin1String("w") || n == QLatin1String("a"))
        {
            return QColor(0x8A, 0x8F, 0x98); // grey
        }
        return QColor();
    }

    VectorEditor::VectorEditor(const QVector<Field>& fields, QWidget* parent)
        : QWidget(parent)
    {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(3);

        // Axis chips only when the fields ARE axes — all of x/y/z/w, or all of
        // r/g/b/a. A Rect{x, y, w, h} would otherwise get a red X, a grey W and a
        // plain "h": names it is, then.
        const auto inSet = [&](const QString& set) {
            for (const Field& f : fields)
            {
                const QString n = f.name.trimmed().toLower();
                if (n.size() != 1 || !set.contains(n))
                    return false;
            }
            return true;
        };
        const bool axes = inSet(QStringLiteral("xyzw")) || inSet(QStringLiteral("rgba"));

        for (const Field& f : fields)
        {
            // The label: a coloured one-letter chip for an axis, the name otherwise.
            const QColor axis = axes ? axisColor(f.name) : QColor();
            auto* label = new QLabel(axis.isValid() ? f.name.trimmed().toUpper() : f.name, this);
            label->setAlignment(Qt::AlignCenter);
            label->setMinimumWidth(14);
            if (axis.isValid())
            {
                label->setStyleSheet(QStringLiteral("QLabel { background: %1; color: white; font-weight: bold;"
                                                    " border-radius: 2px; padding: 0 3px; }")
                                         .arg(axis.name()));
            }
            layout->addWidget(label, 0);

            QAbstractSpinBox* spin = nullptr;
            if (f.integral)
            {
                auto* sb = new QSpinBox(this);
                sb->setRange(static_cast<int>(qMax<double>(f.min, std::numeric_limits<int>::min())),
                             static_cast<int>(qMin<double>(f.max, std::numeric_limits<int>::max())));
                sb->setSingleStep(f.step > 1 ? static_cast<int>(qMin(f.step, 1e9)) : 1);
                spin = sb;
            }
            else
            {
                auto* sb = new DecimalSpinBox(this);
                if (f.decimals >= 0)
                {
                    sb->setDecimals(f.decimals);
                }
                else
                {
                    sb->setAutoDecimals();
                }
                sb->setRange(f.min, f.max);
                sb->setSingleStep(f.step > 0 ? f.step : 0.1);
                spin = sb;
            }
            spin->setFrame(false);
            spin->setButtonSymbols(QAbstractSpinBox::NoButtons); // room for the numbers
            spin->setMinimumWidth(40);
            layout->addWidget(spin, 1);
            _spins.append(spin);
        }
        if (!_spins.isEmpty())
        {
            setFocusProxy(_spins.first());
        }
        setAutoFillBackground(true); // cover the cell's summary text
    }

    double VectorEditor::value(int i) const
    {
        if (auto* d = qobject_cast<QDoubleSpinBox*>(_spins.value(i)))
        {
            return d->value();
        }
        if (auto* s = qobject_cast<QSpinBox*>(_spins.value(i)))
        {
            return s->value();
        }
        return 0;
    }

    void VectorEditor::setValue(int i, double v)
    {
        if (auto* d = dynamic_cast<DecimalSpinBox*>(_spins.value(i)))
        {
            d->showValue(v);
        }
        else if (auto* s = qobject_cast<QSpinBox*>(_spins.value(i)))
        {
            s->setValue(static_cast<int>(std::lround(v)));
        }
    }

} // namespace rpe
