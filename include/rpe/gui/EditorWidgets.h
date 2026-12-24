#pragma once

#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QList>
#include <QPair>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>

class QAbstractSpinBox;
class QLineEdit;
class QSlider;
class QToolButton;
class QLabel;
class QStandardItemModel;

namespace rpe
{

    // ─────────────────────────────────────────────────────────────────────────────
    //  DecimalSpinBox — the editors' floating-point box. Always "." as the decimal
    //  point, the way the grid shows numbers, whatever the system locale — and a
    //  typed "," is taken as one too: "0,5" and "0.5" are both a half. A stock
    //  QDoubleSpinBox follows the locale, so on a Turkish / German / … system it
    //  rejected the "." in "0.5" (leaving "05" = 5) while the grid showed "0.5".
    // ─────────────────────────────────────────────────────────────────────────────
    class DecimalSpinBox : public QDoubleSpinBox
    {
    public:
        explicit DecimalSpinBox(QWidget* parent = nullptr);

        // For a number without a Decimals hint: 4 decimals, as always, but up to 6
        // where they are needed — in a value too small for 4, and while typing one
        // (the same digits the grid shows, TypeRenderer::kSmallValueDecimals).
        void setAutoDecimals();
        // setValue for a value being shown: rounded to the decimals it is shown with,
        // so leaving the editor without a change reads back exactly the same number.
        void showValue(double value);

    protected:
        QValidator::State validate(QString& text, int& pos) const override;
        double valueFromText(const QString& text) const override;
        QString textFromValue(double value) const override;

    private:
        QString _dotted(QString text) const; // "," → "." in the number (not in the unit)
        bool _autoDecimals = false;
    };

    // Make a combo box's list read as a list, in any style: each choice a list row
    // (the style's / style sheet's item look, with the current choice highlighted —
    // some styles otherwise use a menu look with separators and no current mark),
    // at least as wide as its longest choice, scrolling after 12. Call after the
    // items are added (FlagsEditor and the enum editor do).
    void polishChoiceList(QComboBox* combo);

    // ─────────────────────────────────────────────────────────────────────────────
    //  FilePathEditor — line edit + "…" button. Used for file/dir path properties
    //  (driven by the rpe::editor::FilePath / SaveFile / Directory hints).
    // ─────────────────────────────────────────────────────────────────────────────
    class FilePathEditor : public QWidget
    {
        Q_OBJECT
        Q_PROPERTY(QString path READ path WRITE setPath NOTIFY pathChanged USER true)

    public:
        enum class Mode
        {
            OpenFile,
            SaveFile,
            Directory,
            FileOrDirectory // browse button offers BOTH a file and a folder picker
        };

        explicit FilePathEditor(Mode mode, QWidget* parent = nullptr);

        Mode mode() const
        {
            return _mode;
        }
        QString path() const;
        void setPath(const QString& p);
        void setFilter(const QString& f)
        {
            _filter = f;
        }

    signals:
        void pathChanged();

    private slots:
        void _browse();

    private:
        void _pick(Mode m); // run the dialog for a specific mode, store the result
        Mode _mode;
        QString _filter = QStringLiteral("All files (*)");
        QLineEdit* _edit = nullptr;
        QToolButton* _button = nullptr;
    };

    // ─────────────────────────────────────────────────────────────────────────────
    //  ColorEditor — swatch button that opens a QColorDialog. Used for QColor
    //  properties (auto-detected) or the rpe::editor::Color hint.
    // ─────────────────────────────────────────────────────────────────────────────
    class ColorEditor : public QWidget
    {
        Q_OBJECT
        Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged USER true)

    public:
        explicit ColorEditor(QWidget* parent = nullptr);

        QColor color() const
        {
            return _color;
        }
        void setColor(const QColor& c);

    signals:
        void colorChanged();

    private slots:
        void _pick();

    private:
        void _updateSwatch();
        QColor _color = Qt::white;
        QLabel* _swatch = nullptr;
        QToolButton* _button = nullptr;
    };

    // ─────────────────────────────────────────────────────────────────────────────
    //  FlagsEditor — a checkable combo box for bitmask (flags) enum properties.
    //
    //  One checkable row per named flag; the collapsed line shows the combined
    //  value ("Fire | Poison"). Clicking a row toggles its bit without closing the
    //  popup. The exposed `bits` is the OR of the checked flags; the delegate turns
    //  it back into the exact enum type via FlagsBridge. The zero-valued entry (if
    //  any) is not a checkbox — clearing every box IS the zero value.
    // ─────────────────────────────────────────────────────────────────────────────
    class FlagsEditor : public QComboBox
    {
        Q_OBJECT
        Q_PROPERTY(qlonglong bits READ bits WRITE setBits NOTIFY bitsChanged USER true)

    public:
        explicit FlagsEditor(QWidget* parent = nullptr);

        // Define the selectable flags (display name + its bit value). Entries whose
        // value is 0 are ignored (clearing all boxes already means zero).
        void setFlags(const QList<QPair<QString, qint64>>& flags);

        qlonglong bits() const;
        void setBits(qlonglong bits);

    signals:
        void bitsChanged();

    protected:
        bool eventFilter(QObject* obj, QEvent* ev) override;

    private:
        void _refreshText();
        QStandardItemModel* _model = nullptr;
        qlonglong _bits = 0;
    };

    // ─────────────────────────────────────────────────────────────────────────────
    //  SliderEditor — a slider next to the number's own spin box, for the
    //  rpe::editor::Slider hint on a number with both Min and Max.
    //
    //  The SPIN BOX is the editor: it holds the value and the keyboard focus (the
    //  slider never takes focus), so typing, Enter and Esc behave exactly as in a
    //  plain spin box, and the value is read/written through it with the same
    //  type conversion. The slider mirrors it and drags it.
    // ─────────────────────────────────────────────────────────────────────────────
    class SliderEditor : public QWidget
    {
        Q_OBJECT

    public:
        // Takes ownership of `spin` (a QSpinBox or QDoubleSpinBox already ranged).
        SliderEditor(QAbstractSpinBox* spin, double min, double max, double step, QWidget* parent = nullptr);

        QAbstractSpinBox* spinBox() const
        {
            return _spin;
        }
        QSlider* slider() const
        {
            return _slider;
        }

    private:
        double _spinValue() const;
        void _setSpinValue(double v);
        void _syncSliderFromSpin();
        void _syncSpinFromSlider(int pos);

        QAbstractSpinBox* _spin = nullptr;
        QSlider* _slider = nullptr;
        double _min = 0;
        double _max = 1;
        double _step = 0;  // value per slider tick
        int _ticks = 1;    // slider positions - 1
        bool _syncing = false;
    };

    // ─────────────────────────────────────────────────────────────────────────────
    //  VectorEditor — a small numeric struct (Vec3, a size, a float colour…) edited
    //  on ONE row: a short coloured axis label and a compact spin box per field.
    //  Fields named x / y / z / w (or r / g / b / a) get the usual axis colours
    //  and a one-letter label; any other field is labelled with its name.
    //
    //  The editor only holds numbers; the delegate reads each field's value in,
    //  and writes back only the fields that changed (each through its own path).
    // ─────────────────────────────────────────────────────────────────────────────
    class VectorEditor : public QWidget
    {
        Q_OBJECT

    public:
        struct Field
        {
            QString name;           // the property's display name
            bool integral = false;  // spin box kind
            double min = -1e15;     // the field's own Min/Max/Step/Decimals hints
            double max = 1e15;
            double step = 0;        // 0 → 0.1 (floating) / 1 (integral)
            int decimals = -1;      // unset: as the scalar spin box (setAutoDecimals)
        };

        explicit VectorEditor(const QVector<Field>& fields, QWidget* parent = nullptr);

        int count() const
        {
            return _spins.size();
        }
        double value(int i) const;
        void setValue(int i, double v);
        QAbstractSpinBox* spinBox(int i) const
        {
            return _spins.value(i);
        }
        // The axis colour a field name maps to (invalid for an ordinary name).
        static QColor axisColor(const QString& name);

    private:
        QVector<QAbstractSpinBox*> _spins;
    };

} // namespace rpe
