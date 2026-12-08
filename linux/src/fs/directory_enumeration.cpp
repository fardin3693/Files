// Copyright (c) Files Community. Licensed under the MIT License.
//
// Directory enumeration; see directory_enumeration.h for the reference mapping.

#include "directory_enumeration.h"

#include <QDir>
#include <QFile>

#include <unistd.h>

#include <cerrno>

namespace files::fs {

namespace {

// Classifies why an entry could not be opened. The order matters: a path that
// does not exist is NotFound even when its parent is unreadable to us, and an
// existing non-directory is NotADirectory before anything else is considered.
DirectoryError openDiagnostics(const QString &path)
{
    if (path.isEmpty()) {
        DirectoryError error;
        error.kind = DirectoryErrorKind::InvalidArgument;
        error.message = QStringLiteral("empty path");
        return error;
    }

    const QFileInfo info(path);
    if (!QFileInfo::exists(path)) {
        // Not even an entry: distinguish "gone" from "parent unsearchable".
        // access(2) answers for this process, which is exactly the question
        // here — "could the kernel reach the path, and if not, is it because
        // we are not allowed to look?".
        const QByteArray parentPath = QFile::encodeName(QFileInfo(path).absolutePath());
        const bool parentExists = ::access(parentPath.constData(), F_OK) == 0;
        if (parentExists && ::access(parentPath.constData(), X_OK) != 0) {
            DirectoryError error;
            error.kind = DirectoryErrorKind::PermissionDenied;
            error.message = QStringLiteral("parent directory is not searchable");
            return error;
        }
        DirectoryError error;
        error.kind = DirectoryErrorKind::NotFound;
        error.message = QStringLiteral("directory does not exist");
        return error;
    }

    if (info.isSymLink() && !QFileInfo(path).exists()) {
        DirectoryError error;
        error.kind = DirectoryErrorKind::NotFound;
        error.message = QStringLiteral("path is a broken symlink");
        return error;
    }

    if (!info.isDir()) {
        DirectoryError error;
        error.kind = DirectoryErrorKind::NotADirectory;
        error.message = QStringLiteral("path is not a directory");
        return error;
    }

    // Read permission is what makes the entry list available: without it the
    // kernel answers EACCES and nothing can be listed. Execute (search) is a
    // *different* capability — a read-only directory lists names but stat() of
    // every entry fails with EACCES — so it is not an open failure here: the
    // listing succeeds and each entry carries its own permission error (see
    // unreadableEntryCount). The reference behaves the same way: FindFirstFile
    // lists the names, and the per-entry record is what fails later.
    //
    // The question is deliberately asked of access(2), not of the mode bits and
    // not of QFileInfo::isReadable() (which is also access(2), but collapses
    // "cannot see it" and "cannot read it" into one boolean). Mode bits alone
    // cannot answer it: a 0700 directory owned by *another* user has a read bit
    // this process cannot use, ACLs and `ro` mounts can deny a directory whose
    // bits allow it, and an 0111 directory has no read bit yet still needs the
    // read capability to be opened (verified here: readdir() returns EACCES for
    // the owner of an 0111 directory). access(2) answers what a listing attempt
    // will do, which is what an error result must predict. The entry's own mode
    // bits are still reported per entry by entry_metadata.h — different
    // question, kept apart on purpose.
    if (::access(QFile::encodeName(path).constData(), R_OK) != 0) {
        DirectoryError error;
        error.kind = DirectoryErrorKind::PermissionDenied;
        error.errnoValue = errno;
        error.message = QStringLiteral("directory is not readable by this process");
        return error;
    }

    return DirectoryError();
}

} // namespace

DirectoryListing listDirectory(const QString &path)
{
    DirectoryListing listing;
    if (path.isEmpty()) {
        listing.cause.kind = DirectoryErrorKind::InvalidArgument;
        listing.cause.message = QStringLiteral("empty path");
        return listing;
    }
    listing.path = normalizePath(QFileInfo(path).absoluteFilePath());

    const DirectoryError openError = openDiagnostics(path);
    if (openError.isError()) {
        // Never report an unreadable or absent directory as an empty one.
        listing.cause = openError;
        return listing;
    }

    QDir directory(path);
    // NameFilter::AllEntries admits directories, files, symlinks, and Qt's
    // "system" bucket — which is where a broken symlink lands. NoDotAndDotDot
    // drops "." and "..", matching the reference's explicit skip. Sorting is
    // left to the ordering core, so the enumeration order is the filesystem's.
    directory.setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System
                        | QDir::Hidden);
    directory.setSorting(QDir::Unsorted);

    // A directory can legitimately be empty, and QDir has no failure return:
    // an unreadable directory yields an empty list rather than an error. The
    // access check above is what separates the two cases, so "empty" here can
    // only mean empty.
    const QStringList names = directory.entryList();

    listing.entries.reserve(names.size());
    for (const QString &name : names) {
        EntryMetadata entry = readEntryMetadata(joinPath(listing.path, name), name);
        if (entry.error.isError())
            ++listing.unreadableEntryCount;
        listing.entries.append(entry);
    }
    return listing;
}

} // namespace files::fs
