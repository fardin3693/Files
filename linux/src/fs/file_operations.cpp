// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 2 — safe file operations implementation.
// See file_operations.h and docs/OMARCHY-FS-OPERATIONS-SLICE.md for the
// reference mapping, error taxonomy, and containment rules.

#include "file_operations.h"

#include "directory_enumeration.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStorageInfo>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <vector>

namespace files::fs {

namespace {

// Maps a raw POSIX errno onto slice 1's EntryError::Kind taxonomy so copy,
// move, rename, trash, and delete share one error classification with
// entry_metadata and directory_enumeration.
EntryError errorFromErrno(int errValue, const QString &context = QString())
{
    EntryError error;
    error.errnoValue = errValue;
    switch (errValue) {
    case 0:
        error.kind = EntryError::Kind::None;
        break;
    case ENOENT:
    case ENOTDIR:
        error.kind = EntryError::Kind::NotFound;
        break;
    case EACCES:
    case EPERM:
    case EROFS:
        error.kind = EntryError::Kind::PermissionDenied;
        break;
    case ELOOP:
        error.kind = EntryError::Kind::Loop;
        break;
    case ENAMETOOLONG:
        error.kind = EntryError::Kind::NameTooLong;
        break;
    default:
        error.kind = EntryError::Kind::Io;
        break;
    }

    const QString sysText = errValue != 0
        ? QString::fromLocal8Bit(std::strerror(errValue))
        : QStringLiteral("operation failed");
    error.message = context.isEmpty()
        ? sysText
        : QStringLiteral("%1: %2").arg(context, sysText);
    return error;
}

EntryError customError(EntryError::Kind kind, int errValue, const QString &message)
{
    EntryError error;
    error.kind = kind;
    error.errnoValue = errValue;
    error.message = message;
    return error;
}

// Absolute normalized form of a caller-supplied path (without following
// symlinks). Empty input stays empty.
QString toAbsoluteNormalized(const QString &path)
{
    if (path.isEmpty())
        return QString();
    if (isAbsolutePath(path))
        return normalizePath(path);
    return normalizePath(joinPath(QDir::currentPath(), path));
}

// Reads the raw target bytes of a POSIX symlink via readlink(2) so even broken
// or relative links round-trip byte-for-byte without QFileInfo::symLinkTarget()
// turning relative targets into absolute paths.
bool readRawSymlinkTarget(const QString &linkPath, QByteArray *targetOut, int *errOut)
{
    const QByteArray encoded = QFile::encodeName(linkPath);
    std::vector<char> buffer(256);
    for (;;) {
        const ssize_t count = ::readlink(encoded.constData(), buffer.data(), buffer.size());
        if (count < 0) {
            *errOut = errno;
            return false;
        }
        if (static_cast<size_t>(count) < buffer.size()) {
            *targetOut = QByteArray(buffer.data(), static_cast<int>(count));
            *errOut = 0;
            return true;
        }
        buffer.resize(buffer.size() * 2);
    }
}

// True when `path` is a symlink according to lstat(2).
bool isSymlinkNoFollow(const QString &path)
{
    struct stat st {};
    return ::lstat(QFile::encodeName(path).constData(), &st) == 0 && S_ISLNK(st.st_mode);
}

// Classifies an existing entry at `path` via lstat(2):
//   0 = does not exist (ENOENT)
//   1 = regular/special file or symlink (non-directory)
//   2 = real directory (S_ISDIR, not a symlink)
//  -1 = lstat failed with an error other than ENOENT (`*errOut` set)
int classifyExistingNoFollow(const QString &path, struct stat *statOut, int *errOut)
{
    struct stat local {};
    struct stat *target = statOut ? statOut : &local;
    if (::lstat(QFile::encodeName(path).constData(), target) == 0) {
        *errOut = 0;
        return S_ISDIR(target->st_mode) ? 2 : 1;
    }
    if (errno == ENOENT) {
        *errOut = 0;
        return 0;
    }
    *errOut = errno;
    return -1;
}

// Validates that `sandboxRoot` is usable when containment is active.
bool resolveSandboxRoot(const OperationOptions &options,
                        QString *canonicalRootOut,
                        EntryError *errorOut)
{
    if (options.sandboxRoot.isEmpty()) {
        if (options.allowUnboundedPaths) {
            canonicalRootOut->clear();
            return true;
        }
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("sandboxRoot is empty and allowUnboundedPaths is false"));
        return false;
    }

    const QString resolved = canonicalPath(options.sandboxRoot);
    if (resolved.isEmpty() || !isDirectoryPath(resolved)) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("sandboxRoot does not resolve to an existing directory"));
        return false;
    }
    *canonicalRootOut = resolved;
    return true;
}

// Checks whether an *existing* source (file, directory, or symlink — including
// a broken symlink) resides canonically inside `canonicalRoot` and, if it is a
// symlink that resolves, its target also stays inside `canonicalRoot` (or if it
// is a relative/absolute symlink whose lexical resolution leaves the root,
// rejects it so symlinks cannot smuggle outside targets across operations).
bool checkSourceContainment(const QString &rawSourcePath,
                            const QString &canonicalRoot,
                            EntryError *errorOut)
{
    if (canonicalRoot.isEmpty())
        return true;

    const QString absSource = toAbsoluteNormalized(rawSourcePath);

    // Never mutate or delete the sandbox root itself.
    const QString parent = parentPath(absSource);
    const QString canonParent = canonicalPath(parent);
    if (canonParent.isEmpty() || !isPathInside(canonParent, canonicalRoot)) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("source parent resolves outside sandboxRoot"));
        return false;
    }

    // Check that the entry itself isn't the sandbox root.
    const QString entryLexical = joinPath(canonParent, baseName(absSource));
    if (samePath(entryLexical, canonicalRoot)) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("cannot operate on sandboxRoot itself"));
        return false;
    }

    struct stat st {};
    if (::lstat(QFile::encodeName(absSource).constData(), &st) == 0) {
        if (S_ISLNK(st.st_mode)) {
            // For a symlink: check both resolved target (if target exists) and
            // lexical target against canonicalRoot so neither a live symlink to
            // `/etc/passwd` nor a dangling symlink to `/etc/shadow` escapes.
            int linkErr = 0;
            QByteArray rawTarget;
            if (!readRawSymlinkTarget(absSource, &rawTarget, &linkErr)) {
                *errorOut = errorFromErrno(linkErr, QStringLiteral("readlink source"));
                return false;
            }
            const QString targetStr = QFile::decodeName(rawTarget);
            const QString combinedTarget = isAbsolutePath(targetStr)
                ? normalizePath(targetStr)
                : normalizePath(joinPath(canonParent, targetStr));
            if (!isPathInside(combinedTarget, canonicalRoot)) {
                *errorOut = customError(
                    EntryError::Kind::PermissionDenied, EPERM,
                    QStringLiteral("symlink target points outside sandboxRoot"));
                return false;
            }
            if (existsFollow(absSource) && !isCanonicalPathInside(absSource, canonicalRoot)) {
                *errorOut = customError(
                    EntryError::Kind::PermissionDenied, EPERM,
                    QStringLiteral("symlink resolves outside sandboxRoot"));
                return false;
            }
        } else {
            if (!isCanonicalPathInside(absSource, canonicalRoot)) {
                *errorOut = customError(
                    EntryError::Kind::PermissionDenied, EPERM,
                    QStringLiteral("source resolves outside sandboxRoot"));
                return false;
            }
        }
    }
    return true;
}

// Walks every ancestor of `absDest` down to `absDest` itself: the deepest
// existing ancestor must resolve canonically inside `canonicalRoot`, and if
// `absDest` itself already exists (including as a symlink), neither its
// parent nor an existing destination symlink/directory may escape `canonicalRoot`.
bool checkDestinationContainment(const QString &rawDestPath,
                                 const QString &canonicalRoot,
                                 EntryError *errorOut)
{
    if (canonicalRoot.isEmpty())
        return true;

    const QString absDest = toAbsoluteNormalized(rawDestPath);
    if (absDest.isEmpty() || absDest == QLatin1String("/")) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("destination is outside sandboxRoot"));
        return false;
    }

    // Walk up until we find an existing path component (lstat), verifying no
    // intermediate existing symlink jumps outside `canonicalRoot`.
    QString cursor = absDest;
    QStringList trailingComponents;
    while (!cursor.isEmpty() && !existsNoFollow(cursor)) {
        const QString parent = parentPath(cursor);
        if (parent == cursor)
            break;
        trailingComponents.prepend(baseName(cursor));
        cursor = parent;
    }

    if (cursor.isEmpty() || !existsNoFollow(cursor)) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("destination has no existing ancestor inside sandboxRoot"));
        return false;
    }

    // If `cursor` is the final destination itself and is a symlink:
    //   - its parent directory must be canonically inside `canonicalRoot`;
    //   - if it resolves (for instance to an outside directory when
    //     `intoExistingDirectory` is true, or to an outside file), its target
    //     must also stay inside `canonicalRoot`; and if it is dangling, its
    //     projected target must stay inside `canonicalRoot`.
    if (trailingComponents.isEmpty() && isSymlinkNoFollow(cursor)) {
        const QString parent = parentPath(cursor);
        const QString canonParent = canonicalPath(parent);
        if (canonParent.isEmpty() || !isPathInside(canonParent, canonicalRoot)) {
            *errorOut = customError(
                EntryError::Kind::PermissionDenied, EPERM,
                QStringLiteral("destination parent resolves outside sandboxRoot"));
            return false;
        }
        const QString entryAtParent = joinPath(canonParent, baseName(cursor));
        if (samePath(entryAtParent, canonicalRoot)) {
            *errorOut = customError(
                EntryError::Kind::PermissionDenied, EPERM,
                QStringLiteral("destination cannot be sandboxRoot itself"));
            return false;
        }
        if (existsFollow(cursor)) {
            if (!isCanonicalPathInside(cursor, canonicalRoot)) {
                *errorOut = customError(
                    EntryError::Kind::PermissionDenied, EPERM,
                    QStringLiteral("destination symlink resolves outside sandboxRoot"));
                return false;
            }
        } else {
            int linkErr = 0;
            QByteArray rawTarget;
            if (!readRawSymlinkTarget(cursor, &rawTarget, &linkErr)) {
                *errorOut = errorFromErrno(linkErr, QStringLiteral("readlink destination"));
                return false;
            }
            const QString targetStr = QFile::decodeName(rawTarget);
            const QString projectedTarget = isAbsolutePath(targetStr)
                ? normalizePath(targetStr)
                : normalizePath(joinPath(canonParent, targetStr));
            if (!isPathInside(projectedTarget, canonicalRoot)) {
                *errorOut = customError(
                    EntryError::Kind::PermissionDenied, EPERM,
                    QStringLiteral("destination dangling symlink points outside sandboxRoot"));
                return false;
            }
        }
        return true;
    }

    // Otherwise `cursor` is either an existing non-symlink or an existing
    // ancestor directory/symlink through which `trailingComponents` will be
    // traversed: its realpath must lie inside `canonicalRoot`.
    const QString canonCursor = canonicalPath(cursor);
    if (canonCursor.isEmpty() || !isPathInside(canonCursor, canonicalRoot)) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("destination resolves outside sandboxRoot"));
        return false;
    }

    QString rebuilt = canonCursor;
    for (const QString &part : trailingComponents)
        rebuilt = joinPath(rebuilt, part);

    if (!isPathInside(rebuilt, canonicalRoot)) {
        *errorOut = customError(
            EntryError::Kind::PermissionDenied, EPERM,
            QStringLiteral("destination path escapes sandboxRoot"));
        return false;
    }

    return true;
}

// Splits a filename into stem + extension using the reference rule (a leading
// dot alone, like ".bashrc", has no extension; ".config.bak" splits into
// ".config" and ".bak").
void splitNameForConflict(const QString &name, QString *stemOut, QString *extOut)
{
    const int lastDot = name.lastIndexOf(QLatin1Char('.'));
    if (lastDot > 0) {
        *stemOut = name.left(lastDot);
        *extOut = name.mid(lastDot);
    } else {
        *stemOut = name;
        extOut->clear();
    }
}

// Recursively removes a file, symlink, or directory tree without following
// symlinks. Appends every removed entry path to `removedPaths` so partial
// deletion or cancellation leaves an exact record.
bool removeTreeRecursive(const QString &targetPath,
                         const QString &canonicalRoot,
                         const OperationControl &control,
                         QStringList *removedPaths,
                         bool *cancelledOut,
                         EntryError *errorOut)
{
    if (control.isCancelled()) {
        *cancelledOut = true;
        return false;
    }

    EntryError containErr;
    if (!checkSourceContainment(targetPath, canonicalRoot, &containErr)) {
        *errorOut = containErr;
        return false;
    }

    struct stat st {};
    if (::lstat(QFile::encodeName(targetPath).constData(), &st) != 0) {
        *errorOut = errorFromErrno(errno, targetPath);
        return false;
    }

    // Regular files, symlinks (even symlinks to directories!), FIFOs, etc.
    // are unlinked directly — never followed.
    if (!S_ISDIR(st.st_mode)) {
        if (::unlink(QFile::encodeName(targetPath).constData()) != 0) {
            *errorOut = errorFromErrno(errno, targetPath);
            return false;
        }
        if (removedPaths)
            removedPaths->append(targetPath);
        return true;
    }

    // Real directory: enumerate via slice 1's `listDirectory`, delete children
    // first, then `rmdir` the directory itself.
    const DirectoryListing listing = listDirectory(targetPath);
    if (listing.failed()) {
        EntryError::Kind kind = EntryError::Kind::Io;
        if (listing.cause.kind == DirectoryErrorKind::NotFound)
            kind = EntryError::Kind::NotFound;
        else if (listing.cause.kind == DirectoryErrorKind::PermissionDenied)
            kind = EntryError::Kind::PermissionDenied;
        *errorOut = customError(kind, listing.cause.errnoValue, listing.cause.message);
        return false;
    }

    for (const EntryMetadata &child : listing.entries) {
        if (!removeTreeRecursive(child.path, canonicalRoot, control,
                                 removedPaths, cancelledOut, errorOut)) {
            return false;
        }
    }

    if (control.isCancelled()) {
        *cancelledOut = true;
        return false;
    }

    if (::rmdir(QFile::encodeName(targetPath).constData()) != 0) {
        *errorOut = errorFromErrno(errno, targetPath);
        return false;
    }
    if (removedPaths)
        removedPaths->append(targetPath);
    return true;
}

// Copies a single regular file in chunks so mid-file cancellation or write
// errors can unlink the incomplete destination file immediately and report
// `PartialOutputRemoved` (or `CleanupFailed` if unlink itself fails).
// When `overwriteExisting` is true and a non-directory entry already exists at
// `destPath`, writes to a sibling temporary file and atomically replaces
// `destPath` via `rename(2)` only once the stream completes, so a mid-copy
// failure or cancellation never destroys the original destination file!
bool copySingleRegularFile(const QString &srcPath,
                           const struct stat &srcStat,
                           const QString &destPath,
                           bool overwriteExisting,
                           const OperationControl &control,
                           ItemResult *itemResult)
{
    QFile inFile(srcPath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        const int err = errno != 0 ? errno : EACCES;
        itemResult->error = errorFromErrno(err, QStringLiteral("open source"));
        itemResult->outcome = ItemResult::Outcome::Failed;
        return false;
    }

    const bool hadExistingDest = existsNoFollow(destPath);
    QString writePath = destPath;
    if (hadExistingDest) {
        if (!overwriteExisting) {
            itemResult->conflict = ConflictKind::DestinationExists;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            itemResult->error = errorFromErrno(EEXIST, QStringLiteral("destination exists"));
            return false;
        }
        // Stage into a unique sibling file so an interrupted overwrite leaves
        // either the old file or the complete new file, never a half-truncated
        // file.
        const QString dir = parentPath(destPath);
        const QString base = baseName(destPath);
        int counter = 0;
        do {
            ++counter;
            writePath = joinPath(
                dir, QStringLiteral(".%1.files-partial-%2").arg(base).arg(counter));
        } while (existsNoFollow(writePath));
    }

    const int openFlags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
    const mode_t initialMode = srcStat.st_mode & 0777;
    const int outFd = ::open(QFile::encodeName(writePath).constData(),
                             openFlags, initialMode ? initialMode : 0600);
    if (outFd < 0) {
        const int err = errno;
        if (!hadExistingDest && err == EEXIST) {
            itemResult->conflict = ConflictKind::DestinationExists;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
        } else {
            itemResult->outcome = ItemResult::Outcome::Failed;
        }
        itemResult->error = errorFromErrno(err, QStringLiteral("create destination"));
        return false;
    }

    auto cleanupStagedFile = [&]() {
        itemResult->partialPath = writePath;
        if (::unlink(QFile::encodeName(writePath).constData()) == 0) {
            itemResult->partialCleanup = PartialCleanupState::PartialOutputRemoved;
        } else {
            const int unlinkErr = errno;
            itemResult->partialCleanup = PartialCleanupState::CleanupFailed;
            itemResult->cleanupError = errorFromErrno(unlinkErr, QStringLiteral("cleanup partial file"));
        }
    };

    constexpr qint64 kChunkBytes = 64 * 1024;
    std::vector<char> buffer(static_cast<size_t>(kChunkBytes));

    while (!inFile.atEnd()) {
        if (control.isCancelled()) {
            ::close(outFd);
            cleanupStagedFile();
            itemResult->outcome = ItemResult::Outcome::Cancelled;
            return false;
        }

        const qint64 readBytes = inFile.read(buffer.data(), kChunkBytes);
        if (readBytes < 0) {
            const int err = errno != 0 ? errno : EIO;
            ::close(outFd);
            cleanupStagedFile();
            itemResult->error = errorFromErrno(err, QStringLiteral("read source"));
            itemResult->outcome = ItemResult::Outcome::Failed;
            return false;
        }
        qint64 offset = 0;
        while (offset < readBytes) {
            const ssize_t written = ::write(
                outFd, buffer.data() + offset, static_cast<size_t>(readBytes - offset));
            if (written < 0) {
                if (errno == EINTR)
                    continue;
                const int err = errno;
                ::close(outFd);
                cleanupStagedFile();
                itemResult->error = errorFromErrno(err, QStringLiteral("write destination"));
                itemResult->outcome = ItemResult::Outcome::Failed;
                return false;
            }
            offset += static_cast<qint64>(written);
        }
    }

    // Apply exact source mode bits (independent of process umask) and preserve
    // mtime/atime.
    (void)::fchmod(outFd, srcStat.st_mode & 0777);
    struct timespec times[2] {};
    times[0] = srcStat.st_atim;
    times[1] = srcStat.st_mtim;
    (void)::futimens(outFd, times);

    if (::close(outFd) != 0) {
        const int err = errno;
        cleanupStagedFile();
        itemResult->error = errorFromErrno(err, QStringLiteral("close destination"));
        itemResult->outcome = ItemResult::Outcome::Failed;
        return false;
    }

    if (writePath != destPath) {
        if (::rename(QFile::encodeName(writePath).constData(),
                     QFile::encodeName(destPath).constData()) != 0) {
            const int err = errno;
            cleanupStagedFile();
            itemResult->error = errorFromErrno(err, QStringLiteral("replace destination"));
            itemResult->outcome = ItemResult::Outcome::Failed;
            return false;
        }
    }

    itemResult->completedPaths.append(destPath);
    return true;
}

// Copies a POSIX symlink as a symlink (recreating its stored target string).
bool copySingleSymlink(const QString &srcPath,
                       const QString &destPath,
                       bool overwriteExisting,
                       const QString &canonicalRoot,
                       ItemResult *itemResult)
{
    int readErr = 0;
    QByteArray rawTarget;
    if (!readRawSymlinkTarget(srcPath, &rawTarget, &readErr)) {
        itemResult->error = errorFromErrno(readErr, QStringLiteral("readlink source"));
        itemResult->outcome = ItemResult::Outcome::Failed;
        return false;
    }

    // Verify that placing this link at `destPath` will not create a symlink
    // pointing outside `canonicalRoot` (important for relative symlinks copied
    // to a shallower directory!).
    if (!canonicalRoot.isEmpty()) {
        const QString destParentCanon = canonicalPath(parentPath(destPath));
        const QString targetStr = QFile::decodeName(rawTarget);
        const QString resolvedAtDest = isAbsolutePath(targetStr)
            ? normalizePath(targetStr)
            : normalizePath(joinPath(destParentCanon, targetStr));
        if (destParentCanon.isEmpty() || !isPathInside(resolvedAtDest, canonicalRoot)) {
            itemResult->outcome = ItemResult::Outcome::ContainmentViolation;
            itemResult->error = customError(
                EntryError::Kind::PermissionDenied, EPERM,
                QStringLiteral("copied symlink target would escape sandboxRoot"));
            return false;
        }
    }

    const bool hadExistingDest = existsNoFollow(destPath);
    if (hadExistingDest) {
        if (!overwriteExisting) {
            itemResult->conflict = ConflictKind::DestinationExists;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            itemResult->error = errorFromErrno(EEXIST, QStringLiteral("destination exists"));
            return false;
        }
        // Stage temporary symlink and atomically rename over existing non-dir.
        const QString dir = parentPath(destPath);
        const QString base = baseName(destPath);
        QString stagePath;
        int counter = 0;
        do {
            ++counter;
            stagePath = joinPath(
                dir, QStringLiteral(".%1.files-link-%2").arg(base).arg(counter));
        } while (existsNoFollow(stagePath));

        if (::symlink(rawTarget.constData(), QFile::encodeName(stagePath).constData()) != 0) {
            const int err = errno;
            itemResult->error = errorFromErrno(err, QStringLiteral("create staged symlink"));
            itemResult->outcome = ItemResult::Outcome::Failed;
            return false;
        }
        if (::rename(QFile::encodeName(stagePath).constData(),
                     QFile::encodeName(destPath).constData()) != 0) {
            const int err = errno;
            (void)::unlink(QFile::encodeName(stagePath).constData());
            itemResult->error = errorFromErrno(err, QStringLiteral("replace symlink destination"));
            itemResult->outcome = ItemResult::Outcome::Failed;
            return false;
        }
    } else {
        if (::symlink(rawTarget.constData(), QFile::encodeName(destPath).constData()) != 0) {
            const int err = errno;
            if (err == EEXIST) {
                itemResult->conflict = ConflictKind::DestinationExists;
                itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            } else {
                itemResult->outcome = ItemResult::Outcome::Failed;
            }
            itemResult->error = errorFromErrno(err, QStringLiteral("symlink destination"));
            return false;
        }
    }

    itemResult->completedPaths.append(destPath);
    return true;
}

// Recursive copy engine used both by `copyItems` and by `moveItems`'s `EXDEV`
// fallback. Handles regular files, symlinks, and directory trees.
bool copyEntryRecursive(const QString &srcPath,
                        const QString &destPath,
                        ConflictPolicy policy,
                        const QString &canonicalRoot,
                        const OperationControl &control,
                        bool isTopLevel,
                        ItemResult *itemResult)
{
    if (control.isCancelled()) {
        itemResult->outcome = ItemResult::Outcome::Cancelled;
        if (!itemResult->completedPaths.isEmpty() || !itemResult->createdDirectories.isEmpty()) {
            if (itemResult->partialCleanup == PartialCleanupState::NotApplicable)
                itemResult->partialCleanup = PartialCleanupState::CompletedChildrenKept;
        }
        return false;
    }

    EntryError containErr;
    if (!checkSourceContainment(srcPath, canonicalRoot, &containErr)) {
        itemResult->outcome = ItemResult::Outcome::ContainmentViolation;
        itemResult->error = containErr;
        return false;
    }
    if (!checkDestinationContainment(destPath, canonicalRoot, &containErr)) {
        itemResult->outcome = ItemResult::Outcome::ContainmentViolation;
        itemResult->error = containErr;
        return false;
    }

    struct stat srcStat {};
    int srcErr = 0;
    const int srcKind = classifyExistingNoFollow(srcPath, &srcStat, &srcErr);
    if (srcKind < 0) {
        itemResult->outcome = ItemResult::Outcome::Failed;
        itemResult->error = errorFromErrno(srcErr, QStringLiteral("stat source"));
        return false;
    }
    if (srcKind == 0) {
        itemResult->outcome = ItemResult::Outcome::Failed;
        itemResult->error = errorFromErrno(ENOENT, QStringLiteral("source does not exist"));
        return false;
    }

    QString actualDest = destPath;
    if (samePath(srcPath, actualDest)) {
        if (policy == ConflictPolicy::Rename && isTopLevel) {
            actualDest = generateConflictRenamePath(parentPath(actualDest), baseName(actualDest));
            if (!checkDestinationContainment(actualDest, canonicalRoot, &containErr)) {
                itemResult->outcome = ItemResult::Outcome::ContainmentViolation;
                itemResult->error = containErr;
                return false;
            }
        } else if (policy == ConflictPolicy::Skip) {
            itemResult->conflict = ConflictKind::SameItem;
            itemResult->outcome = ItemResult::Outcome::SkippedConflict;
            return true;
        } else {
            itemResult->conflict = ConflictKind::SameItem;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            itemResult->error = customError(
                EntryError::Kind::Io, EINVAL,
                QStringLiteral("source and destination refer to the same path"));
            return false;
        }
    }

    struct stat destStat {};
    int destErr = 0;
    int destKind = classifyExistingNoFollow(actualDest, &destStat, &destErr);
    if (destKind < 0) {
        itemResult->outcome = ItemResult::Outcome::Failed;
        itemResult->error = errorFromErrno(destErr, QStringLiteral("stat destination"));
        return false;
    }

    // Same-inode check via st_dev + st_ino (for non-directory hardlinks or
    // symlinked directory aliases).
    if (destKind > 0 && srcStat.st_dev == destStat.st_dev && srcStat.st_ino == destStat.st_ino) {
        if (policy == ConflictPolicy::Rename && isTopLevel) {
            actualDest = generateConflictRenamePath(parentPath(actualDest), baseName(actualDest));
            destKind = 0;
        } else if (policy == ConflictPolicy::Skip) {
            itemResult->conflict = ConflictKind::SameItem;
            itemResult->outcome = ItemResult::Outcome::SkippedConflict;
            return true;
        } else {
            itemResult->conflict = ConflictKind::SameItem;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            itemResult->error = customError(
                EntryError::Kind::Io, EINVAL,
                QStringLiteral("source and destination are the same inode"));
            return false;
        }
    }

    // Source is a directory: guard against copying a directory into itself or
    // one of its own descendants (`FilesystemOperations.cs` `IsSubPathOf`).
    if (srcKind == 2) {
        const QString canonSrc = canonicalPath(srcPath);
        // Resolve the deepest existing ancestor of `actualDest` to catch
        // symlinked paths inside `srcPath` as well.
        QString existingAncestor = actualDest;
        QStringList tail;
        while (!existingAncestor.isEmpty() && !existsNoFollow(existingAncestor)) {
            tail.prepend(baseName(existingAncestor));
            const QString p = parentPath(existingAncestor);
            if (p == existingAncestor)
                break;
            existingAncestor = p;
        }
        QString canonDestProjected = canonicalPath(existingAncestor);
        for (const QString &seg : tail)
            canonDestProjected = joinPath(canonDestProjected, seg);

        if (!canonSrc.isEmpty() && !canonDestProjected.isEmpty()
            && isPathInside(canonDestProjected, canonSrc)) {
            itemResult->conflict = ConflictKind::DestinationInsideSource;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            itemResult->error = customError(
                EntryError::Kind::Io, EINVAL,
                QStringLiteral("cannot copy a directory into itself or its descendant"));
            return false;
        }
    }

    // Handle destination collision when `destKind != 0`.
    bool overwriteLeaf = false;
    if (destKind != 0) {
        const bool typeMismatch = (srcKind != destKind);
        if (policy == ConflictPolicy::Fail) {
            itemResult->conflict = typeMismatch ? ConflictKind::TypeMismatch
                                                : ConflictKind::DestinationExists;
            itemResult->outcome = ItemResult::Outcome::ConflictAborted;
            itemResult->error = errorFromErrno(EEXIST, QStringLiteral("destination already exists"));
            return false;
        }
        if (policy == ConflictPolicy::Skip) {
            itemResult->conflict = typeMismatch ? ConflictKind::TypeMismatch
                                                : ConflictKind::DestinationExists;
            itemResult->outcome = ItemResult::Outcome::SkippedConflict;
            return true;
        }
        if (policy == ConflictPolicy::Rename) {
            actualDest = generateConflictRenamePath(parentPath(actualDest), baseName(actualDest));
            if (!checkDestinationContainment(actualDest, canonicalRoot, &containErr)) {
                itemResult->outcome = ItemResult::Outcome::ContainmentViolation;
                itemResult->error = containErr;
                return false;
            }
            destKind = 0;
        } else if (policy == ConflictPolicy::Overwrite) {
            if (typeMismatch) {
                // Never silently replace a directory with a file or a file with
                // a directory (`EISDIR`/`ENOTDIR` data-loss hazard).
                itemResult->conflict = ConflictKind::TypeMismatch;
                itemResult->outcome = ItemResult::Outcome::ConflictAborted;
                itemResult->error = errorFromErrno(
                    destKind == 2 ? EISDIR : ENOTDIR,
                    QStringLiteral("destination type mismatches source"));
                return false;
            }
            overwriteLeaf = true;
        }
    }

    if (isTopLevel)
        itemResult->destinationPath = actualDest;

    // Non-directory source (regular file or symlink).
    if (srcKind == 1) {
        if (S_ISLNK(srcStat.st_mode)) {
            if (!copySingleSymlink(srcPath, actualDest, overwriteLeaf, canonicalRoot, itemResult))
                return false;
        } else if (S_ISREG(srcStat.st_mode)) {
            if (!copySingleRegularFile(srcPath, srcStat, actualDest, overwriteLeaf, control, itemResult))
                return false;
        } else {
            itemResult->outcome = ItemResult::Outcome::Failed;
            itemResult->error = customError(
                EntryError::Kind::Io, ENOTSUP,
                QStringLiteral("special file type (FIFO/socket/device) is not copyable"));
            return false;
        }
        return true;
    }

    // Directory source (`srcKind == 2`).
    // Mirror `FilesystemOperations.CloneDirectoryAsync`: when `destKind == 0`,
    // create the directory; when `destKind == 2` under `Overwrite`, merge into
    // the existing directory without wiping unrelated files inside it, applying
    // `Overwrite` to colliding children.
    bool createdThisDir = false;
    if (destKind == 0) {
        // Create with 0700 | owner-rwx during population so read-only source
        // directories (`0555`) can still receive their copied children before
        // final permissions are applied at the end.
        const mode_t tempMode = (srcStat.st_mode & 0777) | 0700;
        if (::mkdir(QFile::encodeName(actualDest).constData(), tempMode) != 0) {
            const int err = errno;
            itemResult->outcome = (err == EEXIST) ? ItemResult::Outcome::ConflictAborted
                                                  : ItemResult::Outcome::Failed;
            if (err == EEXIST)
                itemResult->conflict = ConflictKind::DestinationExists;
            itemResult->error = errorFromErrno(err, QStringLiteral("mkdir destination"));
            return false;
        }
        createdThisDir = true;
        itemResult->createdDirectories.append(actualDest);
    }

    const DirectoryListing listing = listDirectory(srcPath);
    if (listing.failed()) {
        EntryError::Kind kind = EntryError::Kind::Io;
        if (listing.cause.kind == DirectoryErrorKind::NotFound)
            kind = EntryError::Kind::NotFound;
        else if (listing.cause.kind == DirectoryErrorKind::PermissionDenied)
            kind = EntryError::Kind::PermissionDenied;
        itemResult->outcome = ItemResult::Outcome::Failed;
        itemResult->error = customError(kind, listing.cause.errnoValue, listing.cause.message);
        if (!itemResult->completedPaths.isEmpty() || !itemResult->createdDirectories.isEmpty())
            itemResult->partialCleanup = PartialCleanupState::CompletedChildrenKept;
        return false;
    }

    for (const EntryMetadata &child : listing.entries) {
        const QString childDest = joinPath(actualDest, child.name);
        if (!copyEntryRecursive(child.path, childDest, policy, canonicalRoot,
                                control, false, itemResult)) {
            if (!itemResult->completedPaths.isEmpty() || !itemResult->createdDirectories.isEmpty()) {
                if (itemResult->partialCleanup == PartialCleanupState::NotApplicable)
                    itemResult->partialCleanup = PartialCleanupState::CompletedChildrenKept;
            }
            return false;
        }
    }

    if (createdThisDir) {
        (void)::chmod(QFile::encodeName(actualDest).constData(), srcStat.st_mode & 0777);
        struct timespec times[2] {};
        times[0] = srcStat.st_atim;
        times[1] = srcStat.st_mtim;
        (void)::utimensat(AT_FDCWD, QFile::encodeName(actualDest).constData(), times, 0);
    }

    return true;
}

// Resolves the requested destination path when `intoExistingDirectory` is set:
// if `rawDestination` names an existing directory (following symlinks ONLY if
// that symlink stays inside `canonicalRoot`, checked later), the effective
// target becomes `joinPath(dest, baseName(src))` — UNLESS `rawDestination` and
// `rawSource` are the exact same path (e.g. copy-paste in the same folder with
// explicit file path).
QString resolveRequestedDestination(const QString &absSource,
                                    const QString &absDestination,
                                    bool intoExistingDirectory)
{
    if (!intoExistingDirectory)
        return absDestination;
    if (samePath(absSource, absDestination))
        return absDestination;
    if (isDirectoryPath(absDestination))
        return joinPath(absDestination, baseName(absSource));
    return absDestination;
}

// Atomically renames `srcPath` to `destPath` WITHOUT replacing an existing
// destination (`RENAME_NOREPLACE` when supported by the kernel/filesystem,
// falling back to an `lstat` existence check + `rename(2)` if the filesystem
// returns `EINVAL`/`ENOSYS` for `renameat2`).
bool atomicRenameNoReplace(const QString &srcPath, const QString &destPath, int *errOut)
{
    const QByteArray srcEnc = QFile::encodeName(srcPath);
    const QByteArray destEnc = QFile::encodeName(destPath);
#if defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, srcEnc.constData(),
                    AT_FDCWD, destEnc.constData(), RENAME_NOREPLACE) == 0) {
        *errOut = 0;
        return true;
    }
    if (errno != EINVAL && errno != ENOSYS) {
        *errOut = errno;
        return false;
    }
#endif
    struct stat existing {};
    if (::lstat(destEnc.constData(), &existing) == 0) {
        *errOut = EEXIST;
        return false;
    }
    if (::rename(srcEnc.constData(), destEnc.constData()) == 0) {
        *errOut = 0;
        return true;
    }
    *errOut = errno;
    return false;
}

// Pre-flight check for `trashItem`: verifies that a real, writable freedesktop
// Trash location exists for `absSource` BEFORE invoking `QFile::moveToTrash`.
//
// Why this is essential (verified against Qt 6.5.3 `qfilesystemengine_unix.cpp`):
//   1. When `freeDesktopTrashLocation()` fails to create both `$topdir/.Trash-$uid`
//      and `$XDG_DATA_HOME/Trash`, it returns an empty `QString()`.
//   2. `QFileSystemEngine::moveFileToTrash` constructs `QDir trashDir("")`,
//      which Qt resolves to the CURRENT WORKING DIRECTORY (`"."`)! `trashDir.exists()`
//      then returns `true`, and Qt silently creates `./files` and `./info` in
//      `cwd` and moves the victim there!
//   3. Even when `$XDG_DATA_HOME/Trash` is valid, if `absSource` lives on a
//      different mount than `$XDG_DATA_HOME/Trash` and `$topdir/.Trash(-$uid)`
//      is not writable, Qt's `renameFile` fails with `EXDEV`.
// Pre-checking here prevents the `QDir("")` bug completely and yields a clean
// `Outcome::TrashUnavailable` while leaving `absSource` untouched.
bool canEstablishFreedesktopTrash(const QString &absSource, EntryError *reasonOut)
{
    const QStorageInfo sourceStorage(parentPath(absSource));
    const QStorageInfo homeStorage(QDir::homePath());

    auto dirWritableOrCreatable = [](const QString &baseDir, const QString &childName) -> QString {
        if (baseDir.isEmpty())
            return QString();
        const QFileInfo baseInfo(baseDir);
        if (!baseInfo.exists() || !baseInfo.isDir())
            return QString();
        const QString candidate = joinPath(normalizePath(baseInfo.absoluteFilePath()), childName);
        if (existsNoFollow(candidate)) {
            if (!isDirectoryPath(candidate) || isSymlinkNoFollow(candidate))
                return QString();
            if (::access(QFile::encodeName(candidate).constData(), W_OK | X_OK) != 0)
                return QString();
            return candidate;
        }
        if (::access(QFile::encodeName(baseInfo.absoluteFilePath()).constData(), W_OK | X_OK) == 0)
            return candidate;
        return QString();
    };

    QString chosenTrash;
    if (sourceStorage.isValid() && homeStorage.isValid() && sourceStorage != homeStorage) {
        const QString rootPath = sourceStorage.rootPath();
        const QString uid = QString::number(::getuid());
        const QString dotTrash = joinPath(rootPath, QStringLiteral(".Trash"));
        struct stat st {};
        if (::lstat(QFile::encodeName(dotTrash).constData(), &st) == 0
            && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX) != 0) {
            chosenTrash = dirWritableOrCreatable(dotTrash, uid);
        }
        if (chosenTrash.isEmpty()) {
            chosenTrash = dirWritableOrCreatable(
                rootPath, QStringLiteral(".Trash-%1").arg(uid));
        }
    }

    if (chosenTrash.isEmpty()) {
        const QString genericData =
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        chosenTrash = dirWritableOrCreatable(genericData, QStringLiteral("Trash"));
    }

    if (chosenTrash.isEmpty()) {
        *reasonOut = customError(
            EntryError::Kind::PermissionDenied, EACCES,
            QStringLiteral("no writable freedesktop Trash directory is available"));
        return false;
    }

    // Qt's moveToTrash refuses cross-filesystem moves (`EXDEV`). Check whether
    // the chosen trash's existing ancestor shares a device with `absSource`'s
    // parent so we report a precise reason before Qt even creates `.trashinfo`.
    QString existingTrashAncestor = chosenTrash;
    while (!existingTrashAncestor.isEmpty() && !existsNoFollow(existingTrashAncestor)) {
        const QString p = parentPath(existingTrashAncestor);
        if (p == existingTrashAncestor)
            break;
        existingTrashAncestor = p;
    }
    struct stat srcParentStat {};
    struct stat trashStat {};
    if (::stat(QFile::encodeName(parentPath(absSource)).constData(), &srcParentStat) == 0
        && ::stat(QFile::encodeName(existingTrashAncestor).constData(), &trashStat) == 0
        && srcParentStat.st_dev != trashStat.st_dev) {
        *reasonOut = customError(
            EntryError::Kind::Io, EXDEV,
            QStringLiteral("trash directory is on a different filesystem (EXDEV)"));
        return false;
    }

    return true;
}

void tallyItem(OperationResult &batch, const ItemResult &item)
{
    switch (item.outcome) {
    case ItemResult::Outcome::Succeeded:
        ++batch.succeededCount;
        break;
    case ItemResult::Outcome::SkippedConflict:
        ++batch.skippedCount;
        break;
    case ItemResult::Outcome::ConflictAborted:
        ++batch.conflictCount;
        break;
    case ItemResult::Outcome::Cancelled:
        ++batch.cancelledCount;
        batch.wasCancelled = true;
        break;
    case ItemResult::Outcome::ContainmentViolation:
    case ItemResult::Outcome::TrashUnavailable:
    case ItemResult::Outcome::Failed:
        ++batch.failedCount;
        break;
    }
}

ItemResult executeSingleMove(const TransferRequest &request,
                             const QString &canonicalRoot,
                             const OperationOptions &options)
{
    ItemResult item;
    item.sourcePath = toAbsoluteNormalized(request.sourcePath);

    if (options.control.isCancelled()) {
        item.outcome = ItemResult::Outcome::Cancelled;
        return item;
    }

    if (request.sourcePath.isEmpty() || request.destinationPath.isEmpty()) {
        item.outcome = ItemResult::Outcome::Failed;
        item.error = customError(EntryError::Kind::NotFound, ENOENT,
                                 QStringLiteral("empty source or destination path"));
        return item;
    }

    EntryError containErr;
    if (!checkSourceContainment(item.sourcePath, canonicalRoot, &containErr)) {
        item.outcome = ItemResult::Outcome::ContainmentViolation;
        item.error = containErr;
        return item;
    }

    const QString rawDestAbs = toAbsoluteNormalized(request.destinationPath);
    if (!checkDestinationContainment(rawDestAbs, canonicalRoot, &containErr)) {
        item.outcome = ItemResult::Outcome::ContainmentViolation;
        item.error = containErr;
        return item;
    }

    struct stat srcStat {};
    int srcErr = 0;
    const int srcKind = classifyExistingNoFollow(item.sourcePath, &srcStat, &srcErr);
    if (srcKind < 0) {
        item.outcome = ItemResult::Outcome::Failed;
        item.error = errorFromErrno(srcErr, QStringLiteral("stat source"));
        return item;
    }
    if (srcKind == 0) {
        item.outcome = ItemResult::Outcome::Failed;
        item.error = errorFromErrno(ENOENT, QStringLiteral("source does not exist"));
        return item;
    }

    QString actualDest = resolveRequestedDestination(
        item.sourcePath, rawDestAbs, request.intoExistingDirectory);
    item.destinationPath = actualDest;

    if (!checkDestinationContainment(actualDest, canonicalRoot, &containErr)) {
        item.outcome = ItemResult::Outcome::ContainmentViolation;
        item.error = containErr;
        return item;
    }

    // Moving onto the exact same path.
    if (samePath(item.sourcePath, actualDest)) {
        if (options.conflictPolicy == ConflictPolicy::Skip) {
            item.conflict = ConflictKind::SameItem;
            item.outcome = ItemResult::Outcome::SkippedConflict;
            return item;
        }
        if (options.conflictPolicy == ConflictPolicy::Rename) {
            actualDest = generateConflictRenamePath(parentPath(actualDest), baseName(actualDest));
            item.destinationPath = actualDest;
        } else {
            item.conflict = ConflictKind::SameItem;
            item.outcome = ItemResult::Outcome::ConflictAborted;
            item.error = customError(
                EntryError::Kind::Io, EINVAL,
                QStringLiteral("source and destination refer to the same path"));
            return item;
        }
    }

    // Moving a directory into itself or a descendant is never valid.
    if (srcKind == 2) {
        const QString canonSrc = canonicalPath(item.sourcePath);
        QString existingAncestor = actualDest;
        QStringList tail;
        while (!existingAncestor.isEmpty() && !existsNoFollow(existingAncestor)) {
            tail.prepend(baseName(existingAncestor));
            const QString p = parentPath(existingAncestor);
            if (p == existingAncestor)
                break;
            existingAncestor = p;
        }
        QString canonDestProjected = canonicalPath(existingAncestor);
        for (const QString &seg : tail)
            canonDestProjected = joinPath(canonDestProjected, seg);

        if (!canonSrc.isEmpty() && !canonDestProjected.isEmpty()
            && isPathInside(canonDestProjected, canonSrc)) {
            item.conflict = ConflictKind::DestinationInsideSource;
            item.outcome = ItemResult::Outcome::ConflictAborted;
            item.error = customError(
                EntryError::Kind::Io, EINVAL,
                QStringLiteral("cannot move a directory into itself or its descendant"));
            return item;
        }
    }

    // If `source` is a relative symlink and moving it changes its parent
    // directory, verify its relative target at the new location would still
    // stay inside `canonicalRoot`.
    if (S_ISLNK(srcStat.st_mode) && !canonicalRoot.isEmpty()) {
        int linkErr = 0;
        QByteArray rawTarget;
        if (!readRawSymlinkTarget(item.sourcePath, &rawTarget, &linkErr)) {
            item.outcome = ItemResult::Outcome::Failed;
            item.error = errorFromErrno(linkErr, QStringLiteral("readlink source"));
            return item;
        }
        const QString targetStr = QFile::decodeName(rawTarget);
        const QString destParentCanon = canonicalPath(parentPath(actualDest));
        const QString resolvedAtDest = isAbsolutePath(targetStr)
            ? normalizePath(targetStr)
            : normalizePath(joinPath(destParentCanon, targetStr));
        if (destParentCanon.isEmpty() || !isPathInside(resolvedAtDest, canonicalRoot)) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = customError(
                EntryError::Kind::PermissionDenied, EPERM,
                QStringLiteral("moved symlink target would escape sandboxRoot"));
            return item;
        }
    }

    struct stat destStat {};
    int destErr = 0;
    int destKind = classifyExistingNoFollow(actualDest, &destStat, &destErr);
    if (destKind < 0) {
        item.outcome = ItemResult::Outcome::Failed;
        item.error = errorFromErrno(destErr, QStringLiteral("stat destination"));
        return item;
    }

    if (destKind != 0) {
        const bool typeMismatch = (srcKind != destKind);
        if (options.conflictPolicy == ConflictPolicy::Fail) {
            item.conflict = typeMismatch ? ConflictKind::TypeMismatch
                                         : ConflictKind::DestinationExists;
            item.outcome = ItemResult::Outcome::ConflictAborted;
            item.error = errorFromErrno(EEXIST, QStringLiteral("destination already exists"));
            return item;
        }
        if (options.conflictPolicy == ConflictPolicy::Skip) {
            item.conflict = typeMismatch ? ConflictKind::TypeMismatch
                                         : ConflictKind::DestinationExists;
            item.outcome = ItemResult::Outcome::SkippedConflict;
            return item;
        }
        if (options.conflictPolicy == ConflictPolicy::Rename) {
            actualDest = generateConflictRenamePath(parentPath(actualDest), baseName(actualDest));
            item.destinationPath = actualDest;
            if (!checkDestinationContainment(actualDest, canonicalRoot, &containErr)) {
                item.outcome = ItemResult::Outcome::ContainmentViolation;
                item.error = containErr;
                return item;
            }
            destKind = 0;
        } else if (options.conflictPolicy == ConflictPolicy::Overwrite) {
            if (typeMismatch) {
                item.conflict = ConflictKind::TypeMismatch;
                item.outcome = ItemResult::Outcome::ConflictAborted;
                item.error = errorFromErrno(
                    destKind == 2 ? EISDIR : ENOTDIR,
                    QStringLiteral("destination type mismatches source"));
                return item;
            }
            // Note: POSIX `rename(2)` replaces an existing non-directory with
            // a non-directory atomically, and replaces an EMPTY directory with
            // a directory. For a non-empty existing directory under Overwrite,
            // POSIX `rename` returns `ENOTEMPTY`/`EEXIST` — handled below via
            // merge-move or conflict reporting.
        }
    }

    // Attempt same-filesystem atomic rename first.
    int renameErr = 0;
    bool atomicDone = false;
    if (destKind == 0) {
        atomicDone = atomicRenameNoReplace(item.sourcePath, actualDest, &renameErr);
    } else if (destKind == 1 && srcKind == 1
               && options.conflictPolicy == ConflictPolicy::Overwrite) {
        if (::rename(QFile::encodeName(item.sourcePath).constData(),
                     QFile::encodeName(actualDest).constData()) == 0) {
            atomicDone = true;
        } else {
            renameErr = errno;
        }
    } else if (destKind == 2 && srcKind == 2
               && options.conflictPolicy == ConflictPolicy::Overwrite) {
        if (::rename(QFile::encodeName(item.sourcePath).constData(),
                     QFile::encodeName(actualDest).constData()) == 0) {
            atomicDone = true;
        } else {
            renameErr = errno;
            // If destination directory is non-empty on the same or another FS,
            // merge children by copy-and-delete so existing unrelated files in
            // the destination directory are preserved (matching `CloneDirectoryAsync`).
            if (renameErr == ENOTEMPTY || renameErr == EEXIST)
                renameErr = EXDEV;
        }
    }

    if (atomicDone) {
        item.moveMethod = MoveMethod::AtomicRename;
        item.outcome = ItemResult::Outcome::Succeeded;
        item.completedPaths.append(actualDest);
        return item;
    }

    if (renameErr != EXDEV) {
        if (renameErr == EEXIST) {
            item.conflict = ConflictKind::DestinationExists;
            item.outcome = ItemResult::Outcome::ConflictAborted;
        } else {
            item.outcome = ItemResult::Outcome::Failed;
        }
        item.error = errorFromErrno(renameErr, QStringLiteral("rename"));
        return item;
    }

    // EXDEV fallback: copy source -> actualDest, and ONLY if the entire copy
    // succeeded without error or cancellation, delete the source tree.
    item.moveMethod = MoveMethod::CopyAndDelete;
    if (!copyEntryRecursive(item.sourcePath, actualDest, options.conflictPolicy,
                            canonicalRoot, options.control, true, &item)) {
        // Source is untouched — guarantee data safety on failed/cancelled move!
        return item;
    }

    bool removeCancelled = false;
    EntryError removeErr;
    QStringList removedSourcePaths;
    if (!removeTreeRecursive(item.sourcePath, canonicalRoot, options.control,
                             &removedSourcePaths, &removeCancelled, &removeErr)) {
        if (removeCancelled) {
            item.outcome = ItemResult::Outcome::Cancelled;
            item.partialCleanup = PartialCleanupState::CompletedChildrenKept;
            return item;
        }
        item.outcome = ItemResult::Outcome::Failed;
        item.error = removeErr;
        item.partialCleanup = PartialCleanupState::CompletedChildrenKept;
        return item;
    }

    item.outcome = ItemResult::Outcome::Succeeded;
    return item;
}

} // namespace

QString generateConflictRenamePath(const QString &parentDirectory, const QString &desiredName)
{
    const QString normParent = normalizePath(parentDirectory);
    const QString initial = joinPath(normParent, desiredName);
    if (!existsNoFollow(initial))
        return initial;

    QString stem;
    QString ext;
    splitNameForConflict(desiredName, &stem, &ext);

    // Matches `FileOperationsHelpers.GetIncrementalName`: starts at `(2)` when
    // the base name already exists ("name (2).ext", "name (3).ext", ...).
    int index = 2;
    for (;;) {
        const QString candidateName = QStringLiteral("%1 (%2)%3").arg(stem).arg(index).arg(ext);
        const QString candidatePath = joinPath(normParent, candidateName);
        if (!existsNoFollow(candidatePath))
            return candidatePath;
        ++index;
    }
}

OperationResult copyItems(const QVector<TransferRequest> &requests,
                          const OperationOptions &options)
{
    OperationResult batch;
    batch.items.reserve(requests.size());

    QString canonicalRoot;
    EntryError rootErr;
    const bool rootValid = resolveSandboxRoot(options, &canonicalRoot, &rootErr);

    for (const TransferRequest &req : requests) {
        ItemResult item;
        item.sourcePath = toAbsoluteNormalized(req.sourcePath);
        item.destinationPath = toAbsoluteNormalized(req.destinationPath);

        if (batch.wasCancelled || options.control.isCancelled()) {
            item.outcome = ItemResult::Outcome::Cancelled;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        if (!rootValid) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = rootErr;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        if (req.sourcePath.isEmpty() || req.destinationPath.isEmpty()) {
            item.outcome = ItemResult::Outcome::Failed;
            item.error = customError(EntryError::Kind::NotFound, ENOENT,
                                     QStringLiteral("empty source or destination path"));
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        EntryError containErr;
        if (!checkSourceContainment(item.sourcePath, canonicalRoot, &containErr)) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = containErr;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }
        if (!checkDestinationContainment(item.destinationPath, canonicalRoot, &containErr)) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = containErr;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        const QString resolvedDest = resolveRequestedDestination(
            item.sourcePath, item.destinationPath, req.intoExistingDirectory);
        item.destinationPath = resolvedDest;

        if (copyEntryRecursive(item.sourcePath, resolvedDest, options.conflictPolicy,
                               canonicalRoot, options.control, true, &item)) {
            if (item.outcome != ItemResult::Outcome::SkippedConflict)
                item.outcome = ItemResult::Outcome::Succeeded;
        }

        batch.items.append(item);
        tallyItem(batch, item);
    }

    return batch;
}

ItemResult copyItem(const QString &sourcePath,
                    const QString &destinationPath,
                    const OperationOptions &options,
                    bool intoExistingDirectory)
{
    TransferRequest req;
    req.sourcePath = sourcePath;
    req.destinationPath = destinationPath;
    req.intoExistingDirectory = intoExistingDirectory;
    const OperationResult batch = copyItems({req}, options);
    return batch.items.isEmpty() ? ItemResult() : batch.items.constFirst();
}

OperationResult moveItems(const QVector<TransferRequest> &requests,
                          const OperationOptions &options)
{
    OperationResult batch;
    batch.items.reserve(requests.size());

    QString canonicalRoot;
    EntryError rootErr;
    const bool rootValid = resolveSandboxRoot(options, &canonicalRoot, &rootErr);

    for (const TransferRequest &req : requests) {
        if (batch.wasCancelled || options.control.isCancelled()) {
            ItemResult cancelled;
            cancelled.sourcePath = toAbsoluteNormalized(req.sourcePath);
            cancelled.destinationPath = toAbsoluteNormalized(req.destinationPath);
            cancelled.outcome = ItemResult::Outcome::Cancelled;
            batch.items.append(cancelled);
            tallyItem(batch, cancelled);
            continue;
        }

        if (!rootValid) {
            ItemResult rejected;
            rejected.sourcePath = toAbsoluteNormalized(req.sourcePath);
            rejected.destinationPath = toAbsoluteNormalized(req.destinationPath);
            rejected.outcome = ItemResult::Outcome::ContainmentViolation;
            rejected.error = rootErr;
            batch.items.append(rejected);
            tallyItem(batch, rejected);
            continue;
        }

        ItemResult item = executeSingleMove(req, canonicalRoot, options);
        batch.items.append(item);
        tallyItem(batch, item);
    }

    return batch;
}

ItemResult moveItem(const QString &sourcePath,
                    const QString &destinationPath,
                    const OperationOptions &options,
                    bool intoExistingDirectory)
{
    TransferRequest req;
    req.sourcePath = sourcePath;
    req.destinationPath = destinationPath;
    req.intoExistingDirectory = intoExistingDirectory;
    const OperationResult batch = moveItems({req}, options);
    return batch.items.isEmpty() ? ItemResult() : batch.items.constFirst();
}

ItemResult renameItem(const QString &sourcePath,
                      const QString &newName,
                      const OperationOptions &options)
{
    ItemResult item;
    item.sourcePath = toAbsoluteNormalized(sourcePath);

    if (options.control.isCancelled()) {
        item.outcome = ItemResult::Outcome::Cancelled;
        return item;
    }

    QString canonicalRoot;
    EntryError rootErr;
    if (!resolveSandboxRoot(options, &canonicalRoot, &rootErr)) {
        item.outcome = ItemResult::Outcome::ContainmentViolation;
        item.error = rootErr;
        return item;
    }

    if (sourcePath.isEmpty() || newName.isEmpty()
        || newName == QLatin1String(".") || newName == QLatin1String("..")
        || newName.contains(kPathSeparator) || newName.contains(QChar(0))) {
        item.outcome = ItemResult::Outcome::Failed;
        item.error = customError(
            EntryError::Kind::Io, EINVAL,
            QStringLiteral("invalid target name for renameItem"));
        return item;
    }

    const QString destPath = joinPath(parentPath(item.sourcePath), newName);
    TransferRequest req;
    req.sourcePath = item.sourcePath;
    req.destinationPath = destPath;
    req.intoExistingDirectory = false; // Rename targets the exact sibling name!
    return executeSingleMove(req, canonicalRoot, options);
}

OperationResult trashItems(const QStringList &sourcePaths,
                           const OperationOptions &options)
{
    OperationResult batch;
    batch.items.reserve(sourcePaths.size());

    QString canonicalRoot;
    EntryError rootErr;
    const bool rootValid = resolveSandboxRoot(options, &canonicalRoot, &rootErr);

    for (const QString &rawSource : sourcePaths) {
        ItemResult item;
        item.sourcePath = toAbsoluteNormalized(rawSource);

        if (batch.wasCancelled || options.control.isCancelled()) {
            item.outcome = ItemResult::Outcome::Cancelled;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        if (!rootValid) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = rootErr;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        if (rawSource.isEmpty()) {
            item.outcome = ItemResult::Outcome::Failed;
            item.error = customError(EntryError::Kind::NotFound, ENOENT,
                                     QStringLiteral("empty source path"));
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        EntryError containErr;
        if (!checkSourceContainment(item.sourcePath, canonicalRoot, &containErr)) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = containErr;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        struct stat st {};
        int statErr = 0;
        const int kind = classifyExistingNoFollow(item.sourcePath, &st, &statErr);
        if (kind < 0) {
            item.outcome = ItemResult::Outcome::Failed;
            item.error = errorFromErrno(statErr, QStringLiteral("stat source"));
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }
        if (kind == 0) {
            item.outcome = ItemResult::Outcome::Failed;
            item.error = errorFromErrno(ENOENT, QStringLiteral("source does not exist"));
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        EntryError trashReason;
        if (!canEstablishFreedesktopTrash(item.sourcePath, &trashReason)) {
            // Standing rule: NEVER fall back to permanent deletion when trash
            // is unavailable or across devices. Leave the source untouched.
            item.outcome = ItemResult::Outcome::TrashUnavailable;
            item.error = trashReason;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        // Note: Qt's QFile::moveToTrash checks `QFileInfo(source).exists()`
        // (stat, following symlinks), so it refuses broken symlinks with ENOENT.
        // Check `QFile::moveToTrash` and, if it fails for any reason, report
        // `TrashUnavailable` without touching the file.
        QString pathInTrash;
        QFile file(item.sourcePath);
        if (!file.moveToTrash()) {
            const int err = errno;
            item.outcome = ItemResult::Outcome::TrashUnavailable;
            item.error = customError(
                err != 0 ? errorFromErrno(err).kind : EntryError::Kind::Io,
                err,
                file.errorString().isEmpty()
                    ? QStringLiteral("QFile::moveToTrash failed")
                    : file.errorString());
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        pathInTrash = normalizePath(file.fileName());
        item.destinationPath = pathInTrash;
        item.completedPaths.append(pathInTrash);
        item.outcome = ItemResult::Outcome::Succeeded;
        batch.items.append(item);
        tallyItem(batch, item);
    }

    return batch;
}

ItemResult trashItem(const QString &sourcePath,
                     const OperationOptions &options)
{
    const OperationResult batch = trashItems(QStringList{sourcePath}, options);
    return batch.items.isEmpty() ? ItemResult() : batch.items.constFirst();
}

OperationResult deleteItemsPermanently(const QStringList &sourcePaths,
                                       const OperationOptions &options)
{
    OperationResult batch;
    batch.items.reserve(sourcePaths.size());

    QString canonicalRoot;
    EntryError rootErr;
    const bool rootValid = resolveSandboxRoot(options, &canonicalRoot, &rootErr);

    for (const QString &rawSource : sourcePaths) {
        ItemResult item;
        item.sourcePath = toAbsoluteNormalized(rawSource);

        if (batch.wasCancelled || options.control.isCancelled()) {
            item.outcome = ItemResult::Outcome::Cancelled;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        if (!rootValid) {
            item.outcome = ItemResult::Outcome::ContainmentViolation;
            item.error = rootErr;
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        if (rawSource.isEmpty()) {
            item.outcome = ItemResult::Outcome::Failed;
            item.error = customError(EntryError::Kind::NotFound, ENOENT,
                                     QStringLiteral("empty source path"));
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        bool cancelled = false;
        EntryError err;
        if (!removeTreeRecursive(item.sourcePath, canonicalRoot, options.control,
                                 &item.completedPaths, &cancelled, &err)) {
            if (cancelled) {
                item.outcome = ItemResult::Outcome::Cancelled;
                if (!item.completedPaths.isEmpty())
                    item.partialCleanup = PartialCleanupState::CompletedChildrenKept;
            } else if (err.errnoValue == EPERM
                       && err.message.contains(QStringLiteral("sandboxRoot"))) {
                item.outcome = ItemResult::Outcome::ContainmentViolation;
                item.error = err;
            } else {
                item.outcome = ItemResult::Outcome::Failed;
                item.error = err;
                if (!item.completedPaths.isEmpty())
                    item.partialCleanup = PartialCleanupState::CompletedChildrenKept;
            }
            batch.items.append(item);
            tallyItem(batch, item);
            continue;
        }

        item.outcome = ItemResult::Outcome::Succeeded;
        batch.items.append(item);
        tallyItem(batch, item);
    }

    return batch;
}

ItemResult deleteItemPermanently(const QString &sourcePath,
                                 const OperationOptions &options)
{
    const OperationResult batch = deleteItemsPermanently(QStringList{sourcePath}, options);
    return batch.items.isEmpty() ? ItemResult() : batch.items.constFirst();
}

} // namespace files::fs
