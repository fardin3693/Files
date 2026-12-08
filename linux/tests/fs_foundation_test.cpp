// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused tests for the Module 4 filesystem foundation: Linux path semantics,
// entry metadata, and directory enumeration
// (docs/OMARCHY-FS-FOUNDATION-SLICE.md, acceptance B1–B4).
//
// Every fixture lives in a QTemporaryDir created and removed per test; no user
// file is read or written, and no path outside the temporary tree is used
// except "/" itself for path-semantics assertions (never enumerated).
//
// The unreadable-directory case needs a non-root user: root ignores the
// permission bits. The test creates the fixture, then verifies the actual
// outcome rather than assuming, and prints a SKIP note when the process can
// read a 000 directory anyway.

#include "../src/fs/directory_enumeration.h"
#include "../src/fs/entry_metadata.h"
#include "../src/fs/path_semantics.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

namespace {

int g_failures = 0;
int g_skips = 0;

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

void check(bool condition, const QString &what)
{
    if (!condition) {
        ++g_failures;
        out() << "FAIL: " << what << '\n';
    }
}

void checkEqual(const QString &actual, const QString &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void checkEqual(qint64 actual, qint64 expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void skip(const QString &what)
{
    ++g_skips;
    out() << "SKIP: " << what << '\n';
}

// Writes a file with the given contents and returns its absolute path.
QString writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        out() << "FAIL: could not create fixture file " << path << '\n';
        ++g_failures;
        return path;
    }
    if (!contents.isEmpty())
        file.write(contents);
    file.close();
    return QFileInfo(path).absoluteFilePath();
}

// The entry with this name, or a default-constructed metadata whose empty
// name makes the assertion fail loudly instead of silently passing.
files::fs::EntryMetadata entryNamed(const files::fs::DirectoryListing &listing,
                                    const QString &name)
{
    for (const files::fs::EntryMetadata &entry : listing.entries) {
        if (entry.name == name)
            return entry;
    }
    out() << "FAIL: no listed entry named " << name << '\n';
    ++g_failures;
    return files::fs::EntryMetadata();
}

// The names of a listing in a locale-independent order, for order-independent
// assertions. QStringList::sort() is locale-collated, which would make the
// expected order depend on the sandbox locale; QString::compare is not.
QStringList sortedNames(const files::fs::DirectoryListing &listing)
{
    QStringList names;
    names.reserve(listing.entries.size());
    for (const files::fs::EntryMetadata &entry : listing.entries)
        names.append(entry.name);
    std::sort(names.begin(), names.end(),
              [](const QString &a, const QString &b) { return a.compare(b) < 0; });
    return names;
}

// ---------------------------------------------------------------- B1 paths --

void testPathJoin()
{
    using files::fs::joinPath;
    checkEqual(joinPath(QStringLiteral("/a"), QStringLiteral("b")), QStringLiteral("/a/b"),
               "join: simple");
    checkEqual(joinPath(QStringLiteral("/a/"), QStringLiteral("b")), QStringLiteral("/a/b"),
               "join: base with trailing separator");
    checkEqual(joinPath(QStringLiteral("/a"), QStringLiteral("/b")), QStringLiteral("/b"),
               "join: rooted child replaces the base (POSIX)");
    checkEqual(joinPath(QStringLiteral("/"), QStringLiteral("b")), QStringLiteral("/b"),
               "join: root base");
    checkEqual(joinPath(QString(), QStringLiteral("/b")), QStringLiteral("/b"),
               "join: empty base");
    checkEqual(joinPath(QStringLiteral("/a"), QString()), QStringLiteral("/a"),
               "join: empty child");
    // The reference (PathNormalization.Combine) collapses a Windows drive root
    // to its letter. On Linux a drive path is an ordinary relative name.
    checkEqual(joinPath(QStringLiteral("/a"), QStringLiteral("C:\\b")),
               QStringLiteral("/a/C:\\b"),
               "join: a Windows path is not rooted on Linux and is not rewritten");
}

void testPathNormalize()
{
    using files::fs::normalizePath;
    checkEqual(normalizePath(QStringLiteral("//a///b")), QStringLiteral("/a/b"),
               "normalize: duplicate separators");
    checkEqual(normalizePath(QStringLiteral("/a/./b")), QStringLiteral("/a/b"),
               "normalize: dot component");
    checkEqual(normalizePath(QStringLiteral("/a/b/../c")), QStringLiteral("/a/c"),
               "normalize: dot-dot resolves lexically");
    checkEqual(normalizePath(QStringLiteral("/../a")), QStringLiteral("/a"),
               "normalize: dot-dot never climbs above the root");
    checkEqual(normalizePath(QStringLiteral("/a/b/")), QStringLiteral("/a/b"),
               "normalize: trailing separator removed");
    checkEqual(normalizePath(QStringLiteral("/")), QStringLiteral("/"),
               "normalize: root keeps its separator");
    checkEqual(normalizePath(QStringLiteral("a/../b")), QStringLiteral("b"),
               "normalize: relative stays relative");
    checkEqual(normalizePath(QStringLiteral("../a")), QStringLiteral("../a"),
               "normalize: a leading dot-dot survives in relative paths");
    checkEqual(normalizePath(QString()), QString(), "normalize: empty stays empty");
    checkEqual(normalizePath(QStringLiteral("plain")), QStringLiteral("plain"),
               "normalize: single component");

    // Case is preserved: Linux is case-sensitive, unlike NormalizePath()'s
    // ToUpperInvariant().
    checkEqual(normalizePath(QStringLiteral("/Home/Alice")), QStringLiteral("/Home/Alice"),
               "normalize: case is not folded (Linux case-sensitivity)");

    // Backslash is an ordinary filename character, not a separator.
    checkEqual(normalizePath(QStringLiteral("/a\\b/c")), QStringLiteral("/a\\b/c"),
               "normalize: backslash is a filename character, not a separator");

    // The reference's alternate-data-stream syntax ("name:stream") is a legal
    // Linux filename and must not be split or rejected.
    checkEqual(normalizePath(QStringLiteral("/a/file.txt:stream")),
               QStringLiteral("/a/file.txt:stream"),
               "normalize: a colon stays part of the name (no ADS on Linux)");
}

void testPathParentAndBase()
{
    using files::fs::baseName;
    using files::fs::isAbsolutePath;
    using files::fs::parentPath;
    using files::fs::pathComponents;

    checkEqual(parentPath(QStringLiteral("/a/b")), QStringLiteral("/a"), "parent: nested");
    checkEqual(parentPath(QStringLiteral("/a")), QStringLiteral("/"), "parent: top level");
    checkEqual(parentPath(QStringLiteral("/")), QStringLiteral("/"), "parent: root is its own parent");
    checkEqual(parentPath(QStringLiteral("a")), QStringLiteral("."), "parent: relative component");
    checkEqual(parentPath(QString()), QStringLiteral("."), "parent: empty");

    checkEqual(baseName(QStringLiteral("/a/b.txt")), QStringLiteral("b.txt"), "base: file");
    checkEqual(baseName(QStringLiteral("/a/b/")), QStringLiteral("b"), "base: trailing separator");
    checkEqual(baseName(QStringLiteral("/")), QStringLiteral("/"), "base: root");
    checkEqual(baseName(QString()), QString(), "base: empty");
    checkEqual(baseName(QStringLiteral("/a/.hidden")), QStringLiteral(".hidden"),
               "base: dot files are names, not extensions");

    checkEqual(pathComponents(QStringLiteral("/a/b/c")).join(QLatin1Char('|')),
               QStringLiteral("a|b|c"), "components: nested");
    checkEqual(pathComponents(QStringLiteral("/")).size(), 0, "components: root has none");

    check(isAbsolutePath(QStringLiteral("/a")), "absolute: leading slash");
    check(!isAbsolutePath(QStringLiteral("a/b")), "absolute: relative");
    check(!isAbsolutePath(QStringLiteral("C:\\Users")),
          "absolute: a Windows drive path is relative on Linux (no drive roots)");
    check(!isAbsolutePath(QString()), "absolute: empty is relative");
}

void testPathContainment()
{
    using files::fs::isPathInside;
    using files::fs::samePath;
    check(isPathInside(QStringLiteral("/a/b/c"), QStringLiteral("/a/b")),
          "containment: nested");
    check(isPathInside(QStringLiteral("/a/b"), QStringLiteral("/a/b")),
          "containment: equal paths count as inside");
    check(!isPathInside(QStringLiteral("/a/bc"), QStringLiteral("/a/b")),
          "containment: component boundary, not prefix");
    check(isPathInside(QStringLiteral("/a"), QStringLiteral("/")),
          "containment: root contains everything absolute");
    check(!isPathInside(QString(), QStringLiteral("/")), "containment: empty is not inside");
    check(!isPathInside(QStringLiteral("/x"), QString()), "containment: empty ancestor");

    // Case-sensitive comparison: this is the sharpest Linux-vs-Windows
    // difference in path handling.
    check(!samePath(QStringLiteral("/Home/a"), QStringLiteral("/home/a")),
          "case: paths differing only in case are different paths");
    check(samePath(QStringLiteral("/a/b/"), QStringLiteral("/a//b")),
          "same path: separators and trailing slash are normalized");
}

void testPathUrls()
{
    using files::fs::localPathFromUrl;
    using files::fs::urlFromLocalPath;
    checkEqual(localPathFromUrl(QStringLiteral("file:///tmp/a%20b.txt")),
               QStringLiteral("/tmp/a b.txt"), "url: percent-decoding");
    checkEqual(localPathFromUrl(QStringLiteral("file:///tmp/%C3%A9.txt")),
               QStringLiteral("/tmp/é.txt"), "url: UTF-8 names");
    checkEqual(localPathFromUrl(QStringLiteral("https://example.com/x")), QString(),
               "url: non-local URLs are rejected");
    checkEqual(localPathFromUrl(QString()), QString(), "url: empty");
    const QString roundTrip = QStringLiteral("/tmp/a b/é.txt");
    checkEqual(localPathFromUrl(urlFromLocalPath(roundTrip)), roundTrip,
               "url: local path round-trips through file://");
}

// ------------------------------------------------------------- B2 metadata --

void testMetadataForFilesAndDirectories()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "metadata fixture directory is created");

    const QString filePath = writeFile(temp.filePath(QStringLiteral("data.bin")),
                                       QByteArray(1234, 'x'));
    check(QDir(temp.path()).mkpath(QStringLiteral("sub")), "metadata fixture folder is created");

    const QDateTime known = QDateTime::currentDateTimeUtc().addDays(-3);
    {
        QFile file(filePath);
        check(file.open(QIODevice::ReadWrite), "fixture file reopens for timestamp");
        check(file.setFileTime(known, QFileDevice::FileModificationTime),
              "fixture file timestamp is set");
        file.close();
    }

    const EntryMetadata file = readEntryMetadata(filePath);
    check(!file.error.isError(), "file metadata has no error");
    checkEqual(file.name, QStringLiteral("data.bin"), "file: name");
    checkEqual(file.path, filePath, "file: absolute normalized path");
    check(file.type == EntryType::File, "file: type");
    check(!file.isSymlink, "file: not a symlink");
    check(file.linkState == LinkState::NotALink, "file: link state");
    checkEqual(file.sizeBytes, 1234, "file: raw byte size");
    check(file.lastModified.isValid(), "file: mtime is valid");
    check(qAbs(file.lastModified.secsTo(known)) <= 1, "file: mtime round-trips");
    check(file.permissions.ownerRead, "file: owner read flag");
    check(file.permissions.ownerWrite, "file: owner write flag");
    check(!file.isHidden, "file: not hidden");
    check(file.source == MetadataSource::Lstat, "file: metadata source is lstat");
    check(!file.groupsWithDirectories(), "file: groups with files");

    const QString dirPath = temp.filePath(QStringLiteral("sub"));
    const EntryMetadata dir = readEntryMetadata(dirPath);
    check(!dir.error.isError(), "directory metadata has no error");
    check(dir.type == EntryType::Directory, "directory: type");
    checkEqual(dir.sizeBytes, 0, "directory: size is 0 like the reference's folder FileSizeBytes");
    check(dir.permissions.ownerExecute, "directory: owner execute flag");
    check(dir.groupsWithDirectories(), "directory: groups with directories");
}

void testMetadataForSymlinks()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "symlink fixture directory is created");
    const QDir root(temp.path());
    check(root.mkpath(QStringLiteral("real-dir")), "symlink fixture folder is created");
    const QString filePath = writeFile(temp.filePath(QStringLiteral("plain.txt")), "hello"); // 5 bytes

    check(QFile::link(root.filePath(QStringLiteral("real-dir")),
                      root.filePath(QStringLiteral("link-to-dir"))),
          "symlink to a directory is created");
    check(QFile::link(filePath, root.filePath(QStringLiteral("link-to-file"))),
          "symlink to a file is created");
    check(QFile::link(root.filePath(QStringLiteral("missing")),
                      root.filePath(QStringLiteral("broken-link"))),
          "broken symlink is created");

    const EntryMetadata toDir = readEntryMetadata(root.filePath(QStringLiteral("link-to-dir")));
    check(!toDir.error.isError(), "link-to-dir: no entry error");
    check(toDir.isSymlink, "link-to-dir: is a symlink");
    check(toDir.linkState == LinkState::Resolved, "link-to-dir: resolved");
    check(toDir.type == EntryType::Directory, "link-to-dir: classified as a directory (D2)");
    check(toDir.groupsWithDirectories(), "link-to-dir: groups with directories");
    check(!toDir.resolvedTarget.isEmpty(), "link-to-dir: resolved target is reported");
    const QString expectedTarget = normalizePath(QFileInfo(root.filePath(
        QStringLiteral("real-dir"))).absoluteFilePath());
    checkEqual(toDir.resolvedTarget, expectedTarget, "link-to-dir: resolved target path");
    checkEqual(toDir.linkTarget, root.filePath(QStringLiteral("real-dir")),
               "link-to-dir: raw link target");

    const EntryMetadata toFile = readEntryMetadata(root.filePath(QStringLiteral("link-to-file")));
    check(toFile.isSymlink, "link-to-file: is a symlink");
    check(toFile.linkState == LinkState::Resolved, "link-to-file: resolved");
    check(toFile.type == EntryType::File, "link-to-file: classified as a file");
    checkEqual(toFile.sizeBytes, static_cast<qint64>(filePath.size()),
               "link-to-file: size is the link's own lstat size, not the target's");

    const EntryMetadata broken = readEntryMetadata(root.filePath(QStringLiteral("broken-link")));
    check(!broken.error.isError(), "broken-link: the entry itself is not an error");
    check(broken.isSymlink, "broken-link: is a symlink");
    check(broken.linkState == LinkState::Broken, "broken-link: broken state");
    check(broken.type == EntryType::File, "broken-link: groups with files");
    check(broken.linkTargetError.isError(), "broken-link: target error is described");
    check(broken.linkTargetError.kind == EntryError::Kind::NotFound,
          "broken-link: target error is NotFound");
    check(!broken.groupsWithDirectories(), "broken-link: does not group with directories");

    // Classification must agree with item_classification.h, which is the
    // contract the sort core consumes.
    check(toDir.groupsWithDirectories() == toDir.isDirectoryEntry(),
          "classification: directory grouping equals directory type");
}

void testMetadataPermissionFlags()
{
    using namespace files::fs;
    QTemporaryDir temp;
    const QString filePath = writeFile(temp.filePath(QStringLiteral("mode.txt")), "x");
    check(::chmod(QFile::encodeName(filePath).constData(), 0640) == 0,
          "fixture mode 0640 is applied");
    const EntryMetadata entry = readEntryMetadata(filePath);
    check(entry.permissions.ownerRead && entry.permissions.ownerWrite,
          "0640: owner read+write");
    check(!entry.permissions.ownerExecute, "0640: owner has no execute");
    check(entry.permissions.groupRead && !entry.permissions.groupWrite,
          "0640: group read only");
    check(!entry.permissions.otherRead && !entry.permissions.otherWrite,
          "0640: nothing for others");
    check(entry.permissions.anyRead(), "0640: readable by someone");

    check(::chmod(QFile::encodeName(filePath).constData(), 0000) == 0,
          "fixture mode 0000 is applied");
    const EntryMetadata unreadable = readEntryMetadata(filePath);
    check(!unreadable.error.isError(), "0000: metadata still readable (stat needs no file access)");
    check(!unreadable.permissions.anyRead(), "0000: nobody can read");
    check(::chmod(QFile::encodeName(filePath).constData(), 0644) == 0,
          "fixture mode is restored");
}

void testMetadataForHiddenAndMissing()
{
    using namespace files::fs;
    QTemporaryDir temp;
    const QString hiddenPath = writeFile(temp.filePath(QStringLiteral(".hidden.txt")), "x");
    const EntryMetadata hidden = readEntryMetadata(hiddenPath);
    check(hidden.isHidden, "dotfile: reported as hidden");
    checkEqual(hidden.name, QStringLiteral(".hidden.txt"), "dotfile: raw name keeps the dot");

    const EntryMetadata missing =
        readEntryMetadata(temp.filePath(QStringLiteral("nope.txt")));
    check(missing.error.isError(), "missing entry: reports an error");
    check(missing.error.kind == EntryError::Kind::NotFound, "missing entry: NotFound");
    checkEqual(missing.name, QStringLiteral("nope.txt"), "missing entry: name is still reported");
    check(missing.source == MetadataSource::None, "missing entry: no metadata source");

    const EntryMetadata empty = readEntryMetadata(QString());
    check(empty.error.kind == EntryError::Kind::NotFound, "empty path: reports NotFound");
}

// ---------------------------------------------------------- B3 enumeration --

void testEnumerationFixtureTree()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "enumeration fixture directory is created");
    const QDir root(temp.path());
    check(root.mkpath(QStringLiteral("nested/deeper")), "nested directories are created");
    check(root.mkdir(QStringLiteral("empty-dir")), "empty directory is created");
    const QString plain = writeFile(temp.filePath(QStringLiteral("plain.txt")), "abc");
    writeFile(temp.filePath(QStringLiteral(".dotfile")), "");
    writeFile(temp.filePath(QStringLiteral("with space.txt")), "");
    writeFile(temp.filePath(QStringLiteral("naïve — ünïcode.txt")), "");
    check(QFile::link(plain, root.filePath(QStringLiteral("link"))), "fixture symlink is created");
    // A broken symlink must be *listed* (the slice's documented decision),
    // unlike QFileSystemModel/QDir's default filter, which hides QDir::System.
    check(QFile::link(root.filePath(QStringLiteral("no-such-target")),
                      root.filePath(QStringLiteral("broken-link"))),
          "fixture broken symlink is created");

    const DirectoryListing listing = listDirectory(temp.path());
    check(!listing.failed(), "fixture listing succeeds");
    checkEqual(listing.path, normalizePath(temp.path()), "listing: reported path is normalized");

    // Sorted by QString::compare (code-point order), not by locale collation.
    QStringList expected = {QStringLiteral(".dotfile"),
                            QStringLiteral("broken-link"),
                            QStringLiteral("empty-dir"),
                            QStringLiteral("link"),
                            QStringLiteral("naïve — ünïcode.txt"),
                            QStringLiteral("nested"),
                            QStringLiteral("plain.txt"),
                            QStringLiteral("with space.txt")};
    std::sort(expected.begin(), expected.end(),
              [](const QString &a, const QString &b) { return a.compare(b) < 0; });
    checkEqual(sortedNames(listing).join(QLatin1Char('|')), expected.join(QLatin1Char('|')),
               "listing: every entry exactly once, without . or ..");

    const EntryMetadata dot = entryNamed(listing, QStringLiteral(".dotfile"));
    check(dot.isHidden, "listing: dotfile is reported hidden");
    const EntryMetadata spaced = entryNamed(listing, QStringLiteral("with space.txt"));
    checkEqual(spaced.sizeBytes, 0, "listing: empty file has size 0");
    const EntryMetadata unicode = entryNamed(listing, QStringLiteral("naïve — ünïcode.txt"));
    check(!unicode.error.isError(), "listing: unicode name survives enumeration");
    checkEqual(unicode.name, QStringLiteral("naïve — ünïcode.txt"),
               "listing: unicode name is byte-exact");
    const EntryMetadata broken = entryNamed(listing, QStringLiteral("broken-link"));
    check(broken.isSymlink && broken.linkState == LinkState::Broken,
          "listing: a broken symlink is listed with its broken state, not hidden");
    check(!broken.error.isError(), "listing: the broken link itself is not an entry error");
    const EntryMetadata nested = entryNamed(listing, QStringLiteral("nested"));
    check(nested.type == EntryType::Directory, "listing: nested directory type");
    // Non-recursive: the child of "nested" is not part of this listing.
    check(sortedNames(listing).filter(QStringLiteral("deeper")).isEmpty(),
          "listing: enumeration is not recursive");
    checkEqual(listing.unreadableEntryCount, 0, "listing: no unreadable entries");

    const DirectoryListing emptyDir = listDirectory(temp.filePath(QStringLiteral("empty-dir")));
    check(!emptyDir.failed(), "empty directory: no error");
    check(emptyDir.isEmpty(), "empty directory: empty listing");
}

void testEnumerationErrors()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "error fixture directory is created");
    const QString filePath = writeFile(temp.filePath(QStringLiteral("a-file.txt")), "x");

    const DirectoryListing missing = listDirectory(temp.filePath(QStringLiteral("nope")));
    check(missing.failed(), "missing directory: reports an error");
    check(missing.cause.kind == DirectoryErrorKind::NotFound, "missing directory: NotFound");
    check(missing.entries.isEmpty(), "missing directory: no entries");
    check(!missing.cause.message.isEmpty(), "missing directory: has a message");

    const DirectoryListing notADir = listDirectory(filePath);
    check(notADir.failed(), "path that is a file: reports an error");
    check(notADir.cause.kind == DirectoryErrorKind::NotADirectory,
          "path that is a file: NotADirectory");
    check(notADir.entries.isEmpty(), "path that is a file: no entries");

    const DirectoryListing empty = listDirectory(QString());
    check(empty.failed() && empty.cause.kind == DirectoryErrorKind::InvalidArgument,
          "empty path: InvalidArgument");

    // A broken symlink is not a directory.
    check(QFile::link(temp.filePath(QStringLiteral("gone")),
                      temp.filePath(QStringLiteral("dangling"))),
          "dangling link is created");
    const DirectoryListing dangling = listDirectory(temp.filePath(QStringLiteral("dangling")));
    check(dangling.failed() && dangling.cause.kind == DirectoryErrorKind::NotFound,
          "dangling symlink as directory: NotFound");

    // Recovery: the same layer keeps working after each error.
    const DirectoryListing after = listDirectory(temp.path());
    check(!after.failed(), "recovery: a valid listing still succeeds after errors");
    check(sortedNames(after).contains(QStringLiteral("a-file.txt")),
          "recovery: the valid listing contains the fixture file");
}

void testEnumerationUnreadableDirectory()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "unreadable fixture directory is created");
    const QString locked = temp.filePath(QStringLiteral("locked"));
    check(QDir(temp.path()).mkdir(QStringLiteral("locked")), "locked directory is created");
    writeFile(locked + QStringLiteral("/inside.txt"), "x");
    check(::chmod(QFile::encodeName(locked).constData(), 0000) == 0,
          "locked directory mode 000 is applied");

    const DirectoryListing listing = listDirectory(locked);
    const bool rootIgnoresMode = ::geteuid() == 0;

    if (rootIgnoresMode) {
        // Running as root: the permission bits do not stop the kernel. Report
        // the limitation instead of asserting a result that cannot happen.
        skip(QStringLiteral("unreadable-directory test: running as root (uid 0) ignores "
                            "mode bits; chmod 000 does not make a directory unreadable"));
        check(!listing.failed(), "root: the directory is still readable");
    } else {
        check(listing.failed(), "unreadable directory: reports an error, not an empty listing");
        check(listing.cause.kind == DirectoryErrorKind::PermissionDenied,
              "unreadable directory: PermissionDenied");
        check(listing.entries.isEmpty(), "unreadable directory: no entries reported");
    }

    // Execute-only (0111) cannot be listed either: the kernel needs the read
    // bit to open a directory for reading (verified directly in this sandbox:
    // access(2) with R_OK fails and readdir() returns EACCES for the owner of
    // an 0111 directory). The layer must classify it as a permission failure,
    // not as an empty directory.
    check(::chmod(QFile::encodeName(locked).constData(), 0111) == 0,
          "locked directory mode 0111 is applied");
    const files::fs::DirectoryListing searchOnly = listDirectory(locked);
    if (::geteuid() == 0) {
        skip(QStringLiteral("execute-only directory check: running as root ignores mode bits"));
    } else {
        check(searchOnly.failed(),
              "execute-only directory: reported as an error, not as an empty listing");
        check(searchOnly.cause.kind == files::fs::DirectoryErrorKind::PermissionDenied,
              "execute-only directory: PermissionDenied");
        check(searchOnly.entries.isEmpty(), "execute-only directory: no entries");
    }

    // Restore so the temporary directory can be removed cleanly.
    check(::chmod(QFile::encodeName(locked).constData(), 0700) == 0,
          "locked directory mode is restored");

    // Recovery after the failure: the parent still lists.
    const DirectoryListing parent = listDirectory(temp.path());
    check(!parent.failed(), "recovery: parent listing succeeds after permission error");
    check(sortedNames(parent).contains(QStringLiteral("locked")),
          "recovery: the formerly locked directory is listed");
}

// ------------------------------------------------------ B4 error/recovery --

void testPerEntryErrorsDoNotAbortTheListing()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "per-entry fixture directory is created");
    writeFile(temp.filePath(QStringLiteral("first.txt")), "1");
    writeFile(temp.filePath(QStringLiteral("second.txt")), "2");
    const QString sub = temp.filePath(QStringLiteral("sub"));
    check(QDir(temp.path()).mkdir(QStringLiteral("sub")), "per-entry fixture folder is created");
    writeFile(sub + QStringLiteral("/inner.txt"), "3");
    check(::chmod(QFile::encodeName(sub).constData(), 0111) == 0,
          "stat-impossible folder mode 0111 is applied");

    // Read+execute on the parent is intact, so the listing itself succeeds; a
    // directory the process may search but not read yields no entry failures,
    // and the two plain files must still be reported.
    const DirectoryListing listing = listDirectory(temp.path());
    check(!listing.failed(), "per-entry: the listing succeeds despite a limited child");
    const QStringList names = sortedNames(listing);
    check(names.contains(QStringLiteral("first.txt")) && names.contains(QStringLiteral("second.txt")),
          "per-entry: valid entries are not lost");
    check(names.contains(QStringLiteral("sub")), "per-entry: the limited folder is still listed");
    const EntryMetadata limited = entryNamed(listing, QStringLiteral("sub"));
    check(!limited.error.isError(), "per-entry: a search-only folder's own metadata is readable");
    check(::chmod(QFile::encodeName(sub).constData(), 0755) == 0,
          "stat-impossible folder mode is restored");

    // A search-only *parent* makes stat() of its children fail: the listing
    // (names only) must still succeed, and each entry must carry an error
    // rather than the whole listing failing.
    QTemporaryDir temp2;
    const QString locked = temp2.filePath(QStringLiteral("noexec"));
    check(QDir(temp2.path()).mkdir(QStringLiteral("noexec")), "noexec folder is created");
    writeFile(locked + QStringLiteral("/child.txt"), "x");
    check(::chmod(QFile::encodeName(locked).constData(), 0444) == 0,
          "read-only folder mode 0444 is applied");

    const DirectoryListing noExec = listDirectory(locked);
    if (::geteuid() == 0) {
        skip(QStringLiteral("per-entry stat-failure test: running as root ignores mode bits"));
    } else {
        // Read-without-search lists names but cannot stat them: the listing
        // itself succeeds and the failure is per entry, never a dropped entry
        // and never a directory-level error.
        check(!noExec.failed(), "noexec: the listing still succeeds");
        checkEqual(noExec.entries.size(), 1, "noexec: the child is still listed");
        checkEqual(noExec.unreadableEntryCount, 1, "noexec: one unreadable entry is counted");
        const EntryMetadata child = entryNamed(noExec, QStringLiteral("child.txt"));
        check(child.error.isError(), "noexec: the entry carries an error");
        check(child.error.kind == EntryError::Kind::PermissionDenied,
              "noexec: the entry's error is PermissionDenied");
        checkEqual(child.name, QStringLiteral("child.txt"),
                   "noexec: the entry keeps its name for the error state");
    }
    check(::chmod(QFile::encodeName(locked).constData(), 0755) == 0,
          "read-only folder mode is restored");
}

void testDirectoryOwnedByAnotherUser()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "foreign-owned fixture directory is created");
    // Outside a user namespace (uid 1001 here) chown fails; treat that as a
    // skip rather than a failure. Inside one it succeeds and this is the only
    // way to exercise "not readable because of our own permission bits, not
    // because of the owner bits" for a non-root process.
    if (::geteuid() == 0 || ::chown(QFile::encodeName(temp.path()).constData(), 0, 0) != 0) {
        skip(QStringLiteral("foreign-owned directory test: cannot chown in this sandbox"));
        return;
    }
    check(::chmod(QFile::encodeName(temp.path()).constData(), 0700) == 0,
          "foreign-owned directory mode 0700 is applied");
    const DirectoryListing listing = listDirectory(temp.path());
    check(listing.failed(), "foreign-owned 0700 directory: reports an error for a non-owner");
    check(listing.cause.kind == DirectoryErrorKind::PermissionDenied,
          "foreign-owned 0700 directory: PermissionDenied");
    check(::chown(QFile::encodeName(temp.path()).constData(), ::geteuid(), ::getegid()) == 0,
          "foreign-owned fixture is returned to the test user");
}

void testEnumerationIsStableAcrossRepeats()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "stability fixture directory is created");
    for (int i = 0; i < 20; ++i)
        writeFile(temp.filePath(QStringLiteral("f%1.txt").arg(i)), QByteArray(i, 'x'));
    const DirectoryListing first = listDirectory(temp.path());
    const DirectoryListing second = listDirectory(temp.path());
    check(!first.failed() && !second.failed(), "stability: both listings succeed");
    checkEqual(sortedNames(first).join(QLatin1Char('|')), sortedNames(second).join(QLatin1Char('|')),
               "stability: repeated listings report the same entries");
}

void testCanonicalHelpers()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "canonical fixture directory is created");
    const QString root = canonicalPath(temp.path());
    check(!root.isEmpty(), "canonical: the temporary root resolves");
    const QString filePath = writeFile(temp.filePath(QStringLiteral("inside.txt")), "x");
    check(isCanonicalPathInside(filePath, temp.path()),
          "canonical containment: a file inside resolves inside");
    check(isCanonicalPathInside(temp.path(), temp.path()),
          "canonical containment: a root contains itself");
    const QString outside = writeFile(QDir::tempPath() + QStringLiteral("/files-fs-outside.txt"), "");
    if (outside != filePath) {
        check(!isCanonicalPathInside(outside, temp.path()),
              "canonical containment: an outside file is not inside");
        QFile::remove(outside);
    }
    check(isDirectoryPath(temp.path()), "isDirectoryPath: a directory");
    check(!isDirectoryPath(filePath), "isDirectoryPath: a file");
    check(existsFollow(filePath) && existsNoFollow(filePath), "exists: a plain file");
    check(!existsFollow(temp.filePath(QStringLiteral("absent"))), "exists: an absent path");
    check(!existsNoFollow(temp.filePath(QStringLiteral("absent"))),
          "existsNoFollow: an absent path");
    const QString brokenLink = temp.filePath(QStringLiteral("dangling-for-exists"));
    check(::symlink("no-such-target", QFile::encodeName(brokenLink).constData()) == 0,
          "canonical: broken symlink created");
    check(!existsFollow(brokenLink), "existsFollow: false on a broken symlink");
    check(existsNoFollow(brokenLink), "existsNoFollow: true on a broken symlink (lstat)");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testPathJoin();
    testPathNormalize();
    testPathParentAndBase();
    testPathContainment();
    testPathUrls();

    testMetadataForFilesAndDirectories();
    testMetadataForSymlinks();
    testMetadataPermissionFlags();
    testMetadataForHiddenAndMissing();

    testEnumerationFixtureTree();
    testEnumerationErrors();
    testEnumerationUnreadableDirectory();

    testPerEntryErrorsDoNotAbortTheListing();
    testDirectoryOwnedByAnotherUser();
    testEnumerationIsStableAcrossRepeats();
    testCanonicalHelpers();

    if (g_failures == 0) {
        out() << "PASS: filesystem foundation (paths, metadata, enumeration)"
              << (g_skips > 0 ? QStringLiteral(" with %1 skip(s)").arg(g_skips) : QString())
              << '\n';
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
