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

class QComboBox;
class QFileSystemWatcher;
class QLabel;
class QLineEdit;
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
    //   - the PIN LIST FILE (setPinListFile): a plain text file, one
    //     "Component.field" per line, that a technician edits in Notepad. Each line
    //     shows the field on every entity that has it — also entities created
    //     later, or destroyed and created again. The file reloads by itself when it
    //     is saved; the app never writes it. See parsePinList for the format.
    //   - pins: one entity + component + path, added by hand ("Pin to watch list");
    //     they last as long as the entity and component do.
    //
    //  Shown by entity (entity → component → field | value) or side by side (one
    //  value column per entity). Pinning is NOT a local edit: pinned values keep
    //  following the simulation. A footer reports lines that match nothing.
    //
    //  Persistence: the view and the column split are saved under settingsGroup(),
    //  "rpe/PinnedProperties" by default, and loaded when the widget is created.
    //  Where:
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
            ByEntity,   // entity → component → field | value
            SideBySide, // component → field | one value column per entity
        };

        // One line of a pin list file that names a field (see parsePinList).
        struct PinListEntry
        {
            int line = 0;      // 1-based line number in the file
            QString text;      // the line as written (trimmed, comment removed)
            QString group;     // the [Title] above it; empty before the first one
            QString component; // the text before the first '.'
            QString field;     // the rest: a property-grid path ("gear.[0].load")
            bool valid = false; // false: not "Component.field"
            bool operator==(const PinListEntry& o) const
            {
                return line == o.line && text == o.text && group == o.group && component == o.component
                    && field == o.field && valid == o.valid;
            }
        };
        struct PinList
        {
            QVector<PinListEntry> entries; // field lines, in file order
            QStringList groups;            // [Title]s, in file order
        };

        explicit PinnedPropertiesWidget(QWidget* parent = nullptr);
        ~PinnedPropertiesWidget() override;

        // Share the producer's channel (values in, edits out). setMirror is a
        // convenience for setChannel(mirror->channel()).
        void setMirror(EcsMirror* mirror);
        void setChannel(std::shared_ptr<MirrorChannel> channel);

        // The pins added by hand (the pin list file's rows are not in here).
        QVector<MirrorChannel::PinKey> pins() const;
        // True if the property is in the list: pinned by hand or by the pin list file.
        bool isPinned(qulonglong entity, const QString& component, const QString& path) const;
        // Paths in the list for one entity+component (both kinds) — for tinting
        // rows in a property tree.
        QSet<QString> pinnedPaths(qulonglong entity, const QString& component) const;

        // ── Pin list file ────────────────────────────────────────────────────────
        // The format, one item per line:
        //   Component.field      a field to show, on every entity that has it. The
        //                        component is the text before the first '.' (a
        //                        scoped name uses "::": sim::FlightData.altitude);
        //                        the field is the rest, in property-grid path syntax
        //                        (gear.[0].load). '*' / '?' work in the component.
        //   [Title]              starts a group
        //   # ...                a comment (also after an entry)
        // Blank lines are ignored. The order of the file is the order on screen.
        static PinList parsePinList(const QString& text);

        // Watch this file ("" = none). It is read now and again whenever it is
        // saved (also when an editor saves by replacing the file, or the file is
        // created later). The app never writes it.
        void setPinListFile(const QString& path);
        QString pinListFile() const
        {
            return _pinListPath;
        }
        // Read the file again now (normally not needed: saving it is enough).
        void reloadPinList();
        // The file's field lines as last read.
        QVector<PinListEntry> pinListEntries() const
        {
            return _pinList.entries;
        }
        // Lines that show nothing right now: not "Component.field", or no entity
        // has that component and field. Empty while the first answer from the
        // simulation is still on its way, and without a channel only the
        // malformed lines are reported.
        QVector<PinListEntry> unmatchedPinListLines() const;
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
        // The filter / view row.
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
        void pin(qulonglong entity, const QString& entityLabel, const QString& component, const QString& path, qulonglong rawId = 0);
        void unpin(qulonglong entity, const QString& component, const QString& path);
        // Remove every pin added by hand (the pin list file's rows stay).
        void clearPins();
        // One poll cycle (also runs on the internal ~30 Hz timer). Public so tests
        // and hosts can force an immediate refresh.
        void pollNow();

    signals:
        // The set of rows changed (a pin, or what the pin list file resolves to).
        void pinsChanged();
        // The pin list file was (re)read and its content changed.
        void pinListChanged();

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override;

    private slots:
        void _onContextMenu(const QPoint& pos);

    public:
        // One watched target (internal; public only for the cell delegate).
        struct Row
        {
            MirrorChannel::PinKey key;
            QString entityLabel;
            int rule = -1;        // >= 0: put here by pin list rule #rule
            int manualOrder = -1; // >= 0: pinned by hand (in this order)
            QString text;         // the value as shown
            bool missing = false; // the path doesn't resolve right now
            bool whole = false;   // a whole array / struct (a summary)
            QString readOnly;     // why it can't be edited (empty: it can)
            QString compLabel;    // the component as shown
            QString field;        // the path as shown
        };

    private:
        void _setupUi();
        void _pushPins(); // send the hand-made pin set to the channel
        void _pushRules();
        void _setPinList(const PinList& list, bool fileOk);
        void _watchPinListFile();
        void _updateFooter();
        void _syncRows();    // rows = pins ∪ pin list targets
        void _rebuildView(); // the tree from the rows
        void _applyFilter();
        void _applyColumnSplit();
        void _showRowValue(const Row& row);
        void _initRow(Row& row) const;
        void _markWhole(Row& row, rttr::type type) const;
        void _commitValueEdit(const QString& key, const rttr::variant& v);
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
        };

        std::shared_ptr<MirrorChannel> _channel;
        QLabel* _title = nullptr;
        QWidget* _toolbar = nullptr;
        QLineEdit* _filter = nullptr;
        QComboBox* _viewCombo = nullptr;
        QTreeWidget* _tree = nullptr;
        QLabel* _footer = nullptr;
        QTimer* _timer = nullptr;
        QTimer* _saveTimer = nullptr;

        QVector<ManualPin> _manual;
        int _manualSeq = 0;

        // The pin list file and what it resolves to.
        QString _pinListPath;
        PinList _pinList;
        bool _pinListFileOk = true; // the file could be read (or no file is set)
        QFileSystemWatcher* _watcher = nullptr;
        QTimer* _reloadTimer = nullptr;
        QVector<MirrorChannel::AutoPinRule> _rules; // one per distinct Component.field
        QVector<int> _entryRule;                    // pin list entry → rule (-1: malformed)
        bool _targetsPending = false; // the rules changed; the producer hasn't answered yet
        QVector<MirrorChannel::AutoPinTarget> _autoTargets;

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
        int _releaseHandle = 0;
    };

} // namespace rpe
