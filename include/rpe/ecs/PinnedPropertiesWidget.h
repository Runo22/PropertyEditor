#pragma once

#include "rpe/core/rttr_prelude.h"

#include "rpe/ecs/MirrorChannel.h"

#include <QByteArray>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <optional>

class QComboBox;
class QFileSystemWatcher;
class QLabel;
class QLineEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QTimer;

namespace rpe
{

    class EcsMirror;

    // ─────────────────────────────────────────────────────────────────────────────
    //  PinnedPropertiesWidget — a WATCH LIST of pinned properties, across any
    //  number of entities and components, each row showing the live value and
    //  (optionally) editing it in place.
    //
    //  Two kinds of rows:
    //   - the PIN LIST FILE: a plain text file, one "Component.field" per line
    //     (optionally with a display name and min/max), that a technician edits in
    //     Notepad. Each line shows the field on every entity that has it — also
    //     entities created later, or destroyed and created again, and components
    //     whose name changed with a model version. The file reloads by itself when
    //     it is saved; the app never writes it. See parsePinList for the format.
    //   - SESSION pins: one field of one entity, pinned from a menu. They last
    //     until the app closes, are shown in a "Session" group at the bottom, and
    //     move to a replacement entity when theirs is deleted (a plugin removing
    //     one aircraft and inserting another).
    //
    //  Shown by entity (entity → group → field | value) or side by side (group →
    //  field | one value column per entity). [Title] lines of the file make the
    //  groups. Pinning is NOT a local edit: pinned values keep following the
    //  simulation. A footer reports lines that match nothing.
    //
    //  Which file: setPinListFile(path) gives the host's (e.g. from
    //  EntityComponentBrowser::Settings::pinListFile); a file chosen in the
    //  widget's "⋯" menu wins over it and is remembered.
    //
    //  Persistence: the view, the column split and the file chosen in the widget
    //  are saved under settingsGroup(), "rpe/PinnedProperties" by default, and
    //  loaded when the widget is created. Where:
    //    - setSettingsFile(path) given: that file (e.g. the host's own INI);
    //    - else, QCoreApplication::organizationName() set: the application's
    //      default QSettings (the registry on Windows);
    //    - else (default QSettings can't store anything — on Windows nothing is
    //      written without an organization name): an INI file of its own in the
    //      user's app config folder (QStandardPaths::AppConfigLocation).
    //  settingsLocation() tells which. setSettingsGroup("") turns it off;
    //  saveState()/restoreState() give the same state as bytes.
    //
    //  Live values flow through the EcsMirror channel, so they require mirror
    //  mode; edits are queued to the simulation thread the same way the property
    //  editor's edits are.
    // ─────────────────────────────────────────────────────────────────────────────
    class PinnedPropertiesWidget : public QWidget
    {
        Q_OBJECT

    public:
        enum class ViewMode
        {
            ByEntity,   // entity → group → field | value
            SideBySide, // group → field | one value column per entity
        };

        // One line of a pin list file that names a field (see parsePinList).
        struct PinListEntry
        {
            int line = 0;      // 1-based line number in the file
            QString text;      // the line as written (trimmed, comment removed)
            QString group;     // the [Title] above it; empty before the first one
            QString component; // the text before the first '.'
            QString field;     // the rest: a property-grid path ("gear.[0].load")
            QString name;      // display name ("" = the field / its RTTR label)
            std::optional<double> min, max, step; // editor limits; out of range shows red
            std::optional<int> decimals;
            QVector<double> combo; // combo=…: the values the editor offers ("" = none)
            QString error;      // what's wrong with the line ("" = nothing)
            bool valid = false; // error.isEmpty()
            bool operator==(const PinListEntry& o) const
            {
                return line == o.line && text == o.text && group == o.group && component == o.component
                    && field == o.field && name == o.name && min == o.min && max == o.max && step == o.step
                    && decimals == o.decimals && combo == o.combo && error == o.error && valid == o.valid;
            }
        };
        struct PinList
        {
            QVector<PinListEntry> entries; // field lines (and malformed ones), in file order
            QStringList groups;            // [Title]s, in file order
        };

        explicit PinnedPropertiesWidget(QWidget* parent = nullptr);
        ~PinnedPropertiesWidget() override;

        // Share the producer's channel (values in, edits out). setMirror is a
        // convenience for setChannel(mirror->channel()).
        void setMirror(EcsMirror* mirror);
        void setChannel(std::shared_ptr<MirrorChannel> channel);

        // The session pins that are shown now (not the ones waiting for a
        // replacement entity, not the pin list file's rows).
        QVector<MirrorChannel::PinKey> pins() const;
        // Session pins whose entity is gone, waiting for a replacement.
        int waitingPinCount() const;
        // True if the property is in the list: a session pin or the pin list file.
        bool isPinned(qulonglong entity, const QString& component, const QString& path) const;
        // Paths in the list for one entity+component (both kinds) — for tinting
        // rows in a property tree.
        QSet<QString> pinnedPaths(qulonglong entity, const QString& component) const;

        // ── Pin list file ────────────────────────────────────────────────────────
        // The format, one item per line:
        //   Component.field | Display name | min=0 max=100
        //     Component.field  a field to show, on every entity that has it. The
        //                      component is the text before the first '.' (a scoped
        //                      name uses "::": sim::FlightData.altitude); the field is
        //                      the rest, in property-grid path syntax (gear.[0].load;
        //                      gear[0].load is read the same). '*' / '?' work in the
        //                      component.
        //     Display name     optional: shown instead of the field name.
        //     min= max=        optional, also step= decimals= (or precision=) and
        //                      combo=0,1,2: the editor's limits; a live value outside
        //                      min/max, or not one of the combo's, shows red. A
        //                      decimal comma works too (min=-0,5), except in combo.
        //                      With two columns, the second is the options when every
        //                      word in it is key=value ("field | min=0"), else the name.
        //   @ Component        the component of the lines below it, up to the next
        //                      "@" line ('*' / '?' work): they then name only the
        //                      field ("altitude", "gear.load"). A line whose first
        //                      part matches the component ("Comp.field", as "Copy
        //                      line for pin list" gives it) still reads as before. A
        //                      bare "@" ends it.
        //   [Title]            starts a group
        //   # ...              a comment: at the start of a line, or after a space
        //                      and followed by a space ("Engine #1" is a name).
        // Blank lines are ignored. The order of the file is the order on screen.
        static PinList parsePinList(const QString& text);
        // The line "Component.field" for a field, as "Copy line for pin list" puts
        // it on the clipboard: the component's leaf name and the path.
        static QString pinListLine(const QString& component, const QString& path);

        // The host's pin list file ("" = none), e.g. from its settings. Used unless
        // a file was chosen in the widget (setUserPinListFile).
        void setPinListFile(const QString& path);
        QString defaultPinListFile() const
        {
            return _defaultPinListPath;
        }
        // The file chosen in the widget ("Choose file…"); remembered across runs
        // and wins over the host's. "" = back to the host's ("Use default").
        void setUserPinListFile(const QString& path);
        QString userPinListFile() const
        {
            return _userPinListPath;
        }
        // The file in use: the user's choice, else the host's. It is read now and
        // again whenever it is saved (also when an editor saves by replacing the
        // file, or the file is created later). The app never writes it.
        QString pinListFile() const
        {
            return _pinListPath;
        }
        // Read the file again now (normally not needed: saving it is enough).
        void reloadPinList();
        // The file's lines as last read.
        QVector<PinListEntry> pinListEntries() const
        {
            return _pinList.entries;
        }
        // Lines that show nothing right now: malformed, or no entity has that
        // component and field. Malformed lines only while the first answer from
        // the simulation is still on its way, or without a channel.
        QVector<PinListEntry> unmatchedPinListLines() const;
        // False while the pin list file in use can't be read (missing, locked);
        // true when it can, or when no file is set.
        bool pinListFileOk() const
        {
            return _pinListFileOk;
        }
        // True if the row is there because of the pin list file.
        bool isFromPinList(qulonglong entity, const QString& component, const QString& path) const;
        QSet<QString> pinListPaths(qulonglong entity, const QString& component) const;

        // ── View ─────────────────────────────────────────────────────────────────
        void setViewMode(ViewMode mode);
        ViewMode viewMode() const
        {
            return _mode;
        }
        // The built-in "Pinned properties" title row. Hide it when the host already
        // titles the widget (e.g. a dock tab), so it isn't shown twice.
        void setTitleVisible(bool visible);
        // The filter / view / "⋯" row.
        void setToolbarVisible(bool visible);

        // ── Persistence ──────────────────────────────────────────────────────────
        // QSettings group the state is kept in; "" = don't persist. Setting it
        // loads the state saved there (if any).
        void setSettingsGroup(const QString& group);
        QString settingsGroup() const
        {
            return _settingsGroup;
        }
        // Keep the state in this settings file instead (e.g. the host app's own INI;
        // the group is kept apart from the host's keys). Loads from it. "" = back
        // to the automatic choice (see the class comment).
        void setSettingsFile(const QString& path, QSettings::Format format = QSettings::IniFormat);
        QString settingsFile() const
        {
            return _settingsFile;
        }
        // Where the state is actually kept: a file path, or the default store's
        // location (a registry path on Windows). Empty when not persisting.
        QString settingsLocation() const;
        // The same state as bytes (JSON), for hosts that keep it themselves.
        QByteArray saveState() const;
        bool restoreState(const QByteArray& state);

    public slots:
        // A session pin on this entity's field.
        void pin(qulonglong entity, const QString& entityLabel, const QString& component, const QString& path, qulonglong rawId = 0);
        void unpin(qulonglong entity, const QString& component, const QString& path);
        // Remove every session pin (the pin list file's rows stay).
        void clearPins();
        // One poll cycle (also runs on the internal ~30 Hz timer). Public so tests
        // and hosts can force an immediate refresh.
        void pollNow();

    signals:
        // The set of rows changed (a pin, or what the pin list file resolves to).
        void pinsChanged();
        // The pin list file was (re)read and its content changed, or another file
        // was taken.
        void pinListChanged();

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override;
        void showEvent(QShowEvent* event) override;
        void hideEvent(QHideEvent* event) override;
        void changeEvent(QEvent* event) override;

    private slots:
        void _onContextMenu(const QPoint& pos);

    public:
        // One watched target (internal; public only for the cell delegate).
        struct Row
        {
            MirrorChannel::PinKey key;
            QString entityLabel;
            int rule = -1;        // >= 0: put here by pin list rule #rule
            int manualOrder = -1; // >= 0: a session pin (in this order)
            QString text;         // the value as shown, without its unit
            QString suffix;       // its unit, as it follows the text (" kN")
            bool missing = false; // the path doesn't resolve right now
            bool whole = false;   // a whole array / struct (a summary)
            QString readOnly;     // why it can't be edited (empty: it can)
            QString compLabel;    // the component as shown
            QString field;        // the path as shown
            // From the property's RTTR metadata (rpe::hint::Label / Min / …), used
            // where the pin list file says nothing.
            QString metaLabel;
            QString metaUnits; // the value's unit (its own, or of the struct / array it's in)
            std::optional<double> metaMin, metaMax, metaStep;
            std::optional<int> metaDecimals;
            // From the pin list file (its first line for this field).
            int line = 0;
            QString group;
            QString name;
            std::optional<double> min, max, step;
            std::optional<int> decimals;
            QVector<double> combo; // combo=…: the editor is a list of these values
            QString label() const; // what the Property column shows
            QString shown() const  // what the value cell shows
            {
                return text + suffix;
            }
            std::optional<double> effMin() const
            {
                return min ? min : metaMin;
            }
            std::optional<double> effMax() const
            {
                return max ? max : metaMax;
            }
        };

    private:
        void _setupUi();
        void _pushPins();    // send the shown session pins to the channel
        void _releaseChannel(); // stop what we asked it to watch
        void _pushRules();   // send the file's rules + the session pins' family rules
        void _setPinList(const PinList& list, bool fileOk);
        void _usePinListPath();
        void _watchPinListFile();
        void _updateFooter();
        void _styleFooter();     // dim when it only says what isn't there now
        void _styleFileButton(); // the "more" button's dots, in the button's colour
        void _noteLogState(); // the footer's state changed: log it once it settles
        void _flushLog();     // log what changed since the last time
        void _takeTargets(const QVector<MirrorChannel::AutoPinTarget>& targets);
        bool _followReplacements();
        void _syncRows();    // rows = session pins ∪ pin list targets
        void _rebuildView(); // the tree from the rows
        void _applyFilter();
        void _applyColumnSplit();
        void _showRowValue(const Row& row);
        // A value (or "not there now") from the simulation, into its row.
        void _takeValue(const QString& key, Row& row, const MirrorChannel::PinValue& u);
        // Hidden, nobody sees the values: the simulation doesn't read them.
        void _pauseValues(bool paused);
        void _dropUnconfirmed();
        void _initRow(Row& row) const;
        void _markWhole(Row& row, rttr::type type) const;
        void _commitValueEdit(const QString& key, const rttr::variant& v);
        void _showFileMenu();
        const Row* _rowAt(QTreeWidgetItem* item, int column) const;
        void _loadSettings();
        void _saveSettings() const;
        void _resolveSettingsStore();
        std::unique_ptr<QSettings> _openSettings() const;
        void _scheduleSave();
        bool _applyState(const QByteArray& state);
        static QString _key(const MirrorChannel::PinKey& k);

        struct ManualPin
        {
            MirrorChannel::PinKey key;
            QString label;
            int order = 0;        // pinning order (the Session group's order)
            bool waiting = false; // its entity is gone: waiting for a replacement
            int family = -1;      // index into _familyRules (-1: a pair, never follows)
            bool knownSet = false;
            QSet<qulonglong> known; // entities that had the component when it was taken
        };

        std::shared_ptr<MirrorChannel> _channel;
        QLabel* _title = nullptr;
        QWidget* _toolbar = nullptr;
        QLineEdit* _filter = nullptr;
        QComboBox* _viewCombo = nullptr;
        QToolButton* _fileButton = nullptr;
        QTreeWidget* _tree = nullptr;
        QLabel* _footer = nullptr;
        QTimer* _timer = nullptr;
        static constexpr int kPollMs = 33;        // shown: ~30 Hz
        static constexpr int kHiddenPollMs = 250; // hidden: pins and targets still kept up
        QTimer* _saveTimer = nullptr;

        QVector<ManualPin> _manual;
        int _manualSeq = 0;

        // The pin list file and what it resolves to.
        QString _defaultPinListPath; // the host's
        QString _userPinListPath;    // chosen in the widget (saved)
        QString _pinListPath;        // in use
        PinList _pinList;
        bool _pinListFileOk = true; // the file could be read (or no file is set)
        // Logging (rpe::log, category "rpe.pinlist"): the state is logged when it has
        // been the same for a moment (an editor saving may remove the file briefly),
        // and only what changed since it was last logged. Not while the widget is
        // hidden (a closed dock): what changed meanwhile is logged when it's shown
        // (nothing if it's back where it was).
        struct LogState
        {
            QString path;
            bool isDefault = false; // the host's file (logged by its name only once known)
            bool fileOk = true;
            QVector<PinListEntry> entries;
            QVector<int> unmatched; // lines of valid entries that show nothing
            bool operator==(const LogState& o) const
            {
                return path == o.path && isDefault == o.isDefault && fileOk == o.fileOk && entries == o.entries && unmatched == o.unmatched;
            }
            bool operator!=(const LogState& o) const
            {
                return !(*this == o);
            }
        };
        LogState _logPending;
        LogState _logged;
        bool _loggedOnce = false;
        bool _logWaitsForShow = false; // a change came while hidden
        QTimer* _logTimer = nullptr;
        QFileSystemWatcher* _watcher = nullptr;
        QTimer* _reloadTimer = nullptr;
        QVector<MirrorChannel::AutoPinRule> _rules;       // one per distinct Component.field
        QVector<int> _entryRule;                          // pin list entry → rule (-1: malformed)
        QVector<MirrorChannel::AutoPinRule> _familyRules; // session pins: who has the component
        quint64 _rulesGeneration = 0; // of the rule list sent last
        quint64 _pinsGeneration = 0;  // of the pin set sent last
        bool _targetsPending = false; // the producer hasn't answered the last rule list yet
        mutable QSet<QString> _lastNotFoundRules; // its last answer: rules no entity had
        QVector<MirrorChannel::AutoPinTarget> _autoTargets;               // the file's
        QHash<int, QVector<MirrorChannel::AutoPinTarget>> _familyTargets; // by family rule

        QHash<QString, Row> _rows;                               // by _key()
        QHash<QString, QPair<QTreeWidgetItem*, int>> _cells;     // where each row's value is shown
        QHash<QString, MirrorChannel::PinValue> _orphanValues;   // values that came before their row
        QSet<QString> _collapsed;                                // groups the user closed

        ViewMode _mode = ViewMode::ByEntity;
        double _split[2] = { 0.55, 0.40 }; // Property column share, per view
        bool _settingColumns = false;
        QString _settingsGroup;
        QString _settingsFile;                                // host-given file ("" = automatic)
        QSettings::Format _settingsFormat = QSettings::IniFormat;
        QString _resolvedFile;                                // the file in use ("" = default QSettings)
        mutable bool _saveWarned = false;

        bool _updating = false; // guards programmatic tree updates
        bool _viewDirty = false; // a rebuild waits for the open editor to close
        // The row with an inline editor open, if any. Live polling must not touch it
        // (overwriting the cell would close/destroy the editor) — tracked explicitly
        // rather than inferred from focus, which leaves the tree while a modal picker
        // (file/color dialog) is up.
        QString _editingKey;
        // Last mirrored value per row. Kept HERE, not in item data, so a type release
        // (a plugin unloading, on any thread) can drop them — see TypeRelease.h.
        QHash<QString, rttr::variant> _lastValues;
        // Shown again after a while hidden: the rows whose value from before the
        // simulation hasn't confirmed yet; blank when it doesn't in time.
        QSet<QString> _unconfirmed;
        QTimer* _unconfirmedTimer = nullptr;
        int _releaseHandle = 0;
    };

} // namespace rpe
