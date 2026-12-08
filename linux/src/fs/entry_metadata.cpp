// Copyright (c) Files Community. Licensed under the MIT License.
//
// Entry metadata; see entry_metadata.h for the reference mapping and the
// QFileInfo-vs-std::filesystem rationale (D-1).
//
// The layer uses QFileInfo as its primary source (Qt types, lstat/stat
// distinction, portable dates) and one raw lstat()/stat() pair per entry for
// the two things QFileInfo does not expose: the entry's own st_size when the
// entry is a symlink, and the exact errno that classified the failure.
// That keeps a single error taxonomy instead of guessing from booleans.

#include "entry_metadata.h"

#include <QFile>
#include <QFileInfo>

#include <sys/stat.h>

#include <cerrno>
#include <cstring>

namespace files::fs {

namespace {

EntryError::Kind kindForErrno(int value)
{
    switch (value) {
    case 0:
        return EntryError::Kind::None;
    case ENOENT:
    case ENOTDIR:
        return EntryError::Kind::NotFound;
    case EACCES:
    case EPERM:
        return EntryError::Kind::PermissionDenied;
    case ELOOP:
        return EntryError::Kind::Loop;
    case ENAMETOOLONG:
        return EntryError::Kind::NameTooLong;
    default:
        return EntryError::Kind::Io;
    }
}

void setError(EntryMetadata &entry, int value)
{
    entry.error.kind = kindForErrno(value);
    entry.error.errnoValue = value;
    entry.error.message = QString::fromLocal8Bit(value != 0 ? std::strerror(value)
                                                           : "cannot read metadata");
}

// Nine permission bits, from Qt's one-to-one QFileDevice::Permissions set.
PermissionFlags permissionsFromQt(QFileDevice::Permissions permissions)
{
    PermissionFlags flags;
    flags.ownerRead = permissions.testFlag(QFileDevice::ReadOwner);
    flags.ownerWrite = permissions.testFlag(QFileDevice::WriteOwner);
    flags.ownerExecute = permissions.testFlag(QFileDevice::ExeOwner);
    flags.groupRead = permissions.testFlag(QFileDevice::ReadGroup);
    flags.groupWrite = permissions.testFlag(QFileDevice::WriteGroup);
    flags.groupExecute = permissions.testFlag(QFileDevice::ExeGroup);
    flags.otherRead = permissions.testFlag(QFileDevice::ReadOther);
    flags.otherWrite = permissions.testFlag(QFileDevice::WriteOther);
    flags.otherExecute = permissions.testFlag(QFileDevice::ExeOther);
    return flags;
}

// The entry's own st_size from lstat when it is a symlink, and errno when the
// link cannot be inspected at all. Never follows the final component.
bool lstatEntry(const QByteArray &encodedPath, struct stat *status, int *error)
{
    if (::lstat(encodedPath.constData(), status) != 0) {
        *error = errno;
        return false;
    }
    *error = 0;
    return true;
}

} // namespace

EntryMetadata readEntryMetadata(const QString &path, const QString &name)
{
    EntryMetadata entry;
    if (path.isEmpty()) {
        entry.error.kind = EntryError::Kind::NotFound;
        entry.error.message = QStringLiteral("empty path");
        return entry;
    }

    const QFileInfo info(path);
    entry.path = normalizePath(info.absoluteFilePath());
    entry.name = name.isEmpty() ? baseName(entry.path) : name;
    entry.isHidden = entry.name.startsWith(QLatin1Char('.'));

    struct stat linkStatus {};
    int linkError = 0;
    const bool linkStatOk = lstatEntry(QFile::encodeName(path), &linkStatus, &linkError);
    if (!linkStatOk) {
        // Nothing to describe: report the failure with the name we were given.
        setError(entry, linkError);
        return entry;
    }

    entry.source = MetadataSource::Lstat;
    entry.isSymlink = S_ISLNK(linkStatus.st_mode);
    entry.lastModified = info.lastModified();
    entry.lastAccessed = info.lastRead();
    // Birth time exists only on filesystems that record it (ext4 with
    // statx, btrfs, xfs, zfs) and is an invalid QDateTime otherwise; that
    // "unknown" state is preserved rather than faked with the mtime.
    entry.created = info.birthTime();
    // Permissions are the entry's own mode. A symlink's mode is always 0777 on
    // Linux, so for a link the flags describe the link; the target's mode
    // matters for "can I open this", which is a follow-up question the
    // presentation layer asks through isDirectoryPath().
    entry.permissions = permissionsFromQt(info.permissions());

    if (!entry.isSymlink) {
        entry.type = S_ISDIR(linkStatus.st_mode) ? EntryType::Directory : EntryType::File;
        // Directories report 0 bytes, exactly as the reference sets
        // FileSizeBytes = 0 for folders (the real size is an on-demand,
        // later-module feature). Special files report their st_size.
        entry.sizeBytes = 0;
        if (entry.type == EntryType::File)
            entry.sizeBytes = static_cast<qint64>(linkStatus.st_size);
        return entry;
    }

    entry.linkTarget = info.symLinkTarget();
    // The link's own size is lstat()'s st_size — the byte length of the stored
    // target string. QFileInfo::size() would stat the target instead.
    entry.sizeBytes = static_cast<qint64>(linkStatus.st_size);

    struct stat targetStatus {};
    if (::stat(QFile::encodeName(path).constData(), &targetStatus) == 0) {
        entry.linkState = LinkState::Resolved;
        entry.type = S_ISDIR(targetStatus.st_mode) ? EntryType::Directory : EntryType::File;
        const QString target = info.symLinkTarget();
        if (!target.isEmpty())
            entry.resolvedTarget = normalizePath(QFileInfo(target).absoluteFilePath());
        return entry;
    }

    const int targetError = errno;
    entry.type = EntryType::File; // a link with no readable target groups with files
    entry.linkState = targetError == ELOOP || targetError == ENAMETOOLONG
                          ? LinkState::TargetLoop
                          : LinkState::Broken;
    // A broken link is a listed entry with a state, not an error entry: the
    // link itself exists and is usable (it can be renamed, trashed, inspected).
    // The target's failure is described separately so the UI can say which.
    entry.linkTargetError.kind = kindForErrno(targetError);
    entry.linkTargetError.errnoValue = targetError;
    entry.linkTargetError.message = QString::fromLocal8Bit(std::strerror(targetError));
    return entry;
}

bool isDirectoryPath(const QString &path)
{
    return !path.isEmpty() && QFileInfo(path).isDir();
}

bool existsFollow(const QString &path)
{
    // QFileInfo::exists() follows symlinks via stat(2).
    return !path.isEmpty() && QFileInfo(path).exists();
}

bool existsNoFollow(const QString &path)
{
    // NOTE: QFileInfo::exists(path) also follows symlinks in Qt 6
    // (`QFileSystemEngine::fillMetaData(..., ExistsAttribute)` omits LinkType
    // and therefore runs stat(2), returning false for a broken symlink!).
    // Use raw lstat(2) so broken symlinks report true as documented in
    // entry_metadata.h.
    if (path.isEmpty())
        return false;
    struct stat st {};
    return ::lstat(QFile::encodeName(path).constData(), &st) == 0;
}

QString canonicalPath(const QString &path)
{
    if (path.isEmpty())
        return QString();
    const QString resolved = QFileInfo(path).canonicalFilePath();
    return resolved.isEmpty() ? QString() : normalizePath(resolved);
}

bool isCanonicalPathInside(const QString &path, const QString &root)
{
    const QString child = canonicalPath(path);
    const QString parent = canonicalPath(root);
    if (child.isEmpty() || parent.isEmpty())
        return false;
    return isPathInside(child, parent);
}

} // namespace files::fs
