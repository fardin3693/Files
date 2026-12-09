// Copyright (c) Files Community. Licensed under the MIT License.
#include "fs_entry_model.h"

#include "../fs/path_semantics.h"

#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QLocale>
#include <QMimeDatabase>
#include <QMimeType>
#include <QPalette>
#include <QSet>

namespace files::core {

namespace {

// Reference opacity for hidden items (`Constants.UI.DimItemOpacity` = 0.5 in
// `src/Files.App/Constants.cs`). Qt Widgets table cells have no per-row opacity
// property without a custom item delegate, so dimming blends the active
// palette's `WindowText` alpha to 50% (preserving contrast in both dark and
// light palettes).
QBrush dimmedForegroundBrush()
{
    const QPalette palette = QApplication::palette();
    QColor color = palette.color(QPalette::Normal, QPalette::WindowText);
    color.setAlphaF(0.5);
    return QBrush(color);
}

QString formatByteCount(quint64 bytes)
{
    return QLocale().formattedDataSize(static_cast<qint64>(bytes),
                                       1,
                                       QLocale::DataSizeIecFormat);
}

} // namespace

QString formatDriveSummary(const files::fs::MountInfo &mount)
{
    const QString name = mount.displayName();
    const QString fsType = mount.filesystemType;

    // Reference (`DriveItem.cs`): `ShowDriveDetails => MaxSpace.Bytes > 0`
    // (`mount.hasCapacity()`). When capacity is unavailable or zero, omit used/
    // total completely rather than claiming "0 B / 0 B".
    if (mount.hasCapacity()) {
        const QString used = formatByteCount(mount.capacity.usedBytes());
        const QString total = formatByteCount(mount.capacity.totalBytes);
        return QStringLiteral("%1 (%2) — %3 / %4")
            .arg(name, fsType, used, total);
    }

    return QStringLiteral("%1 (%2)").arg(name, fsType);
}

FsEntryModel::FsEntryModel(const QString &sandboxRoot, QObject *parent)
    : QAbstractTableModel(parent),
      m_sandboxRoot(sandboxRoot.isEmpty()
                        ? QString()
                        : files::fs::canonicalPath(sandboxRoot)),
      m_watcher(new files::fs::DirectoryWatcher(this))
{
    connect(m_watcher, &files::fs::DirectoryWatcher::batchReady,
            this, &FsEntryModel::applyWatchBatch);
}

FsEntryModel::~FsEntryModel()
{
    if (m_watcher)
        m_watcher->stop();
}

void FsEntryModel::setWatchOptions(const files::fs::DirectoryWatcher::Options &options)
{
    m_watcher->setOptions(options);
}

files::fs::DirectoryWatcher::Options FsEntryModel::watchOptions() const
{
    return m_watcher->options();
}

void FsEntryModel::setExplicitlyHiddenPaths(const QSet<QString> &absolutePaths)
{
    QSet<QString> normalizedPaths;
    for (const QString &path : absolutePaths) {
        if (files::fs::isAbsolutePath(path))
            normalizedPaths.insert(files::fs::normalizePath(path));
    }
    if (normalizedPaths == m_explicitlyHiddenPaths)
        return;
    m_explicitlyHiddenPaths = std::move(normalizedPaths);
    if (!m_entries.isEmpty()) {
        emit dataChanged(index(0, 0), index(m_entries.size() - 1, ColumnCount - 1),
                         { IsExplicitHiddenRole });
    }
}

bool FsEntryModel::isWithinSandbox(const QString &path) const
{
    if (path.isEmpty())
        return false;
    if (m_sandboxRoot.isEmpty())
        return true;

    const QString normalized = files::fs::normalizePath(path);
    if (normalized.isEmpty())
        return false;

    const files::fs::EntryMetadata meta = files::fs::readEntryMetadata(normalized);
    if (meta.source == files::fs::MetadataSource::Lstat && meta.isSymlink) {
        const QString parentCanon = files::fs::canonicalPath(files::fs::parentPath(normalized));
        if (parentCanon.isEmpty() || !files::fs::isPathInside(parentCanon, m_sandboxRoot))
            return false;
        const QString projectedTarget = files::fs::isAbsolutePath(meta.linkTarget)
            ? files::fs::normalizePath(meta.linkTarget)
            : files::fs::normalizePath(files::fs::joinPath(parentCanon, meta.linkTarget));
        if (!files::fs::isPathInside(projectedTarget, m_sandboxRoot))
            return false;
        if (meta.linkState == files::fs::LinkState::Resolved)
            return files::fs::isCanonicalPathInside(normalized, m_sandboxRoot);
        return true;
    }

    return files::fs::isCanonicalPathInside(normalized, m_sandboxRoot);
}

bool FsEntryModel::setRootPath(const QString &directoryPath,
                               files::fs::DirectoryError *errorOut)
{
    cancelRename();

    if (directoryPath.isEmpty()) {
        files::fs::DirectoryError err;
        err.kind = files::fs::DirectoryErrorKind::InvalidArgument;
        err.errnoValue = EINVAL;
        err.message = QStringLiteral("empty directory path");
        m_lastDirectoryError = err;
        if (errorOut)
            *errorOut = err;
        emit directoryLoadFailed(directoryPath, err);
        return false;
    }

    if (!m_sandboxRoot.isEmpty() && !isWithinSandbox(directoryPath)) {
        files::fs::DirectoryError err;
        err.kind = files::fs::DirectoryErrorKind::PermissionDenied;
        err.errnoValue = EPERM;
        err.message = QStringLiteral("directory is outside sandboxRoot");
        m_lastDirectoryError = err;
        if (errorOut)
            *errorOut = err;
        emit directoryLoadFailed(directoryPath, err);
        return false;
    }

    const QString targetPath = !m_sandboxRoot.isEmpty()
        ? files::fs::canonicalPath(directoryPath)
        : files::fs::normalizePath(directoryPath);
    if (targetPath.isEmpty()) {
        files::fs::DirectoryError err;
        err.kind = files::fs::DirectoryErrorKind::NotFound;
        err.errnoValue = ENOENT;
        err.message = QStringLiteral("directory does not exist");
        m_lastDirectoryError = err;
        if (errorOut)
            *errorOut = err;
        emit directoryLoadFailed(directoryPath, err);
        return false;
    }

    const files::fs::DirectoryListing listing = files::fs::listDirectory(targetPath);
    if (listing.failed()) {
        m_lastDirectoryError = listing.cause;
        if (errorOut)
            *errorOut = listing.cause;
        emit directoryLoadFailed(targetPath, listing.cause);
        return false;
    }

    dropActiveWatch();

    beginResetModel();
    m_rootPath = listing.path;
    m_entries = listing.entries;
    m_unreadableEntryCount = listing.unreadableEntryCount;
    m_lastDirectoryError = files::fs::DirectoryError();
    rebuildIndexByName();
    endResetModel();

    installWatchForRoot();

    if (errorOut)
        *errorOut = files::fs::DirectoryError();
    return true;
}

bool FsEntryModel::reconcileWithFilesystem(files::fs::DirectoryError *errorOut)
{
    if (m_rootPath.isEmpty())
        return false;

    const files::fs::DirectoryListing listing = files::fs::listDirectory(m_rootPath);
    if (listing.failed()) {
        m_lastDirectoryError = listing.cause;
        if (errorOut)
            *errorOut = listing.cause;
        emit directoryLoadFailed(m_rootPath, listing.cause);
        return false;
    }

    m_lastDirectoryError = files::fs::DirectoryError();
    m_unreadableEntryCount = listing.unreadableEntryCount;

    QHash<QString, files::fs::EntryMetadata> diskByName;
    diskByName.reserve(listing.entries.size());
    for (const files::fs::EntryMetadata &entry : listing.entries)
        diskByName.insert(entry.name, entry);

    // 1. Remove rows that vanished from disk (reverse order so earlier indices
    //    stay valid across each `beginRemoveRows`/`endRemoveRows`).
    for (int row = m_entries.size() - 1; row >= 0; --row) {
        if (!diskByName.contains(m_entries[row].name))
            removeEntryAt(row);
    }

    // 2. Update surviving rows whose metadata changed.
    QSet<QString> existingNames;
    existingNames.reserve(m_entries.size());
    for (int row = 0; row < m_entries.size(); ++row) {
        const QString &name = m_entries[row].name;
        existingNames.insert(name);
        const files::fs::EntryMetadata &fresh = diskByName.value(name);
        if (!metadataEquals(m_entries[row], fresh))
            updateEntryAt(row, fresh);
    }

    // 3. Insert newly arrived entries in enumeration order.
    for (const files::fs::EntryMetadata &entry : listing.entries) {
        if (!existingNames.contains(entry.name))
            insertEntry(entry);
    }

    // If the active watch was dropped by `WatchInvalidated` (for example, the
    // watched directory was replaced at the same path), re-establish it now.
    if (m_watchId < 0 || m_watcher->watchCount() == 0)
        installWatchForRoot();

    if (errorOut)
        *errorOut = files::fs::DirectoryError();
    return true;
}

const files::fs::EntryMetadata *FsEntryModel::entryAt(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return nullptr;
    return &m_entries.at(row);
}

const files::fs::EntryMetadata *FsEntryModel::entryAt(const QModelIndex &index) const
{
    if (!index.isValid() || index.parent().isValid())
        return nullptr;
    return entryAt(index.row());
}

int FsEntryModel::rowForName(const QString &name) const
{
    return m_rowByName.value(name, -1);
}

QString FsEntryModel::filePath(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->path : QString();
}

QString FsEntryModel::fileName(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->name : QString();
}

bool FsEntryModel::isDir(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->groupsWithDirectories() : false;
}

qint64 FsEntryModel::sizeBytes(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->sizeBytes : 0;
}

QDateTime FsEntryModel::lastModified(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->lastModified : QDateTime();
}

bool FsEntryModel::isHiddenEntry(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->isHidden : false;
}

bool FsEntryModel::isBrokenLink(const QModelIndex &index) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    return entry ? entry->isBrokenLink()
                     || entry->linkState == files::fs::LinkState::TargetLoop
                 : false;
}

bool FsEntryModel::armRename(const QModelIndex &index)
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    if (!entry || entry->path.isEmpty() || !isWithinSandbox(entry->path)) {
        m_renameArmedPath.clear();
        return false;
    }
    // Never allow editing the sandbox root itself.
    if (!m_sandboxRoot.isEmpty() && files::fs::samePath(entry->path, m_sandboxRoot)) {
        m_renameArmedPath.clear();
        return false;
    }
    m_renameArmedPath = entry->path;
    return true;
}

void FsEntryModel::cancelRename()
{
    m_renameArmedPath.clear();
}

void FsEntryModel::applyWatchBatch(const files::fs::WatchBatch &batch)
{
    for (const files::fs::WatchError &err : batch.errors)
        emit watchErrorOccurred(err);

    if (m_rootPath.isEmpty())
        return;

    bool sawWatchInvalidated = false;
    bool sawQueueOverflow = false;
    for (const files::fs::WatchEvent &event : batch.events) {
        if (event.kind == files::fs::WatchEventKind::WatchInvalidated) {
            if (event.watchId == m_watchId
                || files::fs::samePath(event.path, m_rootPath)) {
                m_watchId = -1;
                sawWatchInvalidated = true;
            }
        } else if (event.kind == files::fs::WatchEventKind::QueueOverflow) {
            sawQueueOverflow = true;
        }
    }

    if (batch.rescanRequired || sawQueueOverflow || sawWatchInvalidated) {
        reconcileWithFilesystem();
        return;
    }

    for (const files::fs::WatchEvent &event : batch.events) {
        if (m_watchId >= 0 && event.watchId >= 0 && event.watchId != m_watchId)
            continue;

        switch (event.kind) {
        case files::fs::WatchEventKind::Created:
        case files::fs::WatchEventKind::MovedIn:
        case files::fs::WatchEventKind::Modified:
        case files::fs::WatchEventKind::AttributesChanged:
            if (!event.name.isEmpty())
                refreshOrInsertName(event.name);
            break;

        case files::fs::WatchEventKind::Deleted:
        case files::fs::WatchEventKind::MovedOut:
            if (!event.name.isEmpty()) {
                const int row = rowForName(event.name);
                if (row >= 0 && !files::fs::existsNoFollow(
                                    files::fs::joinPath(m_rootPath, event.name))) {
                    removeEntryAt(row);
                } else if (row >= 0) {
                    // Entry was immediately recreated before this batch ran;
                    // refresh its metadata rather than dropping a live file.
                    refreshOrInsertName(event.name);
                }
            }
            break;

        case files::fs::WatchEventKind::Renamed:
            handleRenamedEvent(event.oldName, event.name);
            break;

        case files::fs::WatchEventKind::WatchInvalidated:
        case files::fs::WatchEventKind::QueueOverflow:
            reconcileWithFilesystem();
            return;
        }
    }
}

int FsEntryModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_entries.size();
}

int FsEntryModel::columnCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return ColumnCount;
}

QVariant FsEntryModel::data(const QModelIndex &index, int role) const
{
    const files::fs::EntryMetadata *entry = entryAt(index);
    if (!entry)
        return QVariant();

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case NameColumn:
            return entry->name;
        case SizeColumn:
            // Reference (`Win32StorageEnumerator.cs`): folder rows display an
            // empty Size cell; files and symlinks display human-readable size
            // while sorting uses raw `sizeBytes`.
            if (entry->isDirectoryEntry() || entry->source == files::fs::MetadataSource::None)
                return QString();
            return formatByteCount(static_cast<quint64>(std::max<qint64>(0, entry->sizeBytes)));
        case TypeColumn:
            return describeType(*entry);
        case DateModifiedColumn:
            if (!entry->lastModified.isValid())
                return QString();
            return QLocale().toString(entry->lastModified.toLocalTime(), QLocale::ShortFormat);
        default:
            return QVariant();
        }
    }

    if (role == Qt::EditRole && index.column() == NameColumn)
        return entry->name;

    if (role == Qt::ForegroundRole) {
        if (entry->isHidden
            || entry->isBrokenLink()
            || entry->linkState == files::fs::LinkState::TargetLoop) {
            return dimmedForegroundBrush();
        }
        return QVariant();
    }

    if (role == Qt::TextAlignmentRole && index.column() == SizeColumn)
        return int(Qt::AlignRight | Qt::AlignVCenter);

    switch (role) {
    case FilePathRole:
        return entry->path;
    case FileNameRole:
        return entry->name;
    case IsDirectoryRole:
        return entry->groupsWithDirectories();
    case IsHiddenRole:
        return entry->isHidden;
    case IsBrokenLinkRole:
        return entry->isBrokenLink()
               || entry->linkState == files::fs::LinkState::TargetLoop;
    case SizeBytesRole:
        return entry->sizeBytes;
    case LastModifiedRole:
        return entry->lastModified;
    case IsExplicitHiddenRole:
        return m_explicitlyHiddenPaths.contains(entry->path);
    default:
        return QVariant();
    }
}

QVariant FsEntryModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);

    switch (section) {
    case NameColumn:
        return tr("Name");
    case SizeColumn:
        return tr("Size");
    case TypeColumn:
        return tr("Type");
    case DateModifiedColumn:
        return tr("Date modified");
    default:
        return QVariant();
    }
}

Qt::ItemFlags FsEntryModel::flags(const QModelIndex &index) const
{
    if (!index.isValid() || index.parent().isValid())
        return Qt::NoItemFlags;

    Qt::ItemFlags itemFlags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemNeverHasChildren;
    if (index.column() == NameColumn) {
        const files::fs::EntryMetadata *entry = entryAt(index);
        if (entry && !m_renameArmedPath.isEmpty()
            && files::fs::samePath(entry->path, m_renameArmedPath)) {
            itemFlags |= Qt::ItemIsEditable;
        }
    }
    return itemFlags;
}

bool FsEntryModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || index.column() != NameColumn)
        return false;

    const files::fs::EntryMetadata *entry = entryAt(index);
    const QString armedPath = m_renameArmedPath;
    m_renameArmedPath.clear();

    if (!entry || armedPath.isEmpty() || !files::fs::samePath(entry->path, armedPath))
        return false;

    const QString newName = value.toString();
    if (newName == entry->name)
        return false;

    files::fs::OperationOptions opOptions;
    opOptions.conflictPolicy = files::fs::ConflictPolicy::Fail;
    if (!m_sandboxRoot.isEmpty())
        opOptions.sandboxRoot = m_sandboxRoot;
    else
        opOptions.allowUnboundedPaths = true;

    const files::fs::ItemResult result =
        files::fs::renameItem(entry->path, newName, opOptions);
    m_lastRenameResult = result;
    if (!result.succeeded()) {
        emit renameFailed(result);
        return false;
    }

    // Apply immediately in-memory so the view updates synchronously on user
    // rename; when the subsequent inotify `Renamed` batch arrives,
    // `handleRenamedEvent` sees `newName` already present and `oldName` gone,
    // making it an idempotent metadata check.
    handleRenamedEvent(entry->name, newName);
    return true;
}

void FsEntryModel::sort(int column, Qt::SortOrder order)
{
    // Intentional no-op: ordering belongs exclusively to `NameOrderProxyModel`
    // (Module 3). Keeping `sort()` inert also preserves source-order pass-through
    // on the unmigrated Type column (`OMARCHY-SORT-PARITY-SLICE.md` D1).
    Q_UNUSED(column);
    Q_UNUSED(order);
}

void FsEntryModel::rebuildIndexByName()
{
    m_rowByName.clear();
    m_rowByName.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i)
        m_rowByName.insert(m_entries[i].name, i);
}

void FsEntryModel::insertEntry(const files::fs::EntryMetadata &entry)
{
    const int existing = rowForName(entry.name);
    if (existing >= 0) {
        updateEntryAt(existing, entry);
        return;
    }

    const int newRow = m_entries.size();
    beginInsertRows(QModelIndex(), newRow, newRow);
    m_entries.append(entry);
    m_rowByName.insert(entry.name, newRow);
    endInsertRows();
}

void FsEntryModel::removeEntryAt(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;

    beginRemoveRows(QModelIndex(), row, row);
    m_entries.removeAt(row);
    rebuildIndexByName();
    endRemoveRows();
}

void FsEntryModel::updateEntryAt(int row, const files::fs::EntryMetadata &updated)
{
    if (row < 0 || row >= m_entries.size())
        return;

    const QString previousName = m_entries[row].name;
    m_entries[row] = updated;
    if (previousName != updated.name) {
        m_rowByName.remove(previousName);
        m_rowByName.insert(updated.name, row);
    }
    emit dataChanged(index(row, 0), index(row, ColumnCount - 1));
}

void FsEntryModel::refreshOrInsertName(const QString &name)
{
    if (m_rootPath.isEmpty() || name.isEmpty())
        return;

    const QString fullPath = files::fs::joinPath(m_rootPath, name);
    if (!files::fs::existsNoFollow(fullPath)) {
        // Raced deletion: the entry vanished before metadata could be read.
        const int existing = rowForName(name);
        if (existing >= 0)
            removeEntryAt(existing);
        return;
    }

    const files::fs::EntryMetadata fresh = files::fs::readEntryMetadata(fullPath, name);
    const int existing = rowForName(name);
    if (existing >= 0) {
        if (!metadataEquals(m_entries[existing], fresh))
            updateEntryAt(existing, fresh);
    } else {
        insertEntry(fresh);
    }
}

void FsEntryModel::handleRenamedEvent(const QString &oldName, const QString &newName)
{
    if (m_rootPath.isEmpty() || newName.isEmpty())
        return;

    const QString newPath = files::fs::joinPath(m_rootPath, newName);
    const bool newExists = files::fs::existsNoFollow(newPath);
    const int oldRow = oldName.isEmpty() ? -1 : rowForName(oldName);
    const int existingNewRow = rowForName(newName);

    if (!newExists) {
        // Both old and new vanished before we processed the batch.
        if (oldRow >= 0 && !files::fs::existsNoFollow(files::fs::joinPath(m_rootPath, oldName)))
            removeEntryAt(oldRow);
        if (existingNewRow >= 0 && existingNewRow != oldRow) {
            const int refreshedNewRow = rowForName(newName);
            if (refreshedNewRow >= 0)
                removeEntryAt(refreshedNewRow);
        }
        return;
    }

    const files::fs::EntryMetadata fresh = files::fs::readEntryMetadata(newPath, newName);

    if (oldRow >= 0 && existingNewRow >= 0 && oldRow != existingNewRow) {
        // Overwrite rename (`mv a b` where `b` already had a row): remove the
        // displaced row first, then update the surviving row in place so the
        // row count decreases by 1 and no duplicate name remains.
        removeEntryAt(existingNewRow);
        const int survivingOldRow = rowForName(oldName);
        if (survivingOldRow >= 0)
            updateEntryAt(survivingOldRow, fresh);
        return;
    }

    if (oldRow >= 0) {
        updateEntryAt(oldRow, fresh);
        return;
    }

    if (existingNewRow >= 0) {
        if (!metadataEquals(m_entries[existingNewRow], fresh))
            updateEntryAt(existingNewRow, fresh);
        return;
    }

    insertEntry(fresh);
}

void FsEntryModel::installWatchForRoot()
{
    if (m_rootPath.isEmpty())
        return;

    if (!m_watcher->isRunning()) {
        if (!m_watcher->start()) {
            emit watchErrorOccurred(m_watcher->lastError());
            return;
        }
    }

    m_watchId = m_watcher->addWatch(m_rootPath);
    if (m_watchId < 0)
        emit watchErrorOccurred(m_watcher->lastError());
}

void FsEntryModel::dropActiveWatch()
{
    if (m_watchId >= 0) {
        m_watcher->removeWatch(m_watchId);
        m_watchId = -1;
    }
}

bool FsEntryModel::metadataEquals(const files::fs::EntryMetadata &a,
                                  const files::fs::EntryMetadata &b)
{
    return a.name == b.name
           && a.path == b.path
           && a.type == b.type
           && a.isSymlink == b.isSymlink
           && a.linkState == b.linkState
           && a.linkTarget == b.linkTarget
           && a.resolvedTarget == b.resolvedTarget
           && a.sizeBytes == b.sizeBytes
           && a.lastModified == b.lastModified
           && a.isHidden == b.isHidden
           && a.source == b.source
           && a.error.kind == b.error.kind
           && a.error.errnoValue == b.error.errnoValue;
}

QString FsEntryModel::describeType(const files::fs::EntryMetadata &entry)
{
    if (entry.source == files::fs::MetadataSource::None)
        return tr("Unreadable entry");

    if (entry.isBrokenLink())
        return tr("Broken symbolic link");
    if (entry.linkState == files::fs::LinkState::TargetLoop)
        return tr("Symbolic link (loop)");

    if (entry.isDirectoryEntry()) {
        return entry.isSymlink ? tr("Folder (symbolic link)") : tr("Folder");
    }

    static const QMimeDatabase mimeDb;
    const QMimeType mime = mimeDb.mimeTypeForFile(entry.name, QMimeDatabase::MatchExtension);
    QString baseType;
    if (mime.isValid() && !mime.isDefault() && !mime.comment().isEmpty()) {
        baseType = mime.comment();
    } else {
        const int lastDot = entry.name.lastIndexOf(QLatin1Char('.'));
        if (lastDot > 0 && lastDot + 1 < entry.name.size()) {
            baseType = tr("%1 file").arg(entry.name.mid(lastDot + 1).toUpper());
        } else {
            baseType = tr("File");
        }
    }

    if (entry.isSymlink)
        return tr("%1 (symbolic link)").arg(baseType);
    return baseType;
}

} // namespace files::core
