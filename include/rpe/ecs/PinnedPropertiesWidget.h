#pragma once

#include "rpe/core/rttr_prelude.h"

#include "rpe/ecs/MirrorChannel.h"

#include <QByteArray>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QSettings>
#include <QWidget>

#include <memory>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class QTimer;

namespace rpe
{

    class EcsMirror;

    // An auto-pin rule: watch `field` on every entity that has a component matching
    // `component` ('*' / '?' allowed), optionally only entities whose name matches
    // `entity`. See MirrorChannel::AutoPinRule.
    using AutoPinRule = MirrorChannel::AutoPinRule;

    // ─────────────────────────────────────────────────────────────────────────────
    //  PinnedPropertiesWidget — a WATCH LIST of pinned properties, across any
    //  number of entities and components, each row showing the live value and
    //  (optionally) editing it in place.
    //
    //  Two kinds of rows:
    //   - pins: one entity + component + path, added by hand ("Pin to watch list");
    //     they last as long as the entity and component do;
    //   - auto-pins: RULES (component + field, no entity) that put the field of
    //     every entity having it in the list — also entities created later, or
    //     destroyed and created again. Rules are kept across runs (see below).
    //
    //  Shown by entity (entity → component → field | value) or side by side (one
    //  value column per entity). Pinning is NOT a local edit: pinned values keep
    //  following the simulation.
    //
    //  Persistence: the auto-pin rules, the view and the column split are saved
    //  under settingsGroup(), "rpe/PinnedProperties" by default, and loaded when
    //  the widget is created. Nothing to wire. Where:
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

        explicit PinnedPropertiesWidget(QWidget* parent = nullptr);
        ~PinnedPropertiesWidget() override;

        // Share the producer's channel (values in, edits out). setMirror is a
        // convenience for setChannel(mirror->channel()).
        void setMirror(EcsMirror* mirror);
        void setChannel(std::shared_ptr<MirrorChannel> channel);

        // The pins added by hand (auto-pin targets are not in here).
        QVector<MirrorChannel::PinKey> pins() const;
        // True if the property is in the list: pinned by hand or by an auto-pin rule.
        bool isPinned(qulonglong entity, const QString& component, const QString& path) const;
        // Paths in the list for one entity+component (pins and auto-pins) — for
        // tinting rows in a property tree.
        QSet<QString> pinnedPaths(qulonglong entity, const QString& component) const;

        // ── Auto-pins ────────────────────────────────────────────────────────────
        QVector<AutoPinRule> autoPins() const;
        // Replace / add / remove rules. Saved (see settingsGroup()).
        void setAutoPins(const QVector<AutoPinRule>& rules);
        bool addAutoPin(const AutoPinRule& rule); // false: empty or already there
        void removeAutoPin(int index);
        // Remove the rule that put this target in the list. False if none did.
        bool removeAutoPinFor(qulonglong entity, const QString& component, const QString& path);
        bool isAutoPinned(qulonglong entity, const QString& component, const QString& path) const;
        QSet<QString> autoPinnedPaths(qulonglong entity, const QString& component) const;
        // The rules used while none were saved yet (first run, or never changed),
        // and by the dialog's "Restore defaults". Not saved themselves: a later
        // default list applies as long as the user hasn't changed the rules.
        void setDefaultAutoPins(const QVector<AutoPinRule>& rules);
        QVector<AutoPinRule> defaultAutoPins() const;

        // Rules as JSON — what Export… / Import… in the dialog write and read:
        // { "autoPins": [ { "component": "...", "field": "...", "entity": "..." } ] }
        static QByteArray autoPinsToJson(const QVector<AutoPinRule>& rules);
        static QVector<AutoPinRule> autoPinsFromJson(const QByteArray& json, bool* ok = nullptr);

        // ── View ─────────────────────────────────────────────────────────────────
        void setViewMode(ViewMode mode);
        ViewMode viewMode() const
        {
            return _mode;
        }
        // The built-in "Pinned properties" title row. Hide it when the host already
        // titles the widget (e.g. a dock tab), so it isn't shown twice.
        void setTitleVisible(bool visible);
        // The filter / view / "Auto-pins…" row.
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
        // Remove every pin added by hand (auto-pins stay — they are rules).
        void clearPins();
        // Open the auto-pin rules dialog.
        void editAutoPins();
        // One poll cycle (also runs on the internal ~30 Hz timer). Public so tests
        // and hosts can force an immediate refresh.
        void pollNow();

    signals:
        // The set of rows changed (a pin, or what the auto-pins resolve to).
        void pinsChanged();
        void autoPinsChanged();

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
            int rule = -1;        // >= 0: put here by auto-pin rule #rule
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
        void _pushAutoPins();
        void _rulesChanged(const QVector<AutoPinRule>& old, bool save);
        void _syncRows();    // rows = pins ∪ auto targets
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
        bool _applyState(const QByteArray& state, bool includeRules);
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
        QPushButton* _rulesButton = nullptr;
        QTreeWidget* _tree = nullptr;
        QTimer* _timer = nullptr;
        QTimer* _saveTimer = nullptr;

        QVector<ManualPin> _manual;
        int _manualSeq = 0;
        QVector<AutoPinRule> _rules;
        QVector<AutoPinRule> _defaults;
        bool _rulesSaved = false; // the user's own rules are in the settings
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
