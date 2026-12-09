// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 4 — Qt table model backed by EntryMetadata + DirectoryWatcher.
//
// Reference basis:
//   - src/Files.App/ViewModels/ShellViewModel.cs — populates listed items from
//     enumeration, listens to DirectoryChangeMonitor batches, applies Created /
//     Modified / Deleted / Renamed / MovedIn / MovedOut updates in place, and
//     performs a bulk refresh on rescan/overflow.
//   - src/Files.App/Utils/Storage/Collection/BulkConcurrentObservableCollection.cs
//     — bulk reload resets once rather than firing N individual notifications.
//   - src/Files.App/Utils/Storage/Enumerators/Win32StorageEnumerator.cs —
//     FileSizeBytes = 0 and blank Size display cell for folders; hidden entries
//     carry DimItemOpacity rather than vanishing when dotfiles are shown;
//     broken links remain visible (D2).
//   - src/Files.App/Data/Items/DriveItem.cs / DrivesViewModel.cs — read-only
//     drive row summary helper (`formatDriveSummary`) showing capacity only
//     when `MountInfo::hasCapacity()` is true.
//
// Ordering invariant (AGENTS.md & Module 3):
//   This source model owns NO ordering. Rows stay in enumeration/insertion
//   order; `sort()` is an intentional no-op. Name, Size, and Date modified
//   sorting are performed exclusively by `NameOrderProxyModel` using raw
//   `fileName()`, `groupsWithDirectories()`, `sizeBytes()`, and
//   `lastModified()` providers.

#pragma once

#include "../fs/directory_enumeration.h"
#include "../fs/directory_watcher.h"
#include "../fs/entry_metadata.h"
#include "../fs/file_operations.h"
#include "../fs/mount_discovery.h"
#include "entry_model_roles.h"

#include <QAbstractTableModel>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

namespace files::core {

// Formats one read-only sidebar Drives row from `MountInfo`, matching the
// reference's `DriveItem.ShowDriveDetails` rule: capacity (`used / total`) is
// included if and only if `mount.hasCapacity()` is true. Pseudo filesystems
// are filtered upstream by `discoverMounts()`.
QString formatDriveSummary(const files::fs::MountInfo &mount);

class FsEntryModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column {
        NameColumn = 0,
        SizeColumn = 1,
        TypeColumn = 2,
        DateModifiedColumn = 3,
        ColumnCount = 4
    };

    enum Role {
        FilePathRole = FilePathDataRole,
        FileNameRole = FileNameDataRole,
        IsDirectoryRole = IsDirectoryDataRole,
        IsHiddenRole = IsDotFileDataRole,
        IsBrokenLinkRole = IsBrokenLinkDataRole,
        SizeBytesRole = SizeBytesDataRole,
        LastModifiedRole = LastModifiedDataRole,
        IsExplicitHiddenRole = IsExplicitHiddenDataRole
    };

    explicit FsEntryModel(const QString &sandboxRoot, QObject *parent = nullptr);
    ~FsEntryModel() override;

    // Configures `DirectoryWatcher::Options` before or while watching (used by
    // deterministic headless tests to shorten `coalesceWindowMs`; does NOT add
    // a second timer on top of `DirectoryWatcher`).
    void setWatchOptions(const files::fs::DirectoryWatcher::Options &options);
    files::fs::DirectoryWatcher::Options watchOptions() const;

    // Enumerates `directoryPath` via `files::fs::listDirectory()`, populates
    // the model in a single `beginResetModel`/`endResetModel` pass, and
    // re-targets the single active `DirectoryWatcher` watch onto the new
    // directory (dropping the previous watch first so descriptors never leak).
    // Rejects paths outside `sandboxRoot()` when `sandboxRoot()` is non-empty.
    bool setRootPath(const QString &directoryPath,
                     files::fs::DirectoryError *errorOut = nullptr);

    QString rootPath() const { return m_rootPath; }
    QString sandboxRoot() const { return m_sandboxRoot; }
    files::fs::DirectoryError lastDirectoryError() const { return m_lastDirectoryError; }
    int unreadableEntryCount() const { return m_unreadableEntryCount; }

    // Explicit hidden markers (for example a parent `.hidden` file or a future
    // provider flag) are supplied by presentation/integration code. The model
    // reports them through IsExplicitHiddenRole; it does not hide rows itself.
    void setExplicitlyHiddenPaths(const QSet<QString> &absolutePaths);

    // Containment check backed by `files::fs` (`isCanonicalPathInside` for
    // existing targets, lexical + canonical parent check for symlinks inside
    // the sandbox so broken symlinks inside the fixture remain operable).
    bool isWithinSandbox(const QString &path) const;

    // Re-enumerates `rootPath()` via `listDirectory()` and reconciles the row
    // list in place (removing vanished entries, updating surviving entries that
    // changed, and inserting newly discovered entries) without resetting the
    // model when `rootPath()` is still readable. Also re-establishes the
    // directory watch if a prior `WatchInvalidated` dropped it.
    bool reconcileWithFilesystem(files::fs::DirectoryError *errorOut = nullptr);

    // Raw entry accessors wired to `NameOrderProxyModel` providers and shell
    // actions. Always read `EntryMetadata` directly — never localized strings.
    const files::fs::EntryMetadata *entryAt(int row) const;
    const files::fs::EntryMetadata *entryAt(const QModelIndex &index) const;
    int rowForName(const QString &name) const;

    QString filePath(const QModelIndex &index) const;
    QString fileName(const QModelIndex &index) const;
    bool isDir(const QModelIndex &index) const;
    qint64 sizeBytes(const QModelIndex &index) const;
    QDateTime lastModified(const QModelIndex &index) const;
    bool isHiddenEntry(const QModelIndex &index) const;
    bool isBrokenLink(const QModelIndex &index) const;

    // Single-item F2 rename gate matching the prototype shell's safety rule:
    // only the explicitly armed row inside `sandboxRoot()` is editable, and
    // `setData(..., Qt::EditRole)` delegates to `files::fs::renameItem` with
    // `ConflictPolicy::Fail` (never silently overwriting).
    bool armRename(const QModelIndex &index);
    void cancelRename();
    files::fs::ItemResult lastRenameResult() const { return m_lastRenameResult; }

    // Applies a `WatchBatch` directly (connected automatically to the owned
    // `DirectoryWatcher::batchReady`, and exposed for deterministic tests).
    void applyWatchBatch(const files::fs::WatchBatch &batch);

    // Access to the owned `DirectoryWatcher` for diagnostics and test hooks
    // (`watchCount()`, `hasInotifyDescriptor()`, `injectOverflow()`, `flush()`).
    files::fs::DirectoryWatcher &watcher() { return *m_watcher; }
    const files::fs::DirectoryWatcher &watcher() const { return *m_watcher; }
    int activeWatchId() const { return m_watchId; }

    // QAbstractTableModel interface
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value,
                 int role = Qt::EditRole) override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

signals:
    void directoryLoadFailed(const QString &path, const files::fs::DirectoryError &error);
    void watchErrorOccurred(const files::fs::WatchError &error);
    void renameFailed(const files::fs::ItemResult &result);

private:
    void rebuildIndexByName();
    void insertEntry(const files::fs::EntryMetadata &entry);
    void removeEntryAt(int row);
    void updateEntryAt(int row, const files::fs::EntryMetadata &updated);
    void refreshOrInsertName(const QString &name);
    void handleRenamedEvent(const QString &oldName, const QString &newName);
    void installWatchForRoot();
    void dropActiveWatch();

    static bool metadataEquals(const files::fs::EntryMetadata &a,
                               const files::fs::EntryMetadata &b);
    static QString describeType(const files::fs::EntryMetadata &entry);

    QString m_sandboxRoot;
    QString m_rootPath;
    QSet<QString> m_explicitlyHiddenPaths;
    QVector<files::fs::EntryMetadata> m_entries;
    QHash<QString, int> m_rowByName;
    files::fs::DirectoryError m_lastDirectoryError;
    int m_unreadableEntryCount = 0;

    QString m_renameArmedPath;
    files::fs::ItemResult m_lastRenameResult;

    files::fs::DirectoryWatcher *m_watcher = nullptr;
    int m_watchId = -1;
};

} // namespace files::core
