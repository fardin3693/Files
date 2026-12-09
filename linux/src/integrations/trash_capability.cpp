// Copyright (c) Files Community. Licensed under the MIT License.
// Module 6, slice 2 — headless freedesktop Trash capability detection.
// See trash_capability.h for the trust boundary and scope.

#include "trash_capability.h"

#include <QByteArray>

#include <cerrno>
#include <cstring>
#include <unistd.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace files::integrations {
namespace {

// ---------------------------------------------------------------------------
// Path helpers (lexical only; no filesystem access, no environment)
// ---------------------------------------------------------------------------

bool containsNul(const QString &path)
{
    return path.toUtf8().contains('\0');
}

// Lexically normalizes an absolute path: collapses repeated separators,
// removes "." components, resolves ".." without climbing above the root,
// and drops a trailing separator (except for the root itself). Returns
// empty when the input is empty, relative, or contains NUL.
QString normalizeAbsolutePath(const QString &path)
{
    if (path.isEmpty() || containsNul(path))
        return QString();
    if (!path.startsWith(QLatin1Char('/')))
        return QString();
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QStringList kept;
    for (const QString &part : parts) {
        if (part == QStringLiteral("."))
            continue;
        if (part == QStringLiteral("..")) {
            if (!kept.isEmpty())
                kept.removeLast();
            continue;
        }
        kept.append(part);
    }
    if (kept.isEmpty())
        return QStringLiteral("/");
    return QStringLiteral("/") + kept.join(QLatin1Char('/'));
}

QString joinNormalized(const QString &base, const QString &child)
{
    if (base == QStringLiteral("/"))
        return QStringLiteral("/") + child;
    return base + QLatin1Char('/') + child;
}

// ---------------------------------------------------------------------------
// POSIX check helpers (lstat + access + statvfs; never QFileInfo flags)
// ---------------------------------------------------------------------------

TrashLayoutCheck checkOnePath(const QString &path, quint32 uid, bool hasUid)
{
    TrashLayoutCheck check;
    check.path = path;
    if (path.isEmpty()) {
        check.availability = TrashAvailability::InvalidInput;
        check.diagnostic = QStringLiteral("empty path");
        return check;
    }
    struct stat st {};
    if (::lstat(path.toUtf8().constData(), &st) != 0) {
        const int error = errno;
        check.errnoValue = error;
        if (error == ENOENT) {
            check.availability = TrashAvailability::Missing;
            check.diagnostic = QStringLiteral("missing: %1").arg(path);
        } else {
            check.availability = TrashAvailability::IoError;
            check.diagnostic = QStringLiteral("lstat failed for %1: %2")
                                   .arg(path, QString::fromLocal8Bit(std::strerror(error)));
        }
        return check;
    }
    check.exists = true;
    check.ownerUid = static_cast<quint32>(st.st_uid);
    check.hasOwner = true;
    check.isSymlink = S_ISLNK(st.st_mode);
    check.isDirectory = S_ISDIR(st.st_mode);
    if (check.isSymlink) {
        check.availability = TrashAvailability::Symlink;
        check.diagnostic = QStringLiteral("symlink rejected (never followed): %1").arg(path);
        return check;
    }
    if (!check.isDirectory) {
        check.availability = TrashAvailability::NotDirectory;
        check.diagnostic = QStringLiteral("not a directory: %1").arg(path);
        return check;
    }
    if (hasUid && check.ownerUid != uid) {
        check.availability = TrashAvailability::OwnershipMismatch;
        check.diagnostic = QStringLiteral("owned by uid %1, expected uid %2: %3")
                               .arg(check.ownerUid)
                               .arg(uid)
                               .arg(path);
        return check;
    }
    if (::access(path.toUtf8().constData(), W_OK | X_OK) != 0) {
        const int error = errno;
        check.errnoValue = error;
        check.availability = TrashAvailability::Unwritable;
        check.diagnostic = QStringLiteral("not writable/executable for this process (%2): %1")
                               .arg(path, QString::fromLocal8Bit(std::strerror(error)));
        return check;
    }
    check.writable = true;
    check.availability = TrashAvailability::Available;
    check.diagnostic = QStringLiteral("available: %1").arg(path);
    return check;
}

// Nearest existing ancestor of `path` (including `path` itself), via
// lstat existence. Returns empty when nothing exists (cannot happen for
// absolute paths, since "/" always exists, but handled fail-closed).
QString nearestExistingAncestor(const QString &path)
{
    QString current = path;
    for (;;) {
        struct stat st {};
        if (::lstat(current.toUtf8().constData(), &st) == 0)
            return current;
        if (current == QStringLiteral("/"))
            return QString();
        const int slash = current.lastIndexOf(QLatin1Char('/'));
        if (slash <= 0)
            return QStringLiteral("/");
        current = current.left(slash);
        if (current.isEmpty())
            current = QStringLiteral("/");
    }
}

bool deviceForPath(const QString &path, quint64 *deviceOut)
{
    const QString ancestor = nearestExistingAncestor(path);
    if (ancestor.isEmpty())
        return false;
    struct stat st {};
    if (::lstat(ancestor.toUtf8().constData(), &st) != 0)
        return false;
    if (deviceOut)
        *deviceOut = static_cast<quint64>(st.st_dev);
    return true;
}

struct CapacityProbe {
    bool ok = false;
    bool readOnly = false;
    quint64 availableBytes = 0;
    quint64 totalBytes = 0;
    int errnoValue = 0;
    QString diagnostic;
};

CapacityProbe probeCapacity(const QString &path)
{
    CapacityProbe probe;
    const QString ancestor = nearestExistingAncestor(path);
    if (ancestor.isEmpty()) {
        probe.diagnostic = QStringLiteral("no existing ancestor for %1").arg(path);
        return probe;
    }
    struct statvfs info {};
    if (::statvfs(ancestor.toUtf8().constData(), &info) != 0) {
        const int error = errno;
        probe.errnoValue = error;
        probe.diagnostic = QStringLiteral("statvfs failed for %1: %2")
                               .arg(ancestor, QString::fromLocal8Bit(std::strerror(error)));
        return probe;
    }
    probe.ok = true;
    const quint64 fragment = info.f_frsize != 0 ? info.f_frsize : info.f_bsize;
    probe.totalBytes = static_cast<quint64>(info.f_blocks) * fragment;
    probe.availableBytes = static_cast<quint64>(info.f_bavail) * fragment;
    probe.readOnly = (info.f_flag & ST_RDONLY) != 0;
    if (probe.readOnly)
        probe.diagnostic = QStringLiteral("read-only filesystem: %1").arg(ancestor);
    else if (probe.availableBytes == 0)
        probe.diagnostic = QStringLiteral("volume full (0 available bytes): %1").arg(ancestor);
    return probe;
}

// ---------------------------------------------------------------------------
// UTF-8 validation (strict; rejects overlong forms, surrogates, >U+10FFFF)
// ---------------------------------------------------------------------------

bool isValidUtf8(const QByteArray &bytes)
{
    qsizetype i = 0;
    const qsizetype n = bytes.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        quint32 codePoint = 0;
        int extra = 0;
        if ((c & 0xE0) == 0xC0) {
            codePoint = c & 0x1F;
            extra = 1;
            if (codePoint < 2) // overlong 2-byte form
                return false;
        } else if ((c & 0xF0) == 0xE0) {
            codePoint = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            codePoint = c & 0x07;
            extra = 3;
            if (codePoint > 4) // > U+10FFFF
                return false;
        } else {
            return false;
        }
        if (i + extra >= n)
            return false;
        for (int k = 1; k <= extra; ++k) {
            const unsigned char cc = static_cast<unsigned char>(bytes[i + k]);
            if ((cc & 0xC0) != 0x80)
                return false;
            codePoint = (codePoint << 6) | (cc & 0x3F);
        }
        if (extra == 2 && codePoint < 0x800)
            return false; // overlong 3-byte form
        if (extra == 3 && codePoint < 0x10000)
            return false; // overlong 4-byte form
        if (codePoint >= 0xD800 && codePoint <= 0xDFFF)
            return false; // surrogate
        i += extra + 1;
    }
    return true;
}

bool isHexDigit(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hexValue(unsigned char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

bool isUnreservedPathByte(unsigned char c)
{
    if (c >= 'A' && c <= 'Z')
        return true;
    if (c >= 'a' && c <= 'z')
        return true;
    if (c >= '0' && c <= '9')
        return true;
    return c == '-' || c == '_' || c == '.' || c == '~' || c == '/';
}

bool isLeapYear(int year)
{
    return (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
}

int daysInMonth(int year, int month)
{
    static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12)
        return 0;
    if (month == 2 && isLeapYear(year))
        return 29;
    return kDays[month - 1];
}

// Validates YYYY-MM-DDTHH:MM:SS as a real local calendar time.
bool parseDeletionDate(const QString &value, QDateTime *out)
{
    if (value.size() != 19)
        return false;
    const QByteArray bytes = value.toUtf8();
    if (bytes.size() != 19)
        return false;
    // Positions: 0-3 year, 4 '-', 5-6 month, 7 '-', 8-9 day, 10 'T',
    // 11-12 hour, 13 ':', 14-15 minute, 16 ':', 17-18 second.
    if (bytes[4] != '-' || bytes[7] != '-' || bytes[10] != 'T' || bytes[13] != ':' || bytes[16] != ':')
        return false;
    const int digitPositions[] = {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18};
    for (int pos : digitPositions) {
        const unsigned char c = static_cast<unsigned char>(bytes[pos]);
        if (c < '0' || c > '9')
            return false;
    }
    auto twoDigits = [&bytes](int pos) {
        return (bytes[pos] - '0') * 10 + (bytes[pos + 1] - '0');
    };
    const int year = (bytes[0] - '0') * 1000 + (bytes[1] - '0') * 100 + (bytes[2] - '0') * 10 + (bytes[3] - '0');
    const int month = twoDigits(5);
    const int day = twoDigits(8);
    const int hour = twoDigits(11);
    const int minute = twoDigits(14);
    const int second = twoDigits(17);
    if (month < 1 || month > 12)
        return false;
    if (day < 1 || day > daysInMonth(year, month))
        return false;
    if (hour > 23 || minute > 59 || second > 59)
        return false;
    const QDate date(year, month, day);
    const QTime time(hour, minute, second);
    if (!date.isValid() || !time.isValid())
        return false;
    if (out)
        *out = QDateTime(date, time, Qt::LocalTime);
    return true;
}

QByteArray stripAsciiSpaces(const QByteArray &value)
{
    qsizetype begin = 0;
    qsizetype end = value.size();
    while (begin < end && (value[begin] == ' ' || value[begin] == '\t'))
        ++begin;
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t'))
        --end;
    return value.mid(begin, end - begin);
}

} // namespace

// ---------------------------------------------------------------------------
// Trash directory layout
// ---------------------------------------------------------------------------

TrashDirectoryReport checkTrashDirectory(const QString &trashDir, quint32 uid)
{
    TrashDirectoryReport report;
    const QString normalized = normalizeAbsolutePath(trashDir);
    if (normalized.isEmpty()) {
        report.availability = TrashAvailability::InvalidInput;
        report.diagnostics.append(
            QStringLiteral("invalid Trash directory (empty, relative, or contains NUL): '%1'")
                .arg(trashDir));
        return report;
    }
    report.trashDir = normalized;
    report.filesDir = joinNormalized(normalized, QStringLiteral("files"));
    report.infoDir = joinNormalized(normalized, QStringLiteral("info"));

    report.trashRootCheck = checkOnePath(normalized, uid, true);
    report.filesCheck = checkOnePath(report.filesDir, uid, true);
    report.infoCheck = checkOnePath(report.infoDir, uid, true);

    // Base availability: first non-Available check in spec order
    // (Trash root, then files/, then info/).
    TrashAvailability base = TrashAvailability::Available;
    if (!report.trashRootCheck.available())
        base = report.trashRootCheck.availability;
    else if (!report.filesCheck.available())
        base = report.filesCheck.availability;
    else if (!report.infoCheck.available())
        base = report.infoCheck.availability;

    // Capacity: read-only and full volumes are more specific than a
    // generic access() failure, so they upgrade Available/Unwritable.
    const CapacityProbe capacity = probeCapacity(normalized);
    report.hasCapacity = capacity.ok;
    report.readOnly = capacity.ok && capacity.readOnly;
    if (capacity.ok) {
        report.availableBytes = capacity.availableBytes;
        report.totalBytes = capacity.totalBytes;
    }
    TrashAvailability overall = base;
    if (capacity.ok && capacity.readOnly
        && (base == TrashAvailability::Available || base == TrashAvailability::Unwritable)) {
        overall = TrashAvailability::ReadOnlyFilesystem;
    } else if (capacity.ok && capacity.availableBytes == 0
               && (base == TrashAvailability::Available || base == TrashAvailability::Unwritable)) {
        overall = TrashAvailability::VolumeFull;
    }
    report.availability = overall;

    quint64 device = 0;
    report.hasDeviceId = deviceForPath(normalized, &device);
    if (report.hasDeviceId)
        report.deviceId = device;

    for (const TrashLayoutCheck *check : {&report.trashRootCheck, &report.filesCheck, &report.infoCheck}) {
        if (!check->available())
            report.diagnostics.append(check->diagnostic);
    }
    if (capacity.ok && (capacity.readOnly || capacity.availableBytes == 0))
        report.diagnostics.append(capacity.diagnostic);
    else if (!capacity.ok && !capacity.diagnostic.isEmpty())
        report.diagnostics.append(capacity.diagnostic);
    if (!report.hasDeviceId)
        report.diagnostics.append(QStringLiteral("cannot determine device for %1").arg(normalized));
    if (overall == TrashAvailability::Available)
        report.diagnostics.append(QStringLiteral("Trash available: %1").arg(normalized));
    return report;
}

// ---------------------------------------------------------------------------
// Detection (home first, then per-mount)
// ---------------------------------------------------------------------------

TrashCapabilityReport detectTrashCapabilities(const TrashDetectionInputs &inputs)
{
    TrashCapabilityReport report;
    if (!inputs.hasUid) {
        report.diagnostics.append(QStringLiteral("no uid supplied; all Trash checks fail closed"));
        report.homeTrash.availability = TrashAvailability::InvalidInput;
        report.homeTrash.diagnostics.append(QStringLiteral("no uid supplied"));
        for (const QString &mountPoint : inputs.mountPoints) {
            TrashMountCandidate candidate;
            candidate.mountPoint = mountPoint;
            candidate.report.availability = TrashAvailability::InvalidInput;
            candidate.report.diagnostics.append(QStringLiteral("no uid supplied"));
            candidate.diagnostics.append(QStringLiteral("no uid supplied for mount '%1'").arg(mountPoint));
            report.mounts.append(candidate);
        }
        return report;
    }

    const QString uidString = QString::number(inputs.uid);

    // Home Trash: <dataRoot>/Trash.
    const QString dataRoot = normalizeAbsolutePath(inputs.dataRoot);
    if (dataRoot.isEmpty()) {
        report.homeTrash.availability = TrashAvailability::InvalidInput;
        report.homeTrash.diagnostics.append(
            QStringLiteral("invalid data root (empty, relative, or contains NUL): '%1'")
                .arg(inputs.dataRoot));
        report.diagnostics.append(QStringLiteral("home Trash unavailable: invalid data root '%1'")
                                      .arg(inputs.dataRoot));
    } else {
        report.homeTrash = checkTrashDirectory(joinNormalized(dataRoot, QStringLiteral("Trash")), inputs.uid);
        if (report.homeTrash.isAvailable()) {
            report.diagnostics.append(QStringLiteral("home Trash available: %1").arg(report.homeTrash.trashDir));
        } else {
            report.diagnostics.append(QStringLiteral("home Trash unavailable (%1): %2")
                                          .arg(int(report.homeTrash.availability))
                                          .arg(report.homeTrash.trashDir));
        }
        report.diagnostics += report.homeTrash.diagnostics;
    }

    // Per-mount candidates, in caller order.
    for (const QString &rawMountPoint : inputs.mountPoints) {
        TrashMountCandidate candidate;
        const QString mountPoint = normalizeAbsolutePath(rawMountPoint);
        if (mountPoint.isEmpty()) {
            candidate.mountPoint = rawMountPoint;
            candidate.report.availability = TrashAvailability::InvalidInput;
            candidate.report.diagnostics.append(
                QStringLiteral("invalid mount point (empty, relative, or contains NUL): '%1'")
                    .arg(rawMountPoint));
            candidate.diagnostics.append(
                QStringLiteral("mount '%1' skipped: invalid mount point").arg(rawMountPoint));
            report.mounts.append(candidate);
            report.diagnostics.append(candidate.diagnostics.first());
            continue;
        }
        candidate.mountPoint = mountPoint;

        // Mount point itself must be an existing, non-symlink directory.
        const TrashLayoutCheck mountCheck = checkOnePath(mountPoint, inputs.uid, false);
        quint64 mountDevice = 0;
        candidate.hasMountDeviceId = deviceForPath(mountPoint, &mountDevice);
        if (candidate.hasMountDeviceId)
            candidate.mountDeviceId = mountDevice;
        if (!mountCheck.available()) {
            // Still resolve the Trash directory lexically for diagnostics,
            // but the candidate cannot be available.
            candidate.trashDir = joinNormalized(mountPoint, QStringLiteral(".Trash-%1").arg(uidString));
            candidate.report = checkTrashDirectory(candidate.trashDir, inputs.uid);
            candidate.diagnostics.append(
                QStringLiteral("mount '%1' unusable: %2").arg(mountPoint, mountCheck.diagnostic));
            report.mounts.append(candidate);
            report.diagnostics.append(candidate.diagnostics.first());
            continue;
        }

        // $topdir/.Trash ownership/sticky rule (trashspec-1.0).
        candidate.dotTrashPath = joinNormalized(mountPoint, QStringLiteral(".Trash"));
        struct stat dotTrashStat {};
        const bool dotTrashLstatOk = (::lstat(candidate.dotTrashPath.toUtf8().constData(), &dotTrashStat) == 0);
        if (!dotTrashLstatOk) {
            candidate.dotTrashExists = false;
            candidate.dotTrashUsable = false;
            candidate.kind = TrashMountCandidate::Kind::PerUserTopdir;
            candidate.trashDir = joinNormalized(mountPoint, QStringLiteral(".Trash-%1").arg(uidString));
        } else {
            candidate.dotTrashExists = true;
            candidate.dotTrashIsSymlink = S_ISLNK(dotTrashStat.st_mode);
            candidate.dotTrashIsDirectory = S_ISDIR(dotTrashStat.st_mode);
            candidate.dotTrashSticky = (dotTrashStat.st_mode & S_ISVTX) != 0;
            candidate.dotTrashOwnedByUser =
                (static_cast<quint32>(dotTrashStat.st_uid) == inputs.uid);
            candidate.dotTrashUsable = candidate.dotTrashIsDirectory && !candidate.dotTrashIsSymlink
                                       && candidate.dotTrashSticky && candidate.dotTrashOwnedByUser;
            if (candidate.dotTrashUsable) {
                candidate.kind = TrashMountCandidate::Kind::PerUserSubdir;
                candidate.trashDir = joinNormalized(
                    joinNormalized(mountPoint, QStringLiteral(".Trash")), uidString);
            } else {
                candidate.kind = TrashMountCandidate::Kind::PerUserTopdir;
                candidate.trashDir = joinNormalized(mountPoint, QStringLiteral(".Trash-%1").arg(uidString));
                QString reason;
                if (candidate.dotTrashIsSymlink)
                    reason = QStringLiteral("is a symlink");
                else if (!candidate.dotTrashIsDirectory)
                    reason = QStringLiteral("is not a directory");
                else if (!candidate.dotTrashSticky)
                    reason = QStringLiteral("missing sticky bit");
                else if (!candidate.dotTrashOwnedByUser)
                    reason = QStringLiteral("owned by another user");
                else
                    reason = QStringLiteral("unusable");
                candidate.diagnostics.append(
                    QStringLiteral("$topdir/.Trash %1; ignored, using .Trash-%2 instead")
                        .arg(reason, uidString));
            }
        }

        candidate.report = checkTrashDirectory(candidate.trashDir, inputs.uid);

        // Same-device comparison against the home Trash.
        if (candidate.hasMountDeviceId && report.homeTrash.hasDeviceId) {
            candidate.sameDeviceAsHomeTrash =
                (candidate.mountDeviceId == report.homeTrash.deviceId);
        } else {
            candidate.sameDeviceAsHomeTrash = false;
        }
        candidate.isFallbackCandidate = !candidate.sameDeviceAsHomeTrash || !report.homeTrash.isAvailable();

        if (candidate.report.isAvailable()) {
            candidate.diagnostics.append(QStringLiteral("per-mount Trash available: %1 (mount %2)")
                                             .arg(candidate.trashDir, mountPoint));
        } else {
            candidate.diagnostics.append(QStringLiteral("per-mount Trash unavailable (%1): %2 (mount %3)")
                                             .arg(int(candidate.report.availability))
                                             .arg(candidate.trashDir, mountPoint));
        }
        report.mounts.append(candidate);
        report.diagnostics += candidate.diagnostics;
    }

    if (!report.anyAvailable())
        report.diagnostics.append(QStringLiteral("no Trash is available for any injected root"));
    return report;
}

bool TrashCapabilityReport::anyAvailable() const
{
    if (homeTrash.isAvailable())
        return true;
    for (const TrashMountCandidate &candidate : mounts) {
        if (candidate.report.isAvailable())
            return true;
    }
    return false;
}

int TrashCapabilityReport::selectTrashForDevice(quint64 sourceDevice, bool hasSourceDevice) const
{
    if (!hasSourceDevice)
        return -2;
    // Spec order: home Trash first when it is on the same device.
    if (homeTrash.isAvailable() && homeTrash.hasDeviceId && homeTrash.deviceId == sourceDevice)
        return -1;
    for (int i = 0; i < mounts.size(); ++i) {
        const TrashMountCandidate &candidate = mounts[i];
        if (candidate.report.isAvailable() && candidate.hasMountDeviceId
            && candidate.mountDeviceId == sourceDevice)
            return i;
    }
    return -2;
}

// ---------------------------------------------------------------------------
// .trashinfo contract
// ---------------------------------------------------------------------------

QString encodeTrashInfoPath(const QString &absolutePath)
{
    if (absolutePath.isEmpty() || containsNul(absolutePath))
        return QString();
    if (!absolutePath.startsWith(QLatin1Char('/')))
        return QString();
    const QByteArray bytes = absolutePath.toUtf8();
    QByteArray out;
    out.reserve(bytes.size());
    for (const char c : bytes) {
        const unsigned char byteValue = static_cast<unsigned char>(c);
        if (isUnreservedPathByte(byteValue)) {
            out.append(c);
        } else {
            static const char kHex[] = "0123456789ABCDEF";
            out.append('%');
            out.append(kHex[(byteValue >> 4) & 0xF]);
            out.append(kHex[byteValue & 0xF]);
        }
    }
    return QString::fromLatin1(out);
}

QString decodeTrashInfoPath(const QString &encoded, QString *diagnostic)
{
    auto fail = [&diagnostic](const QString &reason) {
        if (diagnostic)
            *diagnostic = reason;
        return QString();
    };
    if (encoded.isEmpty())
        return fail(QStringLiteral("empty Path= value"));
    const QByteArray bytes = encoded.toUtf8();
    if (bytes.size() > kMaxTrashInfoEncodedBytes)
        return fail(QStringLiteral("encoded Path= exceeds %1 bytes").arg(kMaxTrashInfoEncodedBytes));
    QByteArray decoded;
    decoded.reserve(bytes.size());
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        if (c == '%') {
            if (i + 2 >= bytes.size()
                || !isHexDigit(static_cast<unsigned char>(bytes[i + 1]))
                || !isHexDigit(static_cast<unsigned char>(bytes[i + 2]))) {
                return fail(QStringLiteral("invalid %% escape at offset %1").arg(i));
            }
            const int value = hexValue(static_cast<unsigned char>(bytes[i + 1])) * 16
                              + hexValue(static_cast<unsigned char>(bytes[i + 2]));
            if (value == 0)
                return fail(QStringLiteral("NUL byte in decoded Path="));
            decoded.append(static_cast<char>(value));
            i += 2;
            continue;
        }
        if (c == 0)
            return fail(QStringLiteral("NUL byte in Path="));
        decoded.append(static_cast<char>(c));
    }
    if (!isValidUtf8(decoded))
        return fail(QStringLiteral("decoded Path= is not valid UTF-8"));
    if (decoded.size() > kMaxTrashInfoPathBytes)
        return fail(QStringLiteral("decoded Path= exceeds %1 bytes").arg(kMaxTrashInfoPathBytes));
    const QString path = QString::fromUtf8(decoded);
    if (path.isEmpty() || !path.startsWith(QLatin1Char('/')))
        return fail(QStringLiteral("decoded Path= is not absolute: '%1'").arg(path));
    if (path == QStringLiteral("/"))
        return fail(QStringLiteral("decoded Path= is the filesystem root"));
    if (diagnostic)
        diagnostic->clear();
    return path;
}

TrashInfoParseResult parseTrashInfoContent(const QByteArray &content)
{
    TrashInfoParseResult result;
    auto malformed = [&result](const QString &reason) {
        result.kind = TrashInfoKind::Malformed;
        result.diagnostic = reason;
        return result;
    };

    if (content.isEmpty())
        return malformed(QStringLiteral("empty .trashinfo file"));
    if (content.size() > kMaxTrashInfoBytes)
        return malformed(QStringLiteral(".trashinfo exceeds %1 bytes").arg(kMaxTrashInfoBytes));
    if (content.contains('\0'))
        return malformed(QStringLiteral("NUL byte in .trashinfo file"));
    if (!isValidUtf8(content))
        return malformed(QStringLiteral(".trashinfo is not valid UTF-8"));

    QByteArray text = content;
    if (text.startsWith("\xEF\xBB\xBF"))
        text.remove(0, 3);
    QList<QByteArray> lines = text.split('\n');
    if (lines.size() > kMaxTrashInfoLines)
        return malformed(QStringLiteral(".trashinfo has more than %1 lines").arg(kMaxTrashInfoLines));
    for (QByteArray &line : lines) {
        if (line.endsWith('\r'))
            line.chop(1);
    }

    // First non-empty line must be the [Trash Info] header.
    qsizetype index = 0;
    while (index < lines.size() && stripAsciiSpaces(lines[index]).isEmpty())
        ++index;
    if (index >= lines.size() || stripAsciiSpaces(lines[index]) != QByteArrayLiteral("[Trash Info]"))
        return malformed(QStringLiteral("missing [Trash Info] header"));
    ++index;

    bool havePath = false;
    bool haveDate = false;
    QByteArray rawPath;
    QByteArray rawDate;
    for (; index < lines.size(); ++index) {
        const QByteArray line = stripAsciiSpaces(lines[index]);
        if (line.isEmpty())
            continue;
        const int equals = line.indexOf('=');
        if (equals < 0)
            return malformed(QStringLiteral("malformed line (no '='): '%1'")
                                 .arg(QString::fromUtf8(line)));
        const QByteArray key = stripAsciiSpaces(line.left(equals));
        const QByteArray value = stripAsciiSpaces(line.mid(equals + 1));
        if (key == QByteArrayLiteral("Path")) {
            if (havePath) {
                result.diagnostics.append(QStringLiteral("duplicate Path= ignored (first wins)"));
                continue;
            }
            havePath = true;
            rawPath = value;
        } else if (key == QByteArrayLiteral("DeletionDate")) {
            if (haveDate) {
                result.diagnostics.append(QStringLiteral("duplicate DeletionDate= ignored (first wins)"));
                continue;
            }
            haveDate = true;
            rawDate = value;
        } else {
            result.diagnostics.append(
                QStringLiteral("unknown key '%1' ignored").arg(QString::fromUtf8(key)));
        }
    }
    if (!havePath)
        return malformed(QStringLiteral("missing Path= entry"));
    if (!haveDate)
        return malformed(QStringLiteral("missing DeletionDate= entry"));

    QString pathDiagnostic;
    const QString decoded = decodeTrashInfoPath(QString::fromUtf8(rawPath), &pathDiagnostic);
    if (decoded.isEmpty())
        return malformed(pathDiagnostic);

    QDateTime deletionDate;
    if (!parseDeletionDate(QString::fromUtf8(rawDate), &deletionDate))
        return malformed(QStringLiteral("invalid DeletionDate= (expected YYYY-MM-DDTHH:MM:SS): '%1'")
                             .arg(QString::fromUtf8(rawDate)));

    result.kind = TrashInfoKind::Valid;
    result.record.originalPath = decoded;
    result.record.encodedPath = QString::fromUtf8(rawPath);
    result.record.deletionDate = deletionDate;
    result.diagnostic.clear();
    return result;
}

TrashInfoParseResult readTrashInfoFile(const QString &infoFilePath)
{
    TrashInfoParseResult result;
    result.record.infoFilePath = infoFilePath;
    const QString normalized = normalizeAbsolutePath(infoFilePath);
    if (normalized.isEmpty()) {
        result.kind = TrashInfoKind::InvalidPath;
        result.diagnostic = QStringLiteral("invalid .trashinfo path (empty, relative, or contains NUL): '%1'")
                                .arg(infoFilePath);
        return result;
    }
    result.record.infoFilePath = normalized;
    const QByteArray pathBytes = normalized.toUtf8();

    const int fd = ::open(pathBytes.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) {
        const int error = errno;
        if (error == ENOENT) {
            result.kind = TrashInfoKind::MissingFile;
            result.diagnostic = QStringLiteral("missing .trashinfo file: %1").arg(normalized);
        } else if (error == ELOOP) {
            // O_NOFOLLOW refused a symlink: report it as a non-regular
            // entry rather than a generic I/O failure.
            result.kind = TrashInfoKind::NotRegular;
            result.diagnostic =
                QStringLiteral(".trashinfo is a symbolic link (not followed): %1").arg(normalized);
        } else {
            result.kind = TrashInfoKind::IoError;
            result.diagnostic = QStringLiteral("open failed for %1: %2")
                                    .arg(normalized, QString::fromLocal8Bit(std::strerror(error)));
        }
        return result;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        const int error = errno;
        ::close(fd);
        result.kind = TrashInfoKind::IoError;
        result.diagnostic = QStringLiteral("fstat failed for %1: %2")
                                .arg(normalized, QString::fromLocal8Bit(std::strerror(error)));
        return result;
    }
    if (!S_ISREG(st.st_mode)) {
        ::close(fd);
        result.kind = TrashInfoKind::NotRegular;
        result.diagnostic = QStringLiteral("not a regular file: %1").arg(normalized);
        return result;
    }
    if (st.st_size > kMaxTrashInfoBytes) {
        ::close(fd);
        result.kind = TrashInfoKind::TooLarge;
        result.diagnostic = QStringLiteral(".trashinfo exceeds %1 bytes: %2 (%3 bytes)")
                                .arg(kMaxTrashInfoBytes)
                                .arg(normalized)
                                .arg(static_cast<qint64>(st.st_size));
        return result;
    }
    QByteArray content;
    char buffer[8192];
    qint64 total = 0;
    for (;;) {
        const ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            const int error = errno;
            ::close(fd);
            result.kind = TrashInfoKind::IoError;
            result.diagnostic = QStringLiteral("read failed for %1: %2")
                                    .arg(normalized, QString::fromLocal8Bit(std::strerror(error)));
            return result;
        }
        if (n == 0)
            break;
        total += n;
        if (total > kMaxTrashInfoBytes) {
            ::close(fd);
            result.kind = TrashInfoKind::TooLarge;
            result.diagnostic = QStringLiteral(".trashinfo exceeds %1 bytes: %2")
                                    .arg(kMaxTrashInfoBytes)
                                    .arg(normalized);
            return result;
        }
        content.append(buffer, int(n));
    }
    ::close(fd);
    TrashInfoParseResult parsed = parseTrashInfoContent(content);
    parsed.record.infoFilePath = normalized;
    return parsed;
}

} // namespace files::integrations
