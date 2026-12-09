// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 5, slice 3 — typed preference adapters on top of SettingsStore.
// Every persistent JSON document here is read and written through the store's
// schema, lock, raw-token merge, backup, and atomic-replacement machinery.

#pragma once

#include "settings/preference_types.h"
#include "settings/settings_store.h"

#include <QByteArray>
#include <QVector>

#include <functional>
#include <optional>

namespace files::settings {

struct PreferenceWriteResult {
    bool ok = false;
    QString message;
    FlushResult persistence;
};

// Device/inode pair observed for an existing non-symlink directory. Adapters
// re-stat the current path without following symlinks before using a supplied
// identity as a rename hint, so stale/reused inode values cannot redirect a
// lookup to another directory.
struct FolderIdentity {
    quint64 device = 0;
    quint64 inode = 0;
    bool valid = false;
};

FolderIdentity directoryIdentityNoFollow(const QString &absolutePath);
QString normalizedAbsolutePath(const QString &path);

struct LayoutPreferencesDefaults {
    qint64 layoutMode = 5;
    qint64 sortOption = 0;
    QString sortPropertyId;
    qint64 sortDirection = 0;
    bool sortDirectoriesAlongsideFiles = false;
    bool sortFilesFirst = false;
    qint64 groupOption = 0;
    QString groupPropertyId;
    qint64 groupDirection = 0;
    qint64 groupByDateUnit = 0;
    QStringList columns;
    QStringList columnOrder;
};

LayoutPreferencesDefaults layoutDefaultsFromSettings(const SettingsStore &globalSettings);

// Raw-preserving value object for the reference's LayoutPreferencesItem. Known
// properties have typed accessors; unknown members and unknown enum integers
// remain in `m_fields` unchanged. Missing per-folder values read from the
// global LayoutSettingsService snapshot supplied at construction.
class LayoutPreferencesItem {
public:
    explicit LayoutPreferencesItem(LayoutPreferencesDefaults defaults = {});

    static LayoutPreferencesItem fromJson(const JsonToken &token,
                                          const LayoutPreferencesDefaults &defaults,
                                          bool *ok);
    JsonToken toJson() const;

    bool sortDirectoriesAlongsideFiles() const;
    bool sortFilesFirst() const;
    bool isAdaptiveLayoutOverridden() const;
    qint64 layoutMode() const;
    qint64 directorySortOption() const;
    QString directorySortPropertyId() const;
    qint64 directorySortDirection() const;
    qint64 directoryGroupDirection() const;
    qint64 directoryGroupOption() const;
    QString directoryGroupPropertyId() const;
    qint64 directoryGroupByDateUnit() const;

    void setSortDirectoriesAlongsideFiles(bool value);
    void setSortFilesFirst(bool value);
    void setIsAdaptiveLayoutOverridden(bool value);
    void setLayoutMode(qint64 value);
    void setDirectorySortOption(qint64 value);
    void setDirectorySortPropertyId(const QString &value);
    void setDirectorySortDirection(qint64 value);
    void setDirectoryGroupDirection(qint64 value);
    void setDirectoryGroupOption(qint64 value);
    void setDirectoryGroupPropertyId(const QString &value);
    void setDirectoryGroupByDateUnit(qint64 value);

    // The reference serializes ColumnsViewModel.Columns as
    // "columnId|width|visible" strings and ColumnOrder as string ids.
    QStringList columns() const;
    QStringList columnOrder() const;
    void setColumns(const QStringList &values);
    void setColumnOrder(const QStringList &values);
    bool hasField(const QString &name) const { return m_fields.contains(name); }

private:
    FlatJsonObject columnsViewModelForWrite() const;

    LayoutPreferencesDefaults m_defaults;
    FlatJsonObject m_fields;
    bool m_columnsDirty = false;
};

struct LayoutLookupResult {
    LayoutPreferencesItem preferences;
    bool found = false;
    bool matchedByIdentity = false;
    QString lastKnownPath;
};

class LayoutPreferencesStore {
public:
    LayoutPreferencesStore(const SettingsRoots &roots,
                           const SettingsStore &globalSettings,
                           SettingsStoreOptions options = {});

    SettingsDiagnostic load();
    LayoutLookupResult preferencesForPath(const QString &path,
                                          const FolderIdentity &identity = {});
    PreferenceWriteResult save(const QString &path,
                               const FolderIdentity &identity,
                               const LayoutPreferencesItem &preferences);
    QString path() const { return m_store.path(); }
    SettingsStore &underlyingStore() { return m_store; }

private:
    SettingsStore m_store;
    LayoutPreferencesDefaults m_defaults;
    bool m_syncAcrossDirectories = false;
};

struct FileTagDefinition {
    QString uid;
    QString name;
    QString colorString;
    FlatJsonObject serializedFields; // includes unknown definition members
};

class FileTagDefinitionsStore {
public:
    FileTagDefinitionsStore(const SettingsRoots &roots, SettingsStoreOptions options = {});

    SettingsDiagnostic load();
    QVector<FileTagDefinition> definitions(QString *error = nullptr);
    PreferenceWriteResult saveDefinitions(const QVector<FileTagDefinition> &definitions);
    static QVector<FileTagDefinition> builtInDefaults();
    QString path() const { return m_store.path(); }

private:
    SettingsStore m_store;
};

class FavoritesStore {
public:
    FavoritesStore(const SettingsRoots &roots, SettingsStoreOptions options = {});

    SettingsDiagnostic load();
    QStringList paths();
    PreferenceWriteResult add(const QString &absolutePath);
    PreferenceWriteResult remove(const QString &absolutePath);
    PreferenceWriteResult move(const QString &absolutePath, int newIndex);
    QString path() const { return m_store.path(); }

private:
    SettingsStore m_store;
};

struct ActionWithParameterItem {
    QString commandCode;
    QString keyBinding;
    QString commandParameter;
    FlatJsonObject serializedFields; // unknown action members round-trip

    bool isUnbound() const { return keyBinding.isEmpty(); }
};

struct ActionBindings {
    bool useDefaults = true; // missing/null/empty ActionsV2 means all defaults
    QVector<ActionWithParameterItem> records;
    QVector<JsonToken> opaqueRecords; // malformed/future records are never discarded
    QString diagnostic;
};

struct ToolbarItemSettingsEntry {
    std::optional<QString> commandCode;
    std::optional<QString> commandGroup;
    bool showIcon = true;
    bool showLabel = false;
    FlatJsonObject serializedFields; // unknown toolbar members round-trip
};

struct ToolbarItemsRead {
    QVector<ToolbarItemSettingsEntry> records;
    QVector<JsonToken> opaqueRecords;
    bool found = false;
    QString diagnostic;
};

class ActionSettingsAdapter {
public:
    static ActionBindings actions(const SettingsStore &store);
    static PreferenceWriteResult setActions(SettingsStore &store, const ActionBindings &actions);

    static ToolbarItemsRead toolbarItems(const SettingsStore &store, const QString &context);
    static PreferenceWriteResult setToolbarItems(SettingsStore &store,
                                                 const QString &context,
                                                 const ToolbarItemsRead &items);

    static QStringList lastKnownToolbarDefaults(const SettingsStore &store,
                                                const QString &context,
                                                bool *ok = nullptr);
    static PreferenceWriteResult setLastKnownToolbarDefaults(SettingsStore &store,
                                                              const QString &context,
                                                              const QStringList &commandCodes);
};

class ContextMenuSettingsAdapter {
public:
    // Only reference-defined context-menu visibility keys are accepted.
    static QStringList keys();
    static bool isKnownKey(const QString &key);
    static SettingsRead<bool> read(const SettingsStore &store, const QString &key);
    static PreferenceWriteResult write(SettingsStore &store, const QString &key, bool value);
};

SortOptionsSnapshot resolveSortOptions(const SettingsStore &globalSettings,
                                       const LayoutPreferencesItem *folderPreferences = nullptr);

constexpr const char kFileTagsXattrName[] = "user.files.tags";

enum class TagAssociationBackend { None, Xattr, DataFallback };

struct TagAssociationReadResult {
    bool ok = false;
    QStringList tagUids;
    TagAssociationBackend backend = TagAssociationBackend::None;
    int errnoValue = 0;
    QString message;
};

struct TagAssociationWriteResult {
    bool ok = false;
    TagAssociationBackend backend = TagAssociationBackend::None;
    int errnoValue = 0;
    QString message;
    bool partial = false; // xattr succeeded but fallback-index cleanup failed
    PreferenceWriteResult fallbackPersistence;
};

// Hooks return errno values (0 on success; ENODATA on a missing xattr). The
// default path walks the parent without following symlinks, opens the entry
// with O_NOFOLLOW, and uses fgetxattr/fsetxattr/fremovexattr on that descriptor.
// Tests inject ENOTSUP deterministically without relying on the host filesystem.
struct XattrHooks {
    std::function<int(const QString &path, QByteArray *value)> read;
    std::function<int(const QString &path, const QByteArray &value)> write;
    std::function<int(const QString &path)> remove;
};

class FileTagAssociationStore {
public:
    FileTagAssociationStore(const SettingsRoots &roots,
                            XattrHooks hooks = {},
                            SettingsStoreOptions options = {});

    TagAssociationReadResult tagsForPath(const QString &absolutePath);
    TagAssociationWriteResult setTags(const QString &absolutePath, const QStringList &tagUids);
    QString fallbackPath() const { return m_fallback.path(); }

private:
    PreferenceWriteResult updateFallback(const QString &path,
                                         const FolderIdentity &identity,
                                         const QStringList &tagUids,
                                         bool removeRecord);
    TagAssociationReadResult readFallback(const QString &path,
                                          const FolderIdentity &identity);

    SettingsStore m_fallback;
    XattrHooks m_hooks;
};

} // namespace files::settings
