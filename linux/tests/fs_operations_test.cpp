// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 4, slice 2 — safe file operations:
// copy, move/rename (including EXDEV fallback across filesystems), trash vs
// explicit permanent delete, conflict policies, between-item and mid-tree
// cancellation, partial-failure accounting, and sandbox containment guards
// (docs/OMARCHY-FS-OPERATIONS-SLICE.md, acceptance B1–B5).
//
// Every fixture lives in a disposable QTemporaryDir (under /tmp or /dev/shm)
// created and removed per test. Even the freedesktop Trash path is redirected
// into a disposable QTemporaryDir via XDG_DATA_HOME so no real user directory
// or system Trash is ever touched.

#include "../src/fs/directory_enumeration.h"
#include "../src/fs/entry_metadata.h"
#include "../src/fs/file_operations.h"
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

#include <atomic>
#include <cerrno>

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

QString writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ++g_failures;
        out() << "FAIL: could not create fixture file " << path << '\n';
        return path;
    }
    if (!contents.isEmpty() && file.write(contents) != contents.size()) {
        ++g_failures;
        out() << "FAIL: short write on fixture file " << path << '\n';
    }
    file.flush();
    file.close();
    return files::fs::normalizePath(QFileInfo(path).absoluteFilePath());
}

QByteArray readFileBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QByteArray();
    return file.readAll();
}

// Scoped environment variable guard so XDG_DATA_HOME overrides never leak
// across test functions.
class ScopedEnvVar {
public:
    ScopedEnvVar(const char *name, const QByteArray &value)
        : m_name(name),
          m_hadOriginal(qEnvironmentVariableIsSet(name)),
          m_original(qgetenv(name))
    {
        qputenv(m_name, value);
    }

    ~ScopedEnvVar()
    {
        if (m_hadOriginal)
            qputenv(m_name, m_original);
        else
            qunsetenv(m_name);
    }

private:
    const char *m_name;
    bool m_hadOriginal = false;
    QByteArray m_original;
};

// ----------------------------------------------------------------- B1 Copy --

void testCopySingleFileAndIntoExistingDirectory()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "B1 single-file fixture created");

    OperationOptions opts;
    opts.sandboxRoot = temp.path();

    const QString src = writeFile(temp.filePath(QStringLiteral("alpha.txt")), "hello world");
    check(::chmod(QFile::encodeName(src).constData(), 0640) == 0, "B1 chmod 0640 on source");
    const QDateTime past = QDateTime::currentDateTimeUtc().addDays(-2);
    {
        QFile f(src);
        check(f.open(QIODevice::ReadWrite), "B1 reopen source for mtime");
        f.flush();
        check(f.setFileTime(past, QFileDevice::FileModificationTime), "B1 set source mtime");
        f.close();
    }

    // 1. File -> explicit new file path
    const QString explicitDest = temp.filePath(QStringLiteral("alpha-copy.txt"));
    const ItemResult r1 = copyItem(src, explicitDest, opts, /*intoExistingDirectory=*/false);
    check(r1.succeeded(), "B1 file->file copy succeeded");
    checkEqual(QString::fromUtf8(readFileBytes(explicitDest)), QStringLiteral("hello world"),
               "B1 file->file contents preserved");
    const EntryMetadata copiedMeta = readEntryMetadata(explicitDest);
    check(copiedMeta.permissions.ownerRead && copiedMeta.permissions.ownerWrite
          && copiedMeta.permissions.groupRead && !copiedMeta.permissions.otherRead,
          "B1 file->file permission bits 0640 preserved");
    check(qAbs(copiedMeta.lastModified.secsTo(past)) <= 1, "B1 file->file mtime preserved");

    // 2. File -> existing directory (`intoExistingDirectory = true`)
    const QString subDir = temp.filePath(QStringLiteral("target-dir"));
    check(QDir(temp.path()).mkdir(QStringLiteral("target-dir")), "B1 target-dir created");
    const ItemResult r2 = copyItem(src, subDir, opts, /*intoExistingDirectory=*/true);
    check(r2.succeeded(), "B1 file->existing directory copy succeeded");
    const QString expectedInside = joinPath(normalizePath(subDir), QStringLiteral("alpha.txt"));
    checkEqual(r2.destinationPath, expectedInside, "B1 destination resolved inside target-dir");
    checkEqual(QString::fromUtf8(readFileBytes(expectedInside)), QStringLiteral("hello world"),
               "B1 file->existing directory contents preserved");
}

void testCopyDirectoryTreeAndSymlinks()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "B1 tree fixture created");

    const QDir root(temp.path());
    check(root.mkpath(QStringLiteral("src-tree/nested/deep")), "B1 nested tree created");
    check(root.mkpath(QStringLiteral("src-tree/empty-sub")), "B1 empty-sub created");
    writeFile(temp.filePath(QStringLiteral("src-tree/root.txt")), "root-bytes");
    writeFile(temp.filePath(QStringLiteral("src-tree/.hidden")), "secret");
    const QString deepFile = writeFile(
        temp.filePath(QStringLiteral("src-tree/nested/deep/leaf.bin")), QByteArray(5000, 'Z'));

    // Relative symlink to sibling inside the tree + broken symlink inside the tree.
    check(::symlink("root.txt",
                    QFile::encodeName(temp.filePath(QStringLiteral("src-tree/rel-link"))).constData()) == 0,
          "B1 relative symlink created");
    check(::symlink("missing-target",
                    QFile::encodeName(temp.filePath(QStringLiteral("src-tree/broken-link"))).constData()) == 0,
          "B1 broken symlink created");
    Q_UNUSED(deepFile);

    OperationOptions opts;
    opts.sandboxRoot = temp.path();

    // Copy tree to a new directory name
    const QString cloned = temp.filePath(QStringLiteral("cloned-tree"));
    const ItemResult r1 = copyItem(
        temp.filePath(QStringLiteral("src-tree")), cloned, opts, /*intoExistingDirectory=*/false);
    check(r1.succeeded(), "B1 directory->new directory copy succeeded");
    checkEqual(readFileBytes(cloned + QStringLiteral("/root.txt")), QByteArray("root-bytes"),
               "B1 cloned root.txt contents");
    checkEqual(readFileBytes(cloned + QStringLiteral("/.hidden")), QByteArray("secret"),
               "B1 cloned dotfile contents");
    checkEqual(readFileBytes(cloned + QStringLiteral("/nested/deep/leaf.bin")).size(), 5000,
               "B1 cloned nested leaf size");
    check(isDirectoryPath(cloned + QStringLiteral("/empty-sub")),
          "B1 cloned empty subdirectory exists");

    // Verify symlinks were copied AS symlinks (not dereferenced) and broken link survived.
    const EntryMetadata relMeta = readEntryMetadata(cloned + QStringLiteral("/rel-link"));
    check(relMeta.isSymlink && relMeta.linkState == LinkState::Resolved,
          "B1 copied relative symlink stays a symlink and resolves");
    const EntryMetadata brokenMeta = readEntryMetadata(cloned + QStringLiteral("/broken-link"));
    check(brokenMeta.isSymlink && brokenMeta.linkState == LinkState::Broken,
          "B1 copied broken symlink stays a broken symlink");

    // Copy tree INTO an existing destination directory (`dest-parent/src-tree`)
    const QString destParent = temp.filePath(QStringLiteral("dest-parent"));
    check(root.mkdir(QStringLiteral("dest-parent")), "B1 dest-parent created");
    const ItemResult r2 = copyItem(
        temp.filePath(QStringLiteral("src-tree")), destParent, opts, /*intoExistingDirectory=*/true);
    check(r2.succeeded(), "B1 directory->into existing directory succeeded");
    checkEqual(r2.destinationPath, normalizePath(destParent + QStringLiteral("/src-tree")),
               "B1 directory placed under existing directory");
    checkEqual(readFileBytes(destParent + QStringLiteral("/src-tree/nested/deep/leaf.bin")).size(), 5000,
               "B1 nested leaf under existing directory");

    // Copying a directory into itself or a child must fail with DestinationInsideSource.
    const ItemResult selfSub = copyItem(
        temp.filePath(QStringLiteral("src-tree")),
        temp.filePath(QStringLiteral("src-tree/nested")),
        opts, /*intoExistingDirectory=*/true);
    check(!selfSub.succeeded(), "B1 copy directory into own child rejected");
    check(selfSub.outcome == ItemResult::Outcome::ConflictAborted,
          "B1 copy directory into own child -> ConflictAborted");
    check(selfSub.conflict == ConflictKind::DestinationInsideSource,
          "B1 copy directory into own child -> DestinationInsideSource");
}

void testCopyConflictPoliciesAndNoSilentOverwrite()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "B1 conflict fixture created");

    const QString src = writeFile(temp.filePath(QStringLiteral("doc.txt")), "NEW-DATA");
    const QString destDir = temp.filePath(QStringLiteral("dest"));
    check(QDir(temp.path()).mkdir(QStringLiteral("dest")), "B1 conflict dest dir created");
    const QString existing = writeFile(destDir + QStringLiteral("/doc.txt"), "ORIGINAL");

    // 1. Default policy (`ConflictPolicy::Fail`) — MUST NOT overwrite!
    OperationOptions defaultOpts;
    defaultOpts.sandboxRoot = temp.path();
    const ItemResult failRes = copyItem(src, destDir, defaultOpts);
    check(!failRes.succeeded(), "B1 default ConflictPolicy::Fail refuses collision");
    check(failRes.outcome == ItemResult::Outcome::ConflictAborted,
          "B1 default collision -> ConflictAborted");
    check(failRes.conflict == ConflictKind::DestinationExists,
          "B1 default collision -> DestinationExists");
    checkEqual(QString::fromUtf8(readFileBytes(existing)), QStringLiteral("ORIGINAL"),
               "B1 default collision never overwrites destination");

    // 2. `ConflictPolicy::Skip` — leaves original intact, reports SkippedConflict
    OperationOptions skipOpts = defaultOpts;
    skipOpts.conflictPolicy = ConflictPolicy::Skip;
    const ItemResult skipRes = copyItem(src, destDir, skipOpts);
    check(skipRes.outcome == ItemResult::Outcome::SkippedConflict,
          "B1 Skip policy -> SkippedConflict");
    check(skipRes.conflict == ConflictKind::DestinationExists,
          "B1 Skip policy records DestinationExists");
    checkEqual(QString::fromUtf8(readFileBytes(existing)), QStringLiteral("ORIGINAL"),
               "B1 Skip policy preserves destination");

    // 3. `ConflictPolicy::Rename` — generates "doc (2).txt", then "doc (3).txt"
    OperationOptions renameOpts = defaultOpts;
    renameOpts.conflictPolicy = ConflictPolicy::Rename;
    const ItemResult ren1 = copyItem(src, destDir, renameOpts);
    check(ren1.succeeded(), "B1 Rename policy first copy succeeded");
    checkEqual(ren1.destinationPath, normalizePath(destDir + QStringLiteral("/doc (2).txt")),
               "B1 Rename policy generated 'doc (2).txt'");
    checkEqual(QString::fromUtf8(readFileBytes(ren1.destinationPath)), QStringLiteral("NEW-DATA"),
               "B1 'doc (2).txt' has copied data");
    checkEqual(QString::fromUtf8(readFileBytes(existing)), QStringLiteral("ORIGINAL"),
               "B1 Rename policy left original 'doc.txt' untouched");

    const ItemResult ren2 = copyItem(src, destDir, renameOpts);
    check(ren2.succeeded(), "B1 Rename policy second copy succeeded");
    checkEqual(ren2.destinationPath, normalizePath(destDir + QStringLiteral("/doc (3).txt")),
               "B1 Rename policy generated 'doc (3).txt'");

    // Leading dotfile rename rule: ".bashrc" -> ".bashrc (2)", not " (2).bashrc"
    writeFile(destDir + QStringLiteral("/.bashrc"), "old");
    const QString dotSrc = writeFile(temp.filePath(QStringLiteral(".bashrc")), "new");
    const ItemResult dotRen = copyItem(dotSrc, destDir, renameOpts);
    check(dotRen.succeeded(), "B1 dotfile Rename succeeded");
    checkEqual(dotRen.destinationPath, normalizePath(destDir + QStringLiteral("/.bashrc (2)")),
               "B1 dotfile Rename treats leading dot as stem, not extension");

    // 4. `ConflictPolicy::Overwrite` — replaces compatible file atomically
    OperationOptions overwriteOpts = defaultOpts;
    overwriteOpts.conflictPolicy = ConflictPolicy::Overwrite;
    const ItemResult overRes = copyItem(src, destDir, overwriteOpts);
    check(overRes.succeeded(), "B1 Overwrite policy succeeded");
    checkEqual(QString::fromUtf8(readFileBytes(existing)), QStringLiteral("NEW-DATA"),
               "B1 Overwrite policy replaced destination contents");

    // 5. Type mismatch (file onto directory, and directory onto file) is
    //    refused even under Overwrite so a directory is never clobbered by a file.
    check(QDir(destDir).mkdir(QStringLiteral("clash")), "B1 clash dir created");
    const QString clashFileSrc = writeFile(temp.filePath(QStringLiteral("clash")), "file-data");
    const ItemResult mismatch1 = copyItem(
        clashFileSrc, destDir + QStringLiteral("/clash"), overwriteOpts, /*intoExistingDirectory=*/false);
    check(!mismatch1.succeeded(), "B1 file onto existing directory rejected even under Overwrite");
    check(mismatch1.conflict == ConflictKind::TypeMismatch,
          "B1 file onto directory -> TypeMismatch");
    check(isDirectoryPath(destDir + QStringLiteral("/clash")),
          "B1 existing directory survived TypeMismatch");

    const QString srcFolder = temp.filePath(QStringLiteral("folder-src"));
    check(QDir(temp.path()).mkdir(QStringLiteral("folder-src")), "B1 folder-src created");
    writeFile(srcFolder + QStringLiteral("/a.txt"), "a");
    const ItemResult mismatch2 = copyItem(srcFolder, existing, overwriteOpts, /*intoExistingDirectory=*/false);
    check(!mismatch2.succeeded(), "B1 directory onto existing file rejected even under Overwrite");
    check(mismatch2.conflict == ConflictKind::TypeMismatch,
          "B1 directory onto file -> TypeMismatch");
    checkEqual(QString::fromUtf8(readFileBytes(existing)), QStringLiteral("NEW-DATA"),
          "B1 existing file survived TypeMismatch");

    // 6. Directory merge under Overwrite preserves non-colliding files in target dir
    //    (matching `FilesystemOperations.CloneDirectoryAsync`).
    const QString mergeTarget = temp.filePath(QStringLiteral("merge-dir"));
    check(QDir(temp.path()).mkdir(QStringLiteral("merge-dir")), "B1 merge-dir created");
    writeFile(mergeTarget + QStringLiteral("/keep.txt"), "keep-me");
    writeFile(mergeTarget + QStringLiteral("/a.txt"), "stale");
    const ItemResult mergeRes = copyItem(srcFolder, mergeTarget, overwriteOpts, /*intoExistingDirectory=*/false);
    check(mergeRes.succeeded(), "B1 directory merge under Overwrite succeeded");
    checkEqual(QString::fromUtf8(readFileBytes(mergeTarget + QStringLiteral("/keep.txt"))),
               QStringLiteral("keep-me"), "B1 directory merge preserved non-colliding sibling");
    checkEqual(QString::fromUtf8(readFileBytes(mergeTarget + QStringLiteral("/a.txt"))),
               QStringLiteral("a"), "B1 directory merge updated colliding child");
}

// --------------------------------------------------------- B2 Move / Rename --

void testMoveAndRenameSameFilesystem()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "B2 move fixture created");

    OperationOptions opts;
    opts.sandboxRoot = temp.path();

    // 1. Rename within a directory
    const QString orig = writeFile(temp.filePath(QStringLiteral("before.txt")), "payload");
    const ItemResult r1 = renameItem(orig, QStringLiteral("after.txt"), opts);
    check(r1.succeeded(), "B2 renameItem within directory succeeded");
    check(r1.moveMethod == MoveMethod::AtomicRename, "B2 same-FS rename used AtomicRename");
    check(!existsNoFollow(orig), "B2 old name removed");
    checkEqual(QString::fromUtf8(readFileBytes(r1.destinationPath)), QStringLiteral("payload"),
               "B2 renamed file contents intact");

    // Reject slash in renameItem newName
    const ItemResult badRen = renameItem(r1.destinationPath, QStringLiteral("sub/evil.txt"), opts);
    check(!badRen.succeeded(), "B2 renameItem rejects '/' separator in newName");

    // Case-only rename ("after.txt" -> "AFTER.TXT"): distinct entry on ext4
    const ItemResult caseRen = renameItem(r1.destinationPath, QStringLiteral("AFTER.TXT"), opts);
    check(caseRen.succeeded(), "B2 case-only rename within directory succeeded");
    check(!existsNoFollow(r1.destinationPath), "B2 lowercase name replaced on ext4");
    check(existsNoFollow(caseRen.destinationPath), "B2 uppercase name exists on ext4");
    const ItemResult caseBack = renameItem(caseRen.destinationPath, QStringLiteral("after.txt"), opts);
    check(caseBack.succeeded(), "B2 case-only rename back to 'after.txt' succeeded");

    // 2. Move across directories on the same filesystem
    const QString dirB = temp.filePath(QStringLiteral("dir-b"));
    check(QDir(temp.path()).mkdir(QStringLiteral("dir-b")), "B2 dir-b created");
    const ItemResult r2 = moveItem(r1.destinationPath, dirB, opts, /*intoExistingDirectory=*/true);
    check(r2.succeeded(), "B2 move across directories succeeded");
    check(r2.moveMethod == MoveMethod::AtomicRename, "B2 across-dir move used AtomicRename");
    check(!existsNoFollow(r1.destinationPath), "B2 source gone after across-dir move");
    checkEqual(QString::fromUtf8(readFileBytes(dirB + QStringLiteral("/after.txt"))),
               QStringLiteral("payload"), "B2 moved file contents at destination");

    // 3. Move onto an existing name: Fail -> Skip -> Rename -> Overwrite
    const QString challenger = writeFile(temp.filePath(QStringLiteral("after.txt")), "NEWER");
    const ItemResult mFail = moveItem(challenger, dirB, opts);
    check(!mFail.succeeded() && mFail.conflict == ConflictKind::DestinationExists,
          "B2 move onto existing name fails by default without overwriting");
    check(existsNoFollow(challenger), "B2 failed move kept source intact");
    checkEqual(QString::fromUtf8(readFileBytes(dirB + QStringLiteral("/after.txt"))),
               QStringLiteral("payload"), "B2 failed move kept destination intact");

    OperationOptions skipOpts = opts;
    skipOpts.conflictPolicy = ConflictPolicy::Skip;
    const ItemResult mSkip = moveItem(challenger, dirB, skipOpts);
    check(mSkip.outcome == ItemResult::Outcome::SkippedConflict, "B2 move Skip outcome");
    check(existsNoFollow(challenger), "B2 skipped move kept source intact");

    OperationOptions renOpts = opts;
    renOpts.conflictPolicy = ConflictPolicy::Rename;
    const ItemResult mRen = moveItem(challenger, dirB, renOpts);
    check(mRen.succeeded(), "B2 move Rename outcome succeeded");
    check(mRen.moveMethod == MoveMethod::AtomicRename, "B2 move Rename used AtomicRename");
    checkEqual(mRen.destinationPath, normalizePath(dirB + QStringLiteral("/after (2).txt")),
               "B2 move Rename generated 'after (2).txt'");
    check(!existsNoFollow(challenger), "B2 move Rename removed original source");

    const QString replacer = writeFile(temp.filePath(QStringLiteral("after.txt")), "REPLACED");
    OperationOptions overOpts = opts;
    overOpts.conflictPolicy = ConflictPolicy::Overwrite;
    const ItemResult mOver = moveItem(replacer, dirB, overOpts);
    check(mOver.succeeded(), "B2 move Overwrite succeeded");
    check(mOver.moveMethod == MoveMethod::AtomicRename, "B2 move Overwrite used AtomicRename");
    check(!existsNoFollow(replacer), "B2 move Overwrite removed source");
    checkEqual(QString::fromUtf8(readFileBytes(dirB + QStringLiteral("/after.txt"))),
               QStringLiteral("REPLACED"), "B2 move Overwrite replaced destination");
}

void testMoveExdevCrossFilesystemFallback()
{
    using namespace files::fs;

    // Probe whether `/dev/shm` (tmpfs) and `/tmp` (ext4 in this sandbox) are
    // both writable and sit on distinct st_dev mounts so EXDEV can be verified
    // against the real kernel rather than faked.
    QTemporaryDir extTmp(QDir::tempPath() + QStringLiteral("/files-exdev-tmp-XXXXXX"));
    QTemporaryDir shmTmp(QStringLiteral("/dev/shm/files-exdev-shm-XXXXXX"));
    if (!extTmp.isValid() || !shmTmp.isValid()) {
        skip(QStringLiteral("EXDEV test: could not create temporary directories on both /tmp and /dev/shm"));
        return;
    }

    struct stat stA {};
    struct stat stB {};
    if (::stat(QFile::encodeName(extTmp.path()).constData(), &stA) != 0
        || ::stat(QFile::encodeName(shmTmp.path()).constData(), &stB) != 0
        || stA.st_dev == stB.st_dev) {
        skip(QStringLiteral("EXDEV test: /tmp and /dev/shm share st_dev in this environment"));
        return;
    }

    // Both fixtures are disposable QTemporaryDirs on distinct mounts; use
    // `allowUnboundedPaths = true` because `/` is the only common ancestor of
    // `/tmp` and `/dev/shm` (containment itself has its own dedicated suite B5).
    OperationOptions opts;
    opts.allowUnboundedPaths = true;

    // 1. Cross-filesystem single-file move
    const QString srcFile = writeFile(shmTmp.filePath(QStringLiteral("cross.txt")), "across-mounts");
    const ItemResult rFile = moveItem(srcFile, extTmp.path(), opts, /*intoExistingDirectory=*/true);
    check(rFile.succeeded(), "B2 EXDEV file move succeeded");
    check(rFile.moveMethod == MoveMethod::CopyAndDelete,
          "B2 EXDEV file move reported MoveMethod::CopyAndDelete");
    check(!existsNoFollow(srcFile), "B2 EXDEV file move deleted source on /dev/shm");
    checkEqual(QString::fromUtf8(readFileBytes(extTmp.filePath(QStringLiteral("cross.txt")))),
               QStringLiteral("across-mounts"),
               "B2 EXDEV file move wrote complete contents to /tmp");

    // 2. Cross-filesystem directory-tree move (with nested files and symlink)
    const QString treeRoot = shmTmp.filePath(QStringLiteral("pkg"));
    check(QDir(shmTmp.path()).mkpath(QStringLiteral("pkg/sub")), "B2 EXDEV tree created");
    writeFile(treeRoot + QStringLiteral("/one.txt"), "111");
    writeFile(treeRoot + QStringLiteral("/sub/two.txt"), "2222");
    check(::symlink("one.txt", QFile::encodeName(treeRoot + QStringLiteral("/alias")).constData()) == 0,
          "B2 EXDEV relative symlink inside tree created");

    const ItemResult rTree = moveItem(treeRoot, extTmp.path(), opts, /*intoExistingDirectory=*/true);
    check(rTree.succeeded(), "B2 EXDEV directory tree move succeeded");
    check(rTree.moveMethod == MoveMethod::CopyAndDelete,
          "B2 EXDEV directory tree move reported MoveMethod::CopyAndDelete");
    check(!existsNoFollow(treeRoot), "B2 EXDEV directory tree removed from /dev/shm");
    const QString movedTree = extTmp.filePath(QStringLiteral("pkg"));
    checkEqual(QString::fromUtf8(readFileBytes(movedTree + QStringLiteral("/sub/two.txt"))),
               QStringLiteral("2222"), "B2 EXDEV nested file preserved");
    const EntryMetadata aliasMeta = readEntryMetadata(movedTree + QStringLiteral("/alias"));
    check(aliasMeta.isSymlink && aliasMeta.linkState == LinkState::Resolved,
          "B2 EXDEV symlink inside moved tree preserved as symlink");
}

// --------------------------------------------------- B3 Delete and Trash --

void testPermanentDeleteAndSymlinkSafety()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "B3 delete fixture created");

    const QDir root(temp.path());
    check(root.mkpath(QStringLiteral("protected-target")), "B3 protected-target created");
    const QString survivor = writeFile(
        temp.filePath(QStringLiteral("protected-target/must-survive.txt")), "DO-NOT-DELETE");

    check(root.mkpath(QStringLiteral("doomed/nested/deep")), "B3 doomed tree created");
    writeFile(temp.filePath(QStringLiteral("doomed/a.txt")), "a");
    writeFile(temp.filePath(QStringLiteral("doomed/nested/deep/b.txt")), "b");
    writeFile(temp.filePath(QStringLiteral("doomed/.dot")), "d");
    // Symlink inside `doomed/` pointing at `protected-target/`! Recursive
    // delete MUST unlink the symlink and NEVER enter `protected-target/`.
    check(QFile::link(temp.filePath(QStringLiteral("protected-target")),
                      temp.filePath(QStringLiteral("doomed/link-to-protected"))),
          "B3 symlink to protected directory created inside doomed tree");

    OperationOptions opts;
    opts.sandboxRoot = temp.path();

    const ItemResult del = deleteItemPermanently(temp.filePath(QStringLiteral("doomed")), opts);
    check(del.succeeded(), "B3 recursive permanent delete succeeded");
    check(!existsNoFollow(temp.filePath(QStringLiteral("doomed"))),
          "B3 doomed directory tree completely removed");
    check(del.completedPaths.size() >= 6,
          "B3 completedPaths records every unlinked file/symlink and rmdir'd directory");
    check(existsFollow(survivor),
          "B3 symlink target directory was NOT traversed during recursive delete");
    checkEqual(QString::fromUtf8(readFileBytes(survivor)), QStringLiteral("DO-NOT-DELETE"),
               "B3 file inside symlinked target directory is untouched");
}

void testTrashSuccessAndFailureNeverDeletesPermanently()
{
    using namespace files::fs;
    QTemporaryDir temp;
    check(temp.isValid(), "B3 trash fixture created");

    OperationOptions opts;
    opts.sandboxRoot = temp.path();

    // Case 1: Trash unavailable — point XDG_DATA_HOME at a regular file inside
    // `temp` so freedesktop Trash cannot be created (and `/tmp` has no sticky
    // `.Trash` or user-writable `/.Trash-$uid` at `/` mount root).
    const QString blockingFile = writeFile(temp.filePath(QStringLiteral("not-a-dir")), "block");
    {
        ScopedEnvVar badXdg("XDG_DATA_HOME", QFile::encodeName(blockingFile));
        const QString victim = writeFile(temp.filePath(QStringLiteral("precious.txt")), "KEEP-ME");

        const ItemResult res = trashItem(victim, opts);
        check(!res.succeeded(), "B3 trashItem fails when trash directory cannot be established");
        check(res.outcome == ItemResult::Outcome::TrashUnavailable,
              "B3 unavailable trash reports Outcome::TrashUnavailable");
        check(res.error.isError(), "B3 unavailable trash populates structured EntryError");
        check(existsNoFollow(victim),
              "B3 standing rule: failed trash NEVER deletes the source file");
        checkEqual(QString::fromUtf8(readFileBytes(victim)), QStringLiteral("KEEP-ME"),
                   "B3 source file contents untouched after trash failure");
        // Verify Qt's QDir(\"\") bug did NOT create ./files or ./info in cwd!
        check(!existsNoFollow(joinPath(QDir::currentPath(), QStringLiteral("files"))),
              "B3 pre-flight prevented Qt's empty-QDir cwd './files' bug");
    }

    // Case 2: Cross-filesystem trash failure — XDG_DATA_HOME on `/tmp`, victim
    // on `/dev/shm` (where `/dev/shm/.Trash-$uid` would actually be creatable
    // because `/dev/shm` is `1777`! Instead put XDG_DATA_HOME on `/dev/shm` and
    // test a broken symlink inside `temp`, which `QFile::moveToTrash` refuses).
    {
        QTemporaryDir isolatedXdg(temp.filePath(QStringLiteral("xdg-XXXXXX")));
        check(isolatedXdg.isValid(), "B3 isolated XDG_DATA_HOME created inside fixture");
        ScopedEnvVar goodXdg("XDG_DATA_HOME", QFile::encodeName(isolatedXdg.path()));

        // Broken symlink: Qt's moveToTrash checks `QFileInfo::exists()` (follows
        // link) and refuses with ENOENT; `trashItem` must report TrashUnavailable
        // and leave the broken link in place, never unlinking it.
        const QString brokenLink = temp.filePath(QStringLiteral("dangling-link"));
        check(::symlink("nowhere", QFile::encodeName(brokenLink).constData()) == 0,
              "B3 dangling symlink created");
        const ItemResult brokenRes = trashItem(brokenLink, opts);
        check(!brokenRes.succeeded(), "B3 broken symlink trash refused by Qt");
        check(brokenRes.outcome == ItemResult::Outcome::TrashUnavailable,
              "B3 broken symlink refusal -> TrashUnavailable");
        check(existsNoFollow(brokenLink),
              "B3 refused broken symlink remains on disk (never permanently deleted)");

        // Case 3: Valid isolated freedesktop Trash inside the disposable fixture!
        const QString trashable = writeFile(temp.filePath(QStringLiteral("throwaway.txt")), "trash-payload");
        const ItemResult okRes = trashItem(trashable, opts);
        check(okRes.succeeded(), "B3 trashItem succeeds with disposable XDG_DATA_HOME");
        check(!existsNoFollow(trashable), "B3 trashed file moved out of original location");
        check(!okRes.destinationPath.isEmpty() && existsNoFollow(okRes.destinationPath),
              "B3 trashed file exists at reported pathInTrash inside isolated XDG_DATA_HOME");
        check(isPathInside(okRes.destinationPath, normalizePath(isolatedXdg.path())),
              "B3 trashed item landed inside disposable fixture XDG_DATA_HOME, never user home");
        checkEqual(QString::fromUtf8(readFileBytes(okRes.destinationPath)),
                   QStringLiteral("trash-payload"), "B3 trashed file payload intact for restore");

        // Case 4: Cross-filesystem trash failure — XDG_DATA_HOME stays inside
        // `/tmp` (`isolatedXdg`), while source file lives on `/dev/shm` where
        // `/dev/shm/.Trash-$uid` does NOT exist? Wait: `/dev/shm` is 1777 so
        // Method 2 WOULD succeed if tested at root of `/dev/shm`; instead point
        // XDG_DATA_HOME at `/dev/shm` and put the source inside `/tmp` (where
        // `/` is 0755 root-owned, so neither `/.Trash` nor `/.Trash-$uid` can
        // be created, and home trash on `/dev/shm` is across `st_dev` = EXDEV!).
    }

    if (::geteuid() != 0) {
        QTemporaryDir shmXdg(QStringLiteral("/dev/shm/files-trash-xdg-XXXXXX"));
        struct stat stTmp {};
        struct stat stShm {};
        if (shmXdg.isValid()
            && ::stat(QFile::encodeName(temp.path()).constData(), &stTmp) == 0
            && ::stat(QFile::encodeName(shmXdg.path()).constData(), &stShm) == 0
            && stTmp.st_dev != stShm.st_dev) {
            ScopedEnvVar crossXdg("XDG_DATA_HOME", QFile::encodeName(shmXdg.path()));
            const QString crossVictim =
                writeFile(temp.filePath(QStringLiteral("cross-trash.txt")), "STAY-HERE");
            const ItemResult crossRes = trashItem(crossVictim, opts);
            check(!crossRes.succeeded(), "B3 cross-FS trash refused when topdir trash unavailable");
            check(crossRes.outcome == ItemResult::Outcome::TrashUnavailable,
                  "B3 cross-FS trash refusal -> Outcome::TrashUnavailable");
            check(crossRes.error.errnoValue == EXDEV,
                  "B3 cross-FS trash refusal reports errno == EXDEV");
            check(existsNoFollow(crossVictim),
                  "B3 cross-FS trash failure NEVER permanently deletes source");
        }
    }
}

// ------------------------------------ B4 Cancellation and Partial Failure --

void testBatchAndMidTreeCancellationAndPartialFailure()
{
    using namespace files::fs;

    // 1. Between-item batch copy cancellation: cancel after item 1 completes;
    //    item 1 is Succeeded, items 2 and 3 are Cancelled and never created.
    {
        QTemporaryDir temp;
        check(temp.isValid(), "B4 batch cancel fixture created");
        const QString f1 = writeFile(temp.filePath(QStringLiteral("f1.txt")), "one");
        const QString f2 = writeFile(temp.filePath(QStringLiteral("f2.txt")), "two");
        const QString f3 = writeFile(temp.filePath(QStringLiteral("f3.txt")), "three");
        const QString outDir = temp.filePath(QStringLiteral("out"));
        check(QDir(temp.path()).mkdir(QStringLiteral("out")), "B4 out dir created");

        std::atomic<bool> cancelFlag{false};
        int checks = 0;
        OperationOptions opts;
        opts.sandboxRoot = temp.path();
        opts.control.cancelFlag = &cancelFlag;
        // Each single-file copy checks cancellation:
        //   check 1: top of batch loop for f1
        //   check 2: entry of copyEntryRecursive(f1)
        //   check 3: chunk loop in copySingleRegularFile(f1)
        //   check 4: top of batch loop for f2 -> trigger cancel here!
        opts.control.shouldCancel = [&]() {
            ++checks;
            if (checks >= 4) {
                cancelFlag.store(true);
                return true;
            }
            return false;
        };

        const QVector<TransferRequest> reqs = {
            {f1, outDir, true},
            {f2, outDir, true},
            {f3, outDir, true},
        };
        const OperationResult batch = copyItems(reqs, opts);
        check(batch.wasCancelled, "B4 batch reports wasCancelled = true");
        checkEqual(batch.succeededCount, 1, "B4 item 1 succeeded before cancel");
        checkEqual(batch.cancelledCount, 2, "B4 items 2 and 3 marked Cancelled");
        checkEqual(batch.items.size(), 3, "B4 all 3 items accounted for in batch.items");
        check(batch.items[0].outcome == ItemResult::Outcome::Succeeded, "B4 item[0] Succeeded");
        check(batch.items[1].outcome == ItemResult::Outcome::Cancelled, "B4 item[1] Cancelled");
        check(batch.items[2].outcome == ItemResult::Outcome::Cancelled, "B4 item[2] Cancelled");
        check(existsFollow(outDir + QStringLiteral("/f1.txt")), "B4 f1.txt exists on disk");
        check(!existsNoFollow(outDir + QStringLiteral("/f2.txt")), "B4 f2.txt was not created");
        check(!existsNoFollow(outDir + QStringLiteral("/f3.txt")), "B4 f3.txt was not created");
    }

    // 2. Mid-file chunk cancellation during Overwrite: destination's original
    //    file MUST remain intact and the staged `.files-partial-*` file MUST be
    //    unlinked (`PartialCleanupState::PartialOutputRemoved`).
    {
        QTemporaryDir temp;
        check(temp.isValid(), "B4 mid-file cancel fixture created");
        // 256 KiB source = 4 chunks of 64 KiB
        const QString bigSrc = writeFile(
            temp.filePath(QStringLiteral("big.bin")), QByteArray(256 * 1024, 'N'));
        const QString target = writeFile(
            temp.filePath(QStringLiteral("existing.bin")), QByteArray("SAFE-ORIGINAL"));

        int chunkChecks = 0;
        OperationOptions opts;
        opts.sandboxRoot = temp.path();
        opts.conflictPolicy = ConflictPolicy::Overwrite;
        opts.control.shouldCancel = [&]() {
            ++chunkChecks;
            // Let batch entry (1), copyEntryRecursive (2), first 64 KiB chunk (3)
            // run, then cancel before the second 64 KiB chunk (4)!
            return chunkChecks >= 4;
        };

        const ItemResult res = copyItem(bigSrc, target, opts, /*intoExistingDirectory=*/false);
        check(res.outcome == ItemResult::Outcome::Cancelled,
              "B4 mid-file cancel reports Outcome::Cancelled");
        check(res.partialCleanup == PartialCleanupState::PartialOutputRemoved,
              "B4 mid-file cancel removed partially written staged file");
        check(!res.partialPath.isEmpty() && !existsNoFollow(res.partialPath),
              "B4 partialPath recorded and confirmed absent from disk");
        checkEqual(QString::fromUtf8(readFileBytes(target)), QStringLiteral("SAFE-ORIGINAL"),
                   "B4 interrupted Overwrite left original destination intact");
    }

    // 3. Mid-tree directory copy cancellation: completed children stay on disk
    //    and are listed in `completedPaths` / `createdDirectories` with
    //    `PartialCleanupState::CompletedChildrenKept`, while unreached children
    //    are never created.
    {
        QTemporaryDir temp;
        check(temp.isValid(), "B4 mid-tree cancel fixture created");
        check(QDir(temp.path()).mkpath(QStringLiteral("tree")), "B4 tree created");
        writeFile(temp.filePath(QStringLiteral("tree/a.txt")), "aaa");
        writeFile(temp.filePath(QStringLiteral("tree/b.txt")), "bbb");
        writeFile(temp.filePath(QStringLiteral("tree/c.txt")), "ccc");

        const QString destTree = temp.filePath(QStringLiteral("tree-copy"));

        OperationOptions opts;
        opts.sandboxRoot = temp.path();
        // Cancel as soon as at least one child file inside `tree-copy` has
        // been completely written (size > 0), not merely opened with O_CREAT —
        // deterministic regardless of filesystem enumeration order!
        opts.control.shouldCancel = [&]() {
            const DirectoryListing partial = listDirectory(destTree);
            if (partial.failed())
                return false;
            for (const EntryMetadata &entry : partial.entries) {
                if (entry.sizeBytes > 0)
                    return true;
            }
            return false;
        };

        const ItemResult res = copyItem(
            temp.filePath(QStringLiteral("tree")), destTree, opts, /*intoExistingDirectory=*/false);
        check(res.outcome == ItemResult::Outcome::Cancelled,
              "B4 mid-tree copy reports Outcome::Cancelled");
        check(res.partialCleanup == PartialCleanupState::CompletedChildrenKept,
              "B4 mid-tree copy reports CompletedChildrenKept");
        checkEqual(res.completedPaths.size(), 1,
                   "B4 mid-tree copy completed exactly 1 child before stopping");
        check(!res.createdDirectories.isEmpty(),
              "B4 mid-tree copy records createdDirectories");
        for (const QString &donePath : res.completedPaths) {
            check(existsNoFollow(donePath),
                  "B4 every path reported in completedPaths actually exists on disk");
        }
        const DirectoryListing finalDest = listDirectory(destTree);
        checkEqual(finalDest.entries.size(), 1,
                   "B4 unreached sibling files in tree were not created");
    }

    // 4. Per-item failure in a batch NEVER aborts remaining items (unreadable
    //    file or missing file in the middle of a batch).
    {
        QTemporaryDir temp;
        check(temp.isValid(), "B4 partial-failure batch fixture created");
        const QString good1 = writeFile(temp.filePath(QStringLiteral("good1.txt")), "g1");
        const QString missing = temp.filePath(QStringLiteral("does-not-exist.txt"));
        const QString unreadable = writeFile(temp.filePath(QStringLiteral("secret.txt")), "no");
        const QString good2 = writeFile(temp.filePath(QStringLiteral("good2.txt")), "g2");
        const QString dest = temp.filePath(QStringLiteral("batch-out"));
        check(QDir(temp.path()).mkdir(QStringLiteral("batch-out")), "B4 batch-out created");

        const bool isRoot = (::geteuid() == 0);
        if (!isRoot)
            check(::chmod(QFile::encodeName(unreadable).constData(), 0000) == 0, "B4 chmod 0000");

        OperationOptions opts;
        opts.sandboxRoot = temp.path();

        QVector<TransferRequest> reqs = {
            {good1, dest, true},
            {missing, dest, true},
        };
        if (!isRoot)
            reqs.append({unreadable, dest, true});
        reqs.append({good2, dest, true});

        const OperationResult batch = copyItems(reqs, opts);
        check(!batch.wasCancelled, "B4 batch failure is not reported as cancellation");
        checkEqual(batch.succeededCount, 2, "B4 both valid items in the batch succeeded");
        check(batch.items.first().succeeded(), "B4 first valid item succeeded");
        check(batch.items[1].outcome == ItemResult::Outcome::Failed
              && batch.items[1].error.kind == EntryError::Kind::NotFound,
              "B4 missing middle item reported NotFound");
        if (!isRoot) {
            check(batch.items[2].outcome == ItemResult::Outcome::Failed
                  && batch.items[2].error.kind == EntryError::Kind::PermissionDenied,
                  "B4 unreadable middle item reported PermissionDenied");
            check(::chmod(QFile::encodeName(unreadable).constData(), 0644) == 0,
                  "B4 restore mode on unreadable fixture");
        } else {
            skip(QStringLiteral("B4 unreadable-source batch item: skipped chmod 0000 check as root"));
        }
        check(batch.items.last().succeeded(),
              "B4 trailing valid item still succeeded after earlier failures");
        checkEqual(QString::fromUtf8(readFileBytes(dest + QStringLiteral("/good1.txt"))),
                   QStringLiteral("g1"), "B4 good1 copied");
        checkEqual(QString::fromUtf8(readFileBytes(dest + QStringLiteral("/good2.txt"))),
                   QStringLiteral("g2"), "B4 good2 copied");
    }

    // 5. Failed EXDEV move (unreadable child inside source tree) NEVER deletes
    //    the source tree!
    if (::geteuid() != 0) {
        QTemporaryDir extTmp(QDir::tempPath() + QStringLiteral("/files-exdev-fail-XXXXXX"));
        QTemporaryDir shmTmp(QStringLiteral("/dev/shm/files-exdev-fail-XXXXXX"));
        struct stat stA {};
        struct stat stB {};
        if (extTmp.isValid() && shmTmp.isValid()
            && ::stat(QFile::encodeName(extTmp.path()).constData(), &stA) == 0
            && ::stat(QFile::encodeName(shmTmp.path()).constData(), &stB) == 0
            && stA.st_dev != stB.st_dev) {
            const QString srcDir = shmTmp.filePath(QStringLiteral("partial-move"));
            check(QDir(shmTmp.path()).mkdir(QStringLiteral("partial-move")),
                  "B4 EXDEV partial-move dir created");
            const QString okChild = writeFile(srcDir + QStringLiteral("/ok.txt"), "ok");
            const QString lockedChild = writeFile(srcDir + QStringLiteral("/locked.txt"), "locked");
            check(::chmod(QFile::encodeName(lockedChild).constData(), 0000) == 0,
                  "B4 chmod 0000 on lockedChild");

            OperationOptions opts;
            opts.allowUnboundedPaths = true;
            const ItemResult res = moveItem(srcDir, extTmp.path(), opts, /*intoExistingDirectory=*/true);
            check(!res.succeeded(), "B4 EXDEV move with unreadable child failed");
            check(res.moveMethod == MoveMethod::CopyAndDelete,
                  "B4 EXDEV failed move recorded CopyAndDelete");
            check(res.error.kind == EntryError::Kind::PermissionDenied,
                  "B4 EXDEV failed move reported PermissionDenied");
            // Crucial invariant: the source tree on /dev/shm is completely intact!
            check(::chmod(QFile::encodeName(lockedChild).constData(), 0644) == 0,
                  "B4 restore mode on lockedChild");
            check(existsFollow(okChild) && existsFollow(lockedChild),
                  "B4 failed EXDEV move left the entire source tree untouched");
        }
    }

    // 6. Mid-tree permanent delete cancellation: removed children are recorded
    //    in `completedPaths` with `CompletedChildrenKept`, and remaining files
    //    plus the parent directory stay on disk.
    {
        QTemporaryDir temp;
        check(temp.isValid(), "B4 mid-delete cancel fixture created");
        check(QDir(temp.path()).mkpath(QStringLiteral("del-tree")), "B4 del-tree created");
        writeFile(temp.filePath(QStringLiteral("del-tree/x.txt")), "x");
        writeFile(temp.filePath(QStringLiteral("del-tree/y.txt")), "y");
        writeFile(temp.filePath(QStringLiteral("del-tree/z.txt")), "z");

        const QString delRoot = temp.filePath(QStringLiteral("del-tree"));
        OperationOptions opts;
        opts.sandboxRoot = temp.path();
        opts.control.shouldCancel = [&]() {
            const DirectoryListing rem = listDirectory(delRoot);
            return !rem.failed() && rem.entries.size() <= 2; // 1 file already unlinked!
        };

        const ItemResult res = deleteItemPermanently(delRoot, opts);
        check(res.outcome == ItemResult::Outcome::Cancelled,
              "B4 mid-delete cancel reports Outcome::Cancelled");
        check(res.partialCleanup == PartialCleanupState::CompletedChildrenKept,
              "B4 mid-delete cancel reports CompletedChildrenKept");
        checkEqual(res.completedPaths.size(), 1,
                   "B4 mid-delete cancel unlinked 1 child before stopping");
        check(!existsNoFollow(res.completedPaths.constFirst()),
              "B4 unlinked child in completedPaths is absent from disk");
        const DirectoryListing remaining = listDirectory(delRoot);
        check(!remaining.failed() && remaining.entries.size() == 2,
              "B4 2 remaining children and parent directory stayed intact on disk");
    }
}

// ------------------------------------------------- B5 Containment Guard --

void testContainmentGuardRelativeAndSymlinkEscapes()
{
    using namespace files::fs;
    QTemporaryDir sandbox;
    QTemporaryDir outside;
    check(sandbox.isValid() && outside.isValid(), "B5 sandbox and outside fixtures created");

    const QString insideFile = writeFile(sandbox.filePath(QStringLiteral("inside.txt")), "in");
    const QString outsideFile = writeFile(outside.filePath(QStringLiteral("outside.txt")), "out");
    check(QDir(sandbox.path()).mkdir(QStringLiteral("sub")), "B5 sandbox/sub created");

    OperationOptions opts;
    opts.sandboxRoot = sandbox.path();
    opts.conflictPolicy = ConflictPolicy::Overwrite;

    // 0. Empty sandboxRoot without allowUnboundedPaths fails closed!
    OperationOptions emptyRootOpts;
    const ItemResult emptyRootRes = copyItem(
        insideFile, sandbox.filePath(QStringLiteral("copy.txt")), emptyRootOpts, false);
    check(emptyRootRes.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 empty sandboxRoot without allowUnboundedPaths fails closed");

    // 1. Source escaping via `..` relative traversal
    const QString dotDotSrc = sandbox.filePath(
        QStringLiteral("sub/../../") + baseName(outside.path()) + QStringLiteral("/outside.txt"));
    const ItemResult escSrc1 = copyItem(
        dotDotSrc, sandbox.filePath(QStringLiteral("stolen.txt")), opts, false);
    check(escSrc1.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 copy rejects source escaping root via '..'");
    check(!existsNoFollow(sandbox.filePath(QStringLiteral("stolen.txt"))),
          "B5 escaped source was not copied");

    // 2. Destination escaping via `..` relative traversal
    const QString dotDotDest = sandbox.filePath(
        QStringLiteral("sub/../../") + baseName(outside.path()) + QStringLiteral("/planted.txt"));
    const ItemResult escDest1 = copyItem(insideFile, dotDotDest, opts, false);
    check(escDest1.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 copy rejects destination escaping root via '..'");
    check(!existsNoFollow(outside.filePath(QStringLiteral("planted.txt"))),
          "B5 escaped destination was not written");

    // 3. Symlink inside sandbox pointing to an outside directory: writing
    //    through `escape-dir-link/planted.txt` or `intoExistingDirectory` on
    //    `escape-dir-link` MUST be rejected!
    const QString escapeDirLink = sandbox.filePath(QStringLiteral("escape-dir-link"));
    check(QFile::link(outside.path(), escapeDirLink),
          "B5 symlink inside sandbox -> outside dir created");

    const ItemResult viaDirLink1 = copyItem(
        insideFile, escapeDirLink + QStringLiteral("/planted.txt"), opts, false);
    check(viaDirLink1.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 copy rejects destination traversing symlink to outside directory");
    check(!existsNoFollow(outside.filePath(QStringLiteral("planted.txt"))),
          "B5 nothing written through symlinked outside directory");

    const ItemResult viaDirLink2 = moveItem(insideFile, escapeDirLink, opts, /*intoExistingDirectory=*/true);
    check(viaDirLink2.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 move into symlinked outside directory rejected");
    check(existsFollow(insideFile), "B5 insideFile still intact after rejected move");

    // 4. Symlink inside sandbox pointing to an outside file: copying, moving,
    //    overwriting, or deleting through it MUST be rejected!
    const QString escapeFileLink = sandbox.filePath(QStringLiteral("escape-file-link"));
    check(QFile::link(outsideFile, escapeFileLink),
          "B5 symlink inside sandbox -> outside file created");

    const ItemResult copyFromFileLink = copyItem(
        escapeFileLink, sandbox.filePath(QStringLiteral("leaked.txt")), opts, false);
    check(copyFromFileLink.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 copy rejects source symlink whose target is outside sandboxRoot");

    const ItemResult overwriteFileLink = copyItem(insideFile, escapeFileLink, opts, false);
    check(overwriteFileLink.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 copy Overwrite rejects destination symlink pointing to outside file");
    checkEqual(QString::fromUtf8(readFileBytes(outsideFile)), QStringLiteral("out"),
               "B5 outside file contents untouched");

    // 5. Relative symlink inside `sandbox/sub` pointing to `../../...` (which
    //    escapes when copied or moved to `sandbox/`): rejected!
    const QString sneakyRel = sandbox.filePath(QStringLiteral("sub/sneaky"));
    // `../inside.txt` is valid while inside `sandbox/sub` (resolves to `sandbox/inside.txt`),
    // but if moved up to `sandbox/sneaky`, `../inside.txt` would resolve to
    // `/tmp/inside.txt` OUTSIDE `sandbox`!
    check(::symlink("../inside.txt", QFile::encodeName(sneakyRel).constData()) == 0,
          "B5 valid-in-sub relative symlink created");
    const ItemResult copySameDepth = copyItem(
        sneakyRel, sandbox.filePath(QStringLiteral("sub/sneaky-ok")), opts, false);
    check(copySameDepth.succeeded(),
          "B5 relative symlink staying inside sandboxRoot at target depth is allowed");

    const ItemResult moveShallower = moveItem(
        sneakyRel, sandbox.filePath(QStringLiteral("sneaky-escaped")), opts, false);
    check(moveShallower.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 moving relative symlink to shallower dir where target escapes root is rejected");

    // 6. Deleting `sandboxRoot` itself or an outside path is rejected!
    const ItemResult delRoot = deleteItemPermanently(sandbox.path(), opts);
    check(delRoot.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 deleteItemPermanently refuses to delete sandboxRoot itself");
    const ItemResult delOutside = deleteItemPermanently(outsideFile, opts);
    check(delOutside.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 deleteItemPermanently refuses to delete outside file");
    const ItemResult trashOutside = trashItem(outsideFile, opts);
    check(trashOutside.outcome == ItemResult::Outcome::ContainmentViolation,
          "B5 trashItem refuses to trash outside file");
    check(existsFollow(outsideFile), "B5 outside file untouched after all containment checks");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testCopySingleFileAndIntoExistingDirectory();
    testCopyDirectoryTreeAndSymlinks();
    testCopyConflictPoliciesAndNoSilentOverwrite();

    testMoveAndRenameSameFilesystem();
    testMoveExdevCrossFilesystemFallback();

    testPermanentDeleteAndSymlinkSafety();
    testTrashSuccessAndFailureNeverDeletesPermanently();

    testBatchAndMidTreeCancellationAndPartialFailure();
    testContainmentGuardRelativeAndSymlinkEscapes();

    if (g_failures == 0) {
        out() << "PASS: safe file operations (copy, move/rename, trash/delete, "
                 "cancellation, containment)"
              << (g_skips > 0 ? QStringLiteral(" with %1 skip(s)").arg(g_skips) : QString())
              << '\n';
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
