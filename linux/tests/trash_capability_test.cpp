// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 6, slice 2 — freedesktop Trash
// capability detection: Trash layout checks, per-mount candidates with
// the $topdir/.Trash ownership/sticky rule, .trashinfo contract parsing
// and file reading, input validation, cross-device selection, and the
// no-write guarantee (docs/OMARCHY-TRASH-CAPABILITY-SLICE.md).
//
// Fixture policy: every fixture lives in a disposable QTemporaryDir
// created and removed per test. No test consults $HOME, XDG_*
// directories, or any real Trash. .trashinfo fixtures are written by
// the test and read back by the module; the module never writes.
// Ownership-mismatch cases inject a wrong uid instead of chown (the
// sandbox forbids chown). Nothing is moved, deleted, purged, or
// restored; trashItems() is never called.

#include "../src/integrations/trash_capability.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QTextStream>

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace {

using namespace files::integrations;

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

void checkEqual(int actual, int expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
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

template <typename Enum>
void checkEqual(Enum actual, Enum expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected enum value: " << int(expected)
              << "\n  actual enum value:   " << int(actual) << '\n';
    }
}

void skip(const QString &what)
{
    ++g_skips;
    out() << "SKIP: " << what << '\n';
}

quint32 currentUid()
{
    return static_cast<quint32>(::getuid());
}

quint32 otherUid()
{
    return currentUid() + 1;
}

bool makeDir(const QString &path, mode_t mode = 0755)
{
    if (!QDir().mkpath(path))
        return false;
    return ::chmod(QFile::encodeName(path).constData(), mode) == 0;
}

bool writeFile(const QString &path, const QByteArray &contents, mode_t mode = 0644)
{
    const QString parentDir = path.left(path.lastIndexOf(QLatin1Char('/')));
    if (!QDir().mkpath(parentDir))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(contents);
    file.close();
    return ::chmod(QFile::encodeName(path).constData(), mode) == 0;
}

// Creates <trashDir>/files and <trashDir>/info.
bool makeTrashDirs(const QString &trashDir, mode_t trashMode = 0755, mode_t subMode = 0755)
{
    if (!makeDir(trashDir, trashMode))
        return false;
    if (!makeDir(trashDir + QStringLiteral("/files"), subMode))
        return false;
    if (!makeDir(trashDir + QStringLiteral("/info"), subMode))
        return false;
    return true;
}

// Creates <dataRoot>/Trash/{files,info} (the home Trash layout).
bool makeTrashLayout(const QString &dataRoot, mode_t trashMode = 0755, mode_t subMode = 0755)
{
    return makeTrashDirs(dataRoot + QStringLiteral("/Trash"), trashMode, subMode);
}

// Empty directory check that ignores "." and ".." and includes hidden
// entries, so "nothing was created" is actually verified.
bool isEmptyDir(const QString &path)
{
    const QDir dir(path);
    if (!dir.exists())
        return false;
    return dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty();
}

QByteArray trashInfoDoc(const QString &originalPath, const QString &date = QStringLiteral("2024-01-15T14:30:00"))
{
    const QString encoded = encodeTrashInfoPath(originalPath);
    return QByteArrayLiteral("[Trash Info]\nPath=") + encoded.toUtf8()
           + QByteArrayLiteral("\nDeletionDate=") + date.toUtf8() + QByteArrayLiteral("\n");
}

// ---------------------------------------------------------------------------
// Group 1 — Home Trash layout checks
// ---------------------------------------------------------------------------

void testHomeTrashLayout()
{
    const quint32 uid = currentUid();

    // Usable layout: Trash + files/ + info/ exist and are writable.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("usable: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("usable: layout created"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::Available,
                   QStringLiteral("usable layout is Available"));
        check(report.isAvailable(), QStringLiteral("usable layout isAvailable"));
        check(report.hasDeviceId, QStringLiteral("usable layout has device id"));
        check(report.hasCapacity, QStringLiteral("usable layout has capacity"));
        check(!report.readOnly, QStringLiteral("usable layout is not read-only"));
        check(report.availableBytes > 0, QStringLiteral("usable layout has available bytes"));
        check(!report.diagnostics.isEmpty(), QStringLiteral("usable layout has diagnostics"));
        checkEqual(report.filesDir, tmp.path() + QStringLiteral("/Trash/files"),
                   QStringLiteral("files dir path"));
        checkEqual(report.infoDir, tmp.path() + QStringLiteral("/Trash/info"),
                   QStringLiteral("info dir path"));
    }

    // Missing Trash entirely.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("missing: temp dir valid"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::Missing,
                   QStringLiteral("missing Trash is Missing"));
        check(!report.isAvailable(), QStringLiteral("missing Trash not available"));
        check(!report.diagnostics.isEmpty(), QStringLiteral("missing Trash has diagnostics"));
        // Detection must not create anything.
        check(!QFileInfo::exists(tmp.path() + QStringLiteral("/Trash")),
              QStringLiteral("missing Trash still missing after check (no creation)"));
    }

    // Missing files/ or info/ subdirectories.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("missing-sub: temp dir valid"));
        check(makeDir(tmp.path() + QStringLiteral("/Trash")), QStringLiteral("missing-sub: Trash created"));
        check(makeDir(tmp.path() + QStringLiteral("/Trash/files")), QStringLiteral("missing-sub: files created"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::Missing,
                   QStringLiteral("missing info/ is Missing"));
        checkEqual(report.infoCheck.availability, TrashAvailability::Missing,
                   QStringLiteral("info check is Missing"));
        check(report.filesCheck.available(), QStringLiteral("files check is Available"));
    }

    // Trash root is a regular file.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-root: temp dir valid"));
        check(writeFile(tmp.path() + QStringLiteral("/Trash"), QByteArrayLiteral("x")),
              QStringLiteral("file-root: Trash file written"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::NotDirectory,
                   QStringLiteral("file Trash root is NotDirectory"));
    }

    // files/ is a regular file.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-sub: temp dir valid"));
        check(makeDir(tmp.path() + QStringLiteral("/Trash")), QStringLiteral("file-sub: Trash created"));
        check(writeFile(tmp.path() + QStringLiteral("/Trash/files"), QByteArrayLiteral("x")),
              QStringLiteral("file-sub: files file written"));
        check(makeDir(tmp.path() + QStringLiteral("/Trash/info")), QStringLiteral("file-sub: info created"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::NotDirectory,
                   QStringLiteral("file files/ is NotDirectory"));
    }

    // Symlinked Trash root is rejected, never followed.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("symlink-root: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("symlink-root: layout created"));
        const QString trash = tmp.path() + QStringLiteral("/Trash");
        check(QDir().rmdir(trash + QStringLiteral("/files")), QStringLiteral("symlink-root: files removed"));
        check(QDir().rmdir(trash + QStringLiteral("/info")), QStringLiteral("symlink-root: info removed"));
        check(QDir().rmdir(trash), QStringLiteral("symlink-root: Trash removed"));
        check(makeDir(tmp.path() + QStringLiteral("/real")), QStringLiteral("symlink-root: real dir created"));
        check(::symlink(QFile::encodeName(tmp.path() + QStringLiteral("/real")).constData(),
                        QFile::encodeName(trash).constData()) == 0,
              QStringLiteral("symlink-root: symlink created"));
        const TrashDirectoryReport report = checkTrashDirectory(trash, uid);
        checkEqual(report.availability, TrashAvailability::Symlink,
                   QStringLiteral("symlinked Trash root is Symlink"));
    }

    // Symlinked files/ is rejected.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("symlink-sub: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("symlink-sub: layout created"));
        check(QDir().rmdir(tmp.path() + QStringLiteral("/Trash/files")),
              QStringLiteral("symlink-sub: files removed"));
        check(makeDir(tmp.path() + QStringLiteral("/elsewhere")), QStringLiteral("symlink-sub: elsewhere created"));
        check(::symlink(QFile::encodeName(tmp.path() + QStringLiteral("/elsewhere")).constData(),
                        QFile::encodeName(tmp.path() + QStringLiteral("/Trash/files")).constData()) == 0,
              QStringLiteral("symlink-sub: symlink created"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::Symlink,
                   QStringLiteral("symlinked files/ is Symlink"));
    }

    // Unwritable layout (read-only directories).
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("unwritable: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("unwritable: layout created"));
        check(::chmod(QFile::encodeName(tmp.path() + QStringLiteral("/Trash")).constData(), 0555) == 0,
              QStringLiteral("unwritable: Trash made read-only"));
        check(::chmod(QFile::encodeName(tmp.path() + QStringLiteral("/Trash/files")).constData(), 0555) == 0,
              QStringLiteral("unwritable: files made read-only"));
        check(::chmod(QFile::encodeName(tmp.path() + QStringLiteral("/Trash/info")).constData(), 0555) == 0,
              QStringLiteral("unwritable: info made read-only"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), uid);
        checkEqual(report.availability, TrashAvailability::Unwritable,
                   QStringLiteral("read-only layout is Unwritable"));
        check(!report.diagnostics.isEmpty(), QStringLiteral("unwritable layout has diagnostics"));
        // Restore write bits so the disposable fixture can be removed.
        ::chmod(QFile::encodeName(tmp.path() + QStringLiteral("/Trash")).constData(), 0755);
        ::chmod(QFile::encodeName(tmp.path() + QStringLiteral("/Trash/files")).constData(), 0755);
        ::chmod(QFile::encodeName(tmp.path() + QStringLiteral("/Trash/info")).constData(), 0755);
    }

    // Ownership mismatch via injected wrong uid (no chown needed).
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("ownership: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("ownership: layout created"));
        const TrashDirectoryReport report =
            checkTrashDirectory(tmp.path() + QStringLiteral("/Trash"), otherUid());
        checkEqual(report.availability, TrashAvailability::OwnershipMismatch,
                   QStringLiteral("wrong-uid layout is OwnershipMismatch"));
        checkEqual(report.trashRootCheck.availability, TrashAvailability::OwnershipMismatch,
                   QStringLiteral("root check is OwnershipMismatch"));
    }

    // Invalid inputs fail closed.
    {
        checkEqual(checkTrashDirectory(QString(), uid).availability, TrashAvailability::InvalidInput,
                   QStringLiteral("empty Trash path is InvalidInput"));
        checkEqual(checkTrashDirectory(QStringLiteral("relative/Trash"), uid).availability,
                   TrashAvailability::InvalidInput, QStringLiteral("relative Trash path is InvalidInput"));
    }
}

// ---------------------------------------------------------------------------
// Group 2 — Per-mount candidates and the $topdir/.Trash rule
// ---------------------------------------------------------------------------

void testPerMountCandidates()
{
    const quint32 uid = currentUid();
    const QString uidString = QString::number(uid);

    // No $topdir/.Trash: candidate is .Trash-<uid>, usable when laid out.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-basic: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-basic: topdir created"));
        check(makeTrashDirs(topdir + QStringLiteral("/.Trash-") + uidString),
              QStringLiteral("per-mount-basic: per-mount layout created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        checkEqual(report.mounts.size(), 1, QStringLiteral("per-mount-basic: one candidate"));
        const TrashMountCandidate &candidate = report.mounts.first();
        checkEqual(candidate.trashDir, topdir + QStringLiteral("/.Trash-") + uidString,
                   QStringLiteral("per-mount-basic: resolves to .Trash-<uid>"));
        checkEqual(int(candidate.kind), int(TrashMountCandidate::Kind::PerUserTopdir),
                   QStringLiteral("per-mount-basic: kind is PerUserTopdir"));
        check(!candidate.dotTrashExists, QStringLiteral("per-mount-basic: .Trash absent"));
        check(!candidate.dotTrashUsable, QStringLiteral("per-mount-basic: .Trash not usable"));
        check(candidate.report.isAvailable(), QStringLiteral("per-mount-basic: candidate available"));
        check(candidate.sameDeviceAsHomeTrash,
              QStringLiteral("per-mount-basic: same device as (missing) home ancestor"));
        check(!report.homeTrash.isAvailable(), QStringLiteral("per-mount-basic: home unavailable"));
        check(report.anyAvailable(), QStringLiteral("per-mount-basic: anyAvailable"));
    }

    // $topdir/.Trash with sticky bit + owned: candidate is .Trash/<uid>.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-subdir: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-subdir: topdir created"));
        check(makeDir(topdir + QStringLiteral("/.Trash"), 01777),
              QStringLiteral("per-mount-subdir: sticky .Trash created"));
        check(makeTrashDirs(topdir + QStringLiteral("/.Trash/") + uidString),
              QStringLiteral("per-mount-subdir: per-user layout created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        const TrashMountCandidate &candidate = report.mounts.first();
        checkEqual(candidate.trashDir, topdir + QStringLiteral("/.Trash/") + uidString,
                   QStringLiteral("per-mount-subdir: resolves to .Trash/<uid>"));
        checkEqual(int(candidate.kind), int(TrashMountCandidate::Kind::PerUserSubdir),
                   QStringLiteral("per-mount-subdir: kind is PerUserSubdir"));
        check(candidate.dotTrashExists, QStringLiteral("per-mount-subdir: .Trash exists"));
        check(candidate.dotTrashSticky, QStringLiteral("per-mount-subdir: .Trash sticky"));
        check(candidate.dotTrashOwnedByUser, QStringLiteral("per-mount-subdir: .Trash owned"));
        check(candidate.dotTrashUsable, QStringLiteral("per-mount-subdir: .Trash usable"));
        check(candidate.report.isAvailable(), QStringLiteral("per-mount-subdir: candidate available"));
    }

    // $topdir/.Trash without sticky bit: ignored, falls back to .Trash-<uid>.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-nosticky: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-nosticky: topdir created"));
        check(makeDir(topdir + QStringLiteral("/.Trash"), 0755),
              QStringLiteral("per-mount-nosticky: non-sticky .Trash created"));
        check(makeTrashDirs(topdir + QStringLiteral("/.Trash-") + uidString),
              QStringLiteral("per-mount-nosticky: per-mount layout created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        const TrashMountCandidate &candidate = report.mounts.first();
        checkEqual(candidate.trashDir, topdir + QStringLiteral("/.Trash-") + uidString,
                   QStringLiteral("per-mount-nosticky: falls back to .Trash-<uid>"));
        check(candidate.dotTrashExists, QStringLiteral("per-mount-nosticky: .Trash exists"));
        check(!candidate.dotTrashSticky, QStringLiteral("per-mount-nosticky: .Trash not sticky"));
        check(!candidate.dotTrashUsable, QStringLiteral("per-mount-nosticky: .Trash not usable"));
        check(candidate.report.isAvailable(), QStringLiteral("per-mount-nosticky: candidate available"));
        check(!candidate.diagnostics.isEmpty(), QStringLiteral("per-mount-nosticky: has diagnostics"));
    }

    // $topdir/.Trash owned by another user (wrong-uid injection): ignored.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-otherowner: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-otherowner: topdir created"));
        check(makeDir(topdir + QStringLiteral("/.Trash"), 01777),
              QStringLiteral("per-mount-otherowner: sticky .Trash created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = otherUid();
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        const TrashMountCandidate &candidate = report.mounts.first();
        checkEqual(candidate.trashDir, topdir + QStringLiteral("/.Trash-") + QString::number(otherUid()),
                   QStringLiteral("per-mount-otherowner: falls back to .Trash-<otheruid>"));
        check(candidate.dotTrashSticky, QStringLiteral("per-mount-otherowner: .Trash sticky"));
        check(!candidate.dotTrashOwnedByUser, QStringLiteral("per-mount-otherowner: .Trash not owned"));
        check(!candidate.dotTrashUsable, QStringLiteral("per-mount-otherowner: .Trash not usable"));
    }

    // $topdir/.Trash is a file or a symlink: ignored, falls back.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-badparent: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-badparent: topdir created"));
        check(writeFile(topdir + QStringLiteral("/.Trash"), QByteArrayLiteral("x")),
              QStringLiteral("per-mount-badparent: .Trash file written"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        const TrashMountCandidate &candidate = report.mounts.first();
        checkEqual(candidate.trashDir, topdir + QStringLiteral("/.Trash-") + uidString,
                   QStringLiteral("per-mount-badparent: file .Trash falls back"));
        check(candidate.dotTrashExists, QStringLiteral("per-mount-badparent: .Trash exists"));
        check(!candidate.dotTrashIsDirectory, QStringLiteral("per-mount-badparent: .Trash not dir"));
        check(!candidate.dotTrashUsable, QStringLiteral("per-mount-badparent: .Trash not usable"));
    }
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-linkparent: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-linkparent: topdir created"));
        check(makeDir(tmp.path() + QStringLiteral("/elsewhere")), QStringLiteral("per-mount-linkparent: elsewhere created"));
        check(::symlink(QFile::encodeName(tmp.path() + QStringLiteral("/elsewhere")).constData(),
                        QFile::encodeName(topdir + QStringLiteral("/.Trash")).constData()) == 0,
              QStringLiteral("per-mount-linkparent: .Trash symlink created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        const TrashMountCandidate &candidate = report.mounts.first();
        checkEqual(candidate.trashDir, topdir + QStringLiteral("/.Trash-") + uidString,
                   QStringLiteral("per-mount-linkparent: symlink .Trash falls back"));
        check(candidate.dotTrashIsSymlink, QStringLiteral("per-mount-linkparent: .Trash is symlink"));
        check(!candidate.dotTrashUsable, QStringLiteral("per-mount-linkparent: .Trash not usable"));
    }

    // Missing mount point and file mount point: per-mount diagnostics, no crash.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-badmount: temp dir valid"));
        check(writeFile(tmp.path() + QStringLiteral("/afile"), QByteArrayLiteral("x")),
              QStringLiteral("per-mount-badmount: file written"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {tmp.path() + QStringLiteral("/absent"), tmp.path() + QStringLiteral("/afile")};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        checkEqual(report.mounts.size(), 2, QStringLiteral("per-mount-badmount: two candidates"));
        check(!report.mounts[0].report.isAvailable(), QStringLiteral("per-mount-badmount: absent mount unavailable"));
        check(!report.mounts[1].report.isAvailable(), QStringLiteral("per-mount-badmount: file mount unavailable"));
        check(!report.mounts[0].diagnostics.isEmpty(), QStringLiteral("per-mount-badmount: absent has diagnostics"));
        check(!report.mounts[1].diagnostics.isEmpty(), QStringLiteral("per-mount-badmount: file has diagnostics"));
    }

    // Missing per-mount Trash layout: candidate Missing, home still wins.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("per-mount-missing: temp dir valid"));
        check(makeTrashLayout(tmp.path() + QStringLiteral("/data")),
              QStringLiteral("per-mount-missing: home layout created"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("per-mount-missing: topdir created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        check(report.homeTrash.isAvailable(), QStringLiteral("per-mount-missing: home available"));
        checkEqual(report.mounts.first().report.availability, TrashAvailability::Missing,
                   QStringLiteral("per-mount-missing: candidate Missing"));
        check(report.anyAvailable(), QStringLiteral("per-mount-missing: anyAvailable via home"));
    }
}

// ---------------------------------------------------------------------------
// Group 3 — .trashinfo content parsing (round-trip fixtures)
// ---------------------------------------------------------------------------

void testTrashInfoParsing()
{
    // Valid round-trip: test encodes, module decodes.
    {
        const QString original = QStringLiteral("/home/user/My Documents/report (final).txt");
        const QByteArray doc = trashInfoDoc(original);
        const TrashInfoParseResult result = parseTrashInfoContent(doc);
        checkEqual(result.kind, TrashInfoKind::Valid, QStringLiteral("round-trip is Valid"));
        check(result.isValid(), QStringLiteral("round-trip isValid"));
        checkEqual(result.record.originalPath, original, QStringLiteral("round-trip path preserved"));
        checkEqual(result.record.encodedPath, encodeTrashInfoPath(original),
                   QStringLiteral("round-trip encoded preserved"));
        check(result.record.deletionDate.isValid(), QStringLiteral("round-trip date valid"));
        checkEqual(result.record.deletionDate.date().year(), 2024, QStringLiteral("round-trip year"));
        checkEqual(result.record.deletionDate.time().hour(), 14, QStringLiteral("round-trip hour"));
    }

    // Non-ASCII and special characters round-trip.
    {
        const QString original = QStringLiteral("/tmp/üñïçødé file #1?.txt");
        const TrashInfoParseResult result = parseTrashInfoContent(trashInfoDoc(original));
        checkEqual(result.kind, TrashInfoKind::Valid, QStringLiteral("unicode round-trip is Valid"));
        checkEqual(result.record.originalPath, original, QStringLiteral("unicode path preserved"));
    }

    // CRLF + BOM are tolerated.
    {
        QByteArray doc = QByteArrayLiteral("\xEF\xBB\xBF[Trash Info]\r\nPath=/tmp/a.txt\r\nDeletionDate=2024-02-29T23:59:59\r\n");
        const TrashInfoParseResult result = parseTrashInfoContent(doc);
        checkEqual(result.kind, TrashInfoKind::Valid, QStringLiteral("CRLF+BOM is Valid"));
        checkEqual(result.record.originalPath, QStringLiteral("/tmp/a.txt"), QStringLiteral("CRLF+BOM path"));
    }

    // Leap-year and calendar validation.
    {
        checkEqual(parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a"), QStringLiteral("2023-02-29T00:00:00"))).kind,
                   TrashInfoKind::Malformed, QStringLiteral("2023-02-29 is Malformed (not a leap year)"));
        checkEqual(parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a"), QStringLiteral("2024-02-29T00:00:00"))).kind,
                   TrashInfoKind::Valid, QStringLiteral("2024-02-29 is Valid (leap year)"));
        checkEqual(parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a"), QStringLiteral("2024-13-01T00:00:00"))).kind,
                   TrashInfoKind::Malformed, QStringLiteral("month 13 is Malformed"));
        checkEqual(parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a"), QStringLiteral("2024-01-15T24:00:00"))).kind,
                   TrashInfoKind::Malformed, QStringLiteral("hour 24 is Malformed"));
        checkEqual(parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a"), QStringLiteral("2024-01-15 14:30:00"))).kind,
                   TrashInfoKind::Malformed, QStringLiteral("space separator is Malformed"));
        checkEqual(parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a"), QStringLiteral("2024-1-5T4:3:0"))).kind,
                   TrashInfoKind::Malformed, QStringLiteral("short date is Malformed"));
    }

    // Structural violations.
    {
        checkEqual(parseTrashInfoContent(QByteArray()).kind, TrashInfoKind::Malformed,
                   QStringLiteral("empty file is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("Path=/tmp/a\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("missing header is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("missing Path is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/tmp/a\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("missing DeletionDate is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/tmp/a\nDeletionDate=2024-01-15T14:30:00\nbogus line\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("line without '=' is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/tmp/a\nDeletionDate=2024-01-15T14:30:00\n\0\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("NUL byte is Malformed"));
    }

    // Path validation: relative, root, bad escapes.
    {
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=relative/a.txt\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("relative Path is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("root Path is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/tmp/%ZZ.txt\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("bad % escape is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/tmp/%2\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("short % escape is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=/tmp/%00.txt\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("%00 NUL is Malformed"));
        checkEqual(parseTrashInfoContent(QByteArrayLiteral("[Trash Info]\nPath=\nDeletionDate=2024-01-15T14:30:00\n")).kind,
                   TrashInfoKind::Malformed, QStringLiteral("empty Path is Malformed"));
    }

    // Duplicates are first-wins with diagnostics; unknown keys are ignored.
    {
        const QByteArray doc = QByteArrayLiteral("[Trash Info]\nPath=/tmp/first.txt\nPath=/tmp/second.txt\nDeletionDate=2024-01-15T14:30:00\nDeletionDate=2025-06-01T00:00:00\nX-Unknown=hello\n");
        const TrashInfoParseResult result = parseTrashInfoContent(doc);
        checkEqual(result.kind, TrashInfoKind::Valid, QStringLiteral("duplicates+unknown is Valid"));
        checkEqual(result.record.originalPath, QStringLiteral("/tmp/first.txt"),
                   QStringLiteral("duplicate Path first wins"));
        checkEqual(result.record.deletionDate.date().year(), 2024,
                   QStringLiteral("duplicate DeletionDate first wins"));
        check(!result.diagnostics.isEmpty(), QStringLiteral("duplicates+unknown has diagnostics"));
    }

    // Encode/decode helpers directly.
    {
        QString diagnostic;
        checkEqual(decodeTrashInfoPath(encodeTrashInfoPath(QStringLiteral("/a b/c%d")), &diagnostic),
                   QStringLiteral("/a b/c%d"), QStringLiteral("encode/decode round-trip"));
        check(decodeTrashInfoPath(QStringLiteral("relative"), &diagnostic).isEmpty(),
              QStringLiteral("decode relative is empty"));
        check(!diagnostic.isEmpty(), QStringLiteral("decode relative has diagnostic"));
        check(encodeTrashInfoPath(QStringLiteral("relative")).isEmpty(),
              QStringLiteral("encode relative is empty"));
        check(encodeTrashInfoPath(QString()).isEmpty(), QStringLiteral("encode empty is empty"));
    }
}

// ---------------------------------------------------------------------------
// Group 4 — .trashinfo file reading (test writes, module reads)
// ---------------------------------------------------------------------------

void testTrashInfoFileReading()
{
    // Valid file round-trip through the filesystem.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-valid: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("file-valid: layout created"));
        const QString original = QStringLiteral("/home/user/notes.txt");
        const QString infoPath = tmp.path() + QStringLiteral("/Trash/info/notes.txt.trashinfo");
        check(writeFile(infoPath, trashInfoDoc(original)), QStringLiteral("file-valid: fixture written"));
        const TrashInfoParseResult result = readTrashInfoFile(infoPath);
        checkEqual(result.kind, TrashInfoKind::Valid, QStringLiteral("file-valid is Valid"));
        checkEqual(result.record.originalPath, original, QStringLiteral("file-valid path"));
        checkEqual(result.record.infoFilePath, infoPath, QStringLiteral("file-valid info path"));
    }

    // Missing file.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-missing: temp dir valid"));
        const TrashInfoParseResult result =
            readTrashInfoFile(tmp.path() + QStringLiteral("/Trash/info/absent.trashinfo"));
        checkEqual(result.kind, TrashInfoKind::MissingFile, QStringLiteral("missing file is MissingFile"));
        check(!result.diagnostic.isEmpty(), QStringLiteral("missing file has diagnostic"));
    }

    // Directory in place of a file.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-dir: temp dir valid"));
        check(makeDir(tmp.path() + QStringLiteral("/adir")), QStringLiteral("file-dir: dir created"));
        const TrashInfoParseResult result = readTrashInfoFile(tmp.path() + QStringLiteral("/adir"));
        checkEqual(result.kind, TrashInfoKind::NotRegular, QStringLiteral("directory is NotRegular"));
    }

    // Symlinked .trashinfo is rejected (never followed).
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-symlink: temp dir valid"));
        check(writeFile(tmp.path() + QStringLiteral("/real.trashinfo"), trashInfoDoc(QStringLiteral("/tmp/a"))),
              QStringLiteral("file-symlink: real file written"));
        check(::symlink(QFile::encodeName(tmp.path() + QStringLiteral("/real.trashinfo")).constData(),
                        QFile::encodeName(tmp.path() + QStringLiteral("/link.trashinfo")).constData()) == 0,
              QStringLiteral("file-symlink: symlink created"));
        const TrashInfoParseResult result = readTrashInfoFile(tmp.path() + QStringLiteral("/link.trashinfo"));
        checkEqual(result.kind, TrashInfoKind::NotRegular, QStringLiteral("symlink is NotRegular"));
    }

    // FIFO must be rejected without hanging.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-fifo: temp dir valid"));
        const QString fifoPath = tmp.path() + QStringLiteral("/pipe.trashinfo");
        check(::mkfifo(QFile::encodeName(fifoPath).constData(), 0600) == 0,
              QStringLiteral("file-fifo: fifo created"));
        const TrashInfoParseResult result = readTrashInfoFile(fifoPath);
        checkEqual(result.kind, TrashInfoKind::NotRegular, QStringLiteral("FIFO is NotRegular (no hang)"));
    }

    // Oversized file is TooLarge.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("file-large: temp dir valid"));
        QByteArray big(kMaxTrashInfoBytes + 1, 'x');
        check(writeFile(tmp.path() + QStringLiteral("/big.trashinfo"), big),
              QStringLiteral("file-large: big file written"));
        const TrashInfoParseResult result = readTrashInfoFile(tmp.path() + QStringLiteral("/big.trashinfo"));
        checkEqual(result.kind, TrashInfoKind::TooLarge, QStringLiteral("oversized file is TooLarge"));
    }

    // Invalid paths fail closed.
    {
        checkEqual(readTrashInfoFile(QString()).kind, TrashInfoKind::InvalidPath,
                   QStringLiteral("empty path is InvalidPath"));
        checkEqual(readTrashInfoFile(QStringLiteral("relative.trashinfo")).kind, TrashInfoKind::InvalidPath,
                   QStringLiteral("relative path is InvalidPath"));
    }
}

// ---------------------------------------------------------------------------
// Group 5 — Input validation and useful failure output
// ---------------------------------------------------------------------------

void testInputValidationAndDiagnostics()
{
    const quint32 uid = currentUid();

    // No uid supplied: everything fails closed with diagnostics.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("nouid: temp dir valid"));
        check(makeTrashLayout(tmp.path()), QStringLiteral("nouid: layout created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path();
        inputs.mountPoints = {tmp.path()};
        inputs.hasUid = false;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        checkEqual(report.homeTrash.availability, TrashAvailability::InvalidInput,
                   QStringLiteral("no-uid home is InvalidInput"));
        check(!report.anyAvailable(), QStringLiteral("no-uid nothing available"));
        check(!report.diagnostics.isEmpty(), QStringLiteral("no-uid has diagnostics"));
        checkEqual(report.selectTrashForDevice(1, true), -2, QStringLiteral("no-uid selects none"));
    }

    // Relative data root and relative mount point.
    {
        TrashDetectionInputs inputs;
        inputs.dataRoot = QStringLiteral("relative/data");
        inputs.mountPoints = {QStringLiteral("relative/mnt")};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        checkEqual(report.homeTrash.availability, TrashAvailability::InvalidInput,
                   QStringLiteral("relative data root is InvalidInput"));
        checkEqual(report.mounts.size(), 1, QStringLiteral("relative mount: one candidate"));
        checkEqual(report.mounts.first().report.availability, TrashAvailability::InvalidInput,
                   QStringLiteral("relative mount is InvalidInput"));
        check(!report.diagnostics.isEmpty(), QStringLiteral("relative inputs have diagnostics"));
    }

    // Empty inputs: no mounts, missing home.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("empty: temp dir valid"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path();
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        check(report.mounts.isEmpty(), QStringLiteral("empty: no mounts"));
        checkEqual(report.homeTrash.availability, TrashAvailability::Missing,
                   QStringLiteral("empty: home Missing"));
        check(!report.anyAvailable(), QStringLiteral("empty: nothing available"));
        check(!report.diagnostics.isEmpty(), QStringLiteral("empty: has diagnostics"));
    }

    // Diagnostics are useful: they name the path and the reason.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("diag: temp dir valid"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path();
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        const QString joined = report.diagnostics.join(QLatin1Char('\n'));
        check(joined.contains(tmp.path()), QStringLiteral("diagnostics name the data root"));
        check(joined.contains(QStringLiteral("Trash")), QStringLiteral("diagnostics mention Trash"));
    }
}

// ---------------------------------------------------------------------------
// Group 6 — Cross-device selection (home first, then per-mount)
// ---------------------------------------------------------------------------

void testCrossDeviceAndSelection()
{
    const quint32 uid = currentUid();

    // Same-device: home wins over an available per-mount candidate.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("select-home: temp dir valid"));
        check(makeTrashLayout(tmp.path() + QStringLiteral("/data")),
              QStringLiteral("select-home: home layout created"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("select-home: topdir created"));
        check(makeTrashDirs(topdir + QStringLiteral("/.Trash-") + QString::number(uid)),
              QStringLiteral("select-home: per-mount layout created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        check(report.homeTrash.isAvailable(), QStringLiteral("select-home: home available"));
        check(report.mounts.first().report.isAvailable(), QStringLiteral("select-home: per-mount available"));
        check(report.mounts.first().sameDeviceAsHomeTrash, QStringLiteral("select-home: same device"));
        check(!report.mounts.first().isFallbackCandidate,
              QStringLiteral("select-home: not a fallback when home is same-device"));
        checkEqual(report.selectTrashForDevice(report.homeTrash.deviceId, true), -1,
                   QStringLiteral("select-home: home selected for home device"));
        checkEqual(report.selectTrashForDevice(999999999, true), -2,
                   QStringLiteral("select-home: unknown device selects none"));
        checkEqual(report.selectTrashForDevice(report.homeTrash.deviceId, false), -2,
                   QStringLiteral("select-home: unknown source selects none"));
    }

    // Home unavailable: per-mount candidate is selected for its device.
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("select-mount: temp dir valid"));
        const QString topdir = tmp.path() + QStringLiteral("/mnt");
        check(makeDir(topdir), QStringLiteral("select-mount: topdir created"));
        check(makeTrashDirs(topdir + QStringLiteral("/.Trash-") + QString::number(uid)),
              QStringLiteral("select-mount: per-mount layout created"));
        TrashDetectionInputs inputs;
        inputs.dataRoot = tmp.path() + QStringLiteral("/data");
        inputs.mountPoints = {topdir};
        inputs.uid = uid;
        inputs.hasUid = true;
        const TrashCapabilityReport report = detectTrashCapabilities(inputs);
        check(!report.homeTrash.isAvailable(), QStringLiteral("select-mount: home unavailable"));
        check(report.mounts.first().isFallbackCandidate,
              QStringLiteral("select-mount: is fallback when home unavailable"));
        checkEqual(report.selectTrashForDevice(report.mounts.first().mountDeviceId, true), 0,
                   QStringLiteral("select-mount: per-mount selected for mount device"));
    }

    // Real cross-device check via /dev/shm vs /tmp (skipped when the
    // sandbox exposes a single device or /dev/shm is not writable).
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), QStringLiteral("select-xdev: temp dir valid"));
        check(makeTrashLayout(tmp.path() + QStringLiteral("/data")),
              QStringLiteral("select-xdev: home layout created"));
        QTemporaryDir shm(QStringLiteral("/dev/shm/files-trash-xdev-XXXXXX"));
        if (!shm.isValid()) {
            skip(QStringLiteral("cross-device: /dev/shm not writable in this sandbox"));
        } else {
            const QString topdir = shm.path() + QStringLiteral("/mnt");
            check(makeDir(topdir), QStringLiteral("select-xdev: shm topdir created"));
            check(makeTrashDirs(topdir + QStringLiteral("/.Trash-") + QString::number(uid)),
                  QStringLiteral("select-xdev: shm per-mount layout created"));
            TrashDetectionInputs inputs;
            inputs.dataRoot = tmp.path() + QStringLiteral("/data");
            inputs.mountPoints = {topdir};
            inputs.uid = uid;
            inputs.hasUid = true;
            const TrashCapabilityReport report = detectTrashCapabilities(inputs);
            if (report.homeTrash.deviceId == report.mounts.first().mountDeviceId) {
                skip(QStringLiteral("cross-device: /dev/shm and /tmp share a device here"));
            } else {
                check(!report.mounts.first().sameDeviceAsHomeTrash,
                      QStringLiteral("select-xdev: different devices"));
                check(report.mounts.first().isFallbackCandidate,
                      QStringLiteral("select-xdev: per-mount is fallback"));
                checkEqual(report.selectTrashForDevice(report.homeTrash.deviceId, true), -1,
                           QStringLiteral("select-xdev: home device selects home"));
                checkEqual(report.selectTrashForDevice(report.mounts.first().mountDeviceId, true), 0,
                           QStringLiteral("select-xdev: mount device selects per-mount"));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Group 7 — No-write guarantee
// ---------------------------------------------------------------------------

void testNoWriteGuarantee()
{
    const quint32 uid = currentUid();

    QTemporaryDir tmp;
    check(tmp.isValid(), QStringLiteral("nowrite: temp dir valid"));
    const QString dataRoot = tmp.path() + QStringLiteral("/data");
    const QString topdir = tmp.path() + QStringLiteral("/mnt");
    check(makeDir(dataRoot), QStringLiteral("nowrite: data root created"));
    check(makeDir(topdir), QStringLiteral("nowrite: topdir created"));

    TrashDetectionInputs inputs;
    inputs.dataRoot = dataRoot;
    inputs.mountPoints = {topdir};
    inputs.uid = uid;
    inputs.hasUid = true;
    const TrashCapabilityReport report = detectTrashCapabilities(inputs);
    check(!report.anyAvailable(), QStringLiteral("nowrite: nothing available initially"));

    // Nothing was created: no Trash, no .Trash-*, no files/info, no .trashinfo.
    check(!QFileInfo::exists(dataRoot + QStringLiteral("/Trash")),
          QStringLiteral("nowrite: home Trash not created"));
    check(!QFileInfo::exists(topdir + QStringLiteral("/.Trash-") + QString::number(uid)),
          QStringLiteral("nowrite: per-mount Trash not created"));
    check(!QFileInfo::exists(topdir + QStringLiteral("/.Trash")),
          QStringLiteral("nowrite: .Trash not created"));
    check(isEmptyDir(dataRoot), QStringLiteral("nowrite: data root still empty"));
    check(isEmptyDir(topdir), QStringLiteral("nowrite: topdir still empty"));

    // Parsing also writes nothing (pure function on bytes).
    const TrashInfoParseResult parsed = parseTrashInfoContent(trashInfoDoc(QStringLiteral("/tmp/a")));
    check(parsed.isValid(), QStringLiteral("nowrite: parse still works"));
    check(isEmptyDir(dataRoot), QStringLiteral("nowrite: parse created nothing"));
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testHomeTrashLayout();
    testPerMountCandidates();
    testTrashInfoParsing();
    testTrashInfoFileReading();
    testInputValidationAndDiagnostics();
    testCrossDeviceAndSelection();
    testNoWriteGuarantee();

    if (g_failures == 0) {
        out() << "PASS: desktop-trash (7 groups, " << g_skips << " skip(s))\n";
        return 0;
    }
    out() << "FAIL: desktop-trash (" << g_failures << " failure(s), " << g_skips << " skip(s))\n";
    return 1;
}
