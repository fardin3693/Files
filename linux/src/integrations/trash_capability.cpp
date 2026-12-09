// Copyright (c) Files Community. Licensed under the MIT License.
#include "trash_capability.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace files::integrations {
namespace {
struct Fd {
    int value = -1;
    explicit Fd(int fd = -1) : value(fd) {}
    ~Fd() { if (value >= 0) ::close(value); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    Fd(Fd &&other) noexcept : value(other.value) { other.value = -1; }
    Fd &operator=(Fd &&other) noexcept { if (value >= 0) ::close(value); value = other.value; other.value = -1; return *this; }
};
void issue(QVector<TrashDiagnostic> &out, TrashIssue kind, const QString &path,
           const QString &detail, int error = 0)
{ out.push_back({kind, path, detail, error}); }
bool cleanAbsolute(const QString &s)
{
    if (s.isEmpty() || !s.startsWith('/') || s.contains(QChar(0)) || s.size() > 4096)
        return false;
    return QDir::cleanPath(s) == s && !s.contains(QStringLiteral("//"));
}
bool beneath(const QString &path, const QString &root)
{ return path != root && (root == QStringLiteral("/") ? path.startsWith('/') : path.startsWith(root + '/')); }
TrashIssue errorKind(int e)
{
    if (e == ENOENT) return TrashIssue::Missing;
    if (e == EACCES || e == EPERM) return TrashIssue::PermissionDenied;
    if (e == ELOOP) return TrashIssue::Symlink;
    if (e == ENOTDIR) return TrashIssue::NotDirectory;
    return TrashIssue::Io;
}
Fd openChild(int parent, const QByteArray &name, const QString &path, QVector<TrashDiagnostic> &d)
{
    struct stat st {};
    if (::fstatat(parent, name.constData(), &st, AT_SYMLINK_NOFOLLOW) < 0) {
        int e = errno; issue(d, errorKind(e), path, QString::fromLocal8Bit(strerror(e)), e); return Fd();
    }
    if (S_ISLNK(st.st_mode)) { issue(d, TrashIssue::Symlink, path, QStringLiteral("symbolic link rejected")); return Fd(); }
    if (!S_ISDIR(st.st_mode)) { issue(d, TrashIssue::NotDirectory, path, QStringLiteral("not a directory")); return Fd(); }
    int fd = ::openat(parent, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) { int e = errno; issue(d, errorKind(e), path, QString::fromLocal8Bit(strerror(e)), e); }
    return Fd(fd);
}
Fd openRoot(const QString &path, QVector<TrashDiagnostic> &d)
{
    if (!cleanAbsolute(path)) { issue(d, TrashIssue::InvalidInput, path, QStringLiteral("root must be a clean absolute path")); return Fd(); }
    Fd fd(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.value < 0) { int e = errno; issue(d, errorKind(e), path, QString::fromLocal8Bit(strerror(e)), e); return fd; }
    QString current;
    for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
        current += '/' + part;
        fd = openChild(fd.value, QFile::encodeName(part), current, d);
        if (fd.value < 0) return fd;
    }
    return fd;
}
bool accessDir(int fd, const QString &path, QVector<TrashDiagnostic> &d)
{
    if (::faccessat(fd, ".", R_OK | W_OK | X_OK, AT_EACCESS) == 0) return true;
    int e = errno; issue(d, errorKind(e), path, QString::fromLocal8Bit(strerror(e)), e); return false;
}
bool ownerDir(int fd, quint32 uid, const QString &path, QVector<TrashDiagnostic> &d)
{
    struct stat st {};
    if (::fstat(fd, &st) != 0) { int e = errno; issue(d, errorKind(e), path, QString::fromLocal8Bit(strerror(e)), e); return false; }
    if (st.st_uid != uid) { issue(d, TrashIssue::WrongOwner, path, QStringLiteral("directory is not owned by the supplied uid")); return false; }
    if (st.st_mode & (S_IWGRP | S_IWOTH)) { issue(d, TrashIssue::UnsafePermissions, path, QStringLiteral("directory is group or world writable")); return false; }
    return accessDir(fd, path, d);
}
TrashLocation inspectLocation(int parent, const QString &parentPath, const QString &name, quint32 uid)
{
    TrashLocation r; r.path = parentPath + (parentPath == "/" ? "" : "/") + name;
    Fd root = openChild(parent, QFile::encodeName(name), r.path, r.diagnostics);
    if (root.value < 0) {
        if (!r.diagnostics.isEmpty() && r.diagnostics.last().issue == TrashIssue::Missing) {
            r.state = TrashState::Missing;
            r.creationCandidate = accessDir(parent, parentPath, r.diagnostics);
        }
        return r;
    }
    bool ok = ownerDir(root.value, uid, r.path, r.diagnostics);
    for (const char *child : {"files", "info"}) {
        const QString p = r.path + '/' + QLatin1String(child);
        Fd sub = openChild(root.value, QByteArray(child), p, r.diagnostics);
        if (sub.value < 0) { ok = false; continue; }
        if (!ownerDir(sub.value, uid, p, r.diagnostics)) ok = false;
    }
    r.state = ok ? TrashState::Available : TrashState::Unavailable;
    return r;
}
TrashLocation homeLocation(const QString &data, quint32 uid)
{
    TrashLocation r; r.path = data + QStringLiteral("/Trash");
    Fd fd = openRoot(data, r.diagnostics);
    if (fd.value >= 0) return inspectLocation(fd.value, data, QStringLiteral("Trash"), uid);
    return r;
}
void storageNotes(QVector<TrashDiagnostic> &d, const StorageFacts &s, const QString &path)
{
    if (s.readOnly == Knowledge::Yes) issue(d, TrashIssue::ReadOnly, path, QStringLiteral("storage reported read-only"));
    if (s.full == Knowledge::Yes) issue(d, TrashIssue::Full, path, QStringLiteral("storage reported full; space or inodes may prevent trashing"));
    if (s.fsckCapable == Knowledge::No) issue(d, TrashIssue::FsckUnavailable, path, QStringLiteral("fsck-capable storage reported unavailable; not a Trash spec prerequisite"));
    if (s.readOnly == Knowledge::Unknown || s.full == Knowledge::Unknown || s.fsckCapable == Knowledge::Unknown)
        issue(d, TrashIssue::StorageUnknown, path, QStringLiteral("storage facts incomplete; no mount or fsck probing performed"));
}
int hex(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }
}

TrashReport inspectTrash(const TrashRequest &request)
{
    TrashReport report;
    report.home = homeLocation(request.dataRoot, request.uid);
    for (const TrashItem &item : request.items) {
        TrashItemReport r; r.path = item.path; r.home = report.home;
        if (!cleanAbsolute(item.path) || !cleanAbsolute(item.topDirectory) || !beneath(item.path, item.topDirectory)) {
            issue(r.diagnostics, TrashIssue::InvalidInput, item.path, QStringLiteral("item must be a clean absolute descendant of its injected top directory"));
            report.items.push_back(r); continue;
        }
        storageNotes(r.diagnostics, item.sourceStorage, item.topDirectory);
        storageNotes(r.diagnostics, item.homeStorage, request.dataRoot);
        if (item.sameDeviceAsHome == Knowledge::No)
            issue(r.diagnostics, TrashIssue::CrossDevice, item.path, QStringLiteral("home Trash requires a cross-device move or copy; fallback is not performed"));
        else if (item.sameDeviceAsHome == Knowledge::Unknown)
            issue(r.diagnostics, TrashIssue::StorageUnknown, item.path, QStringLiteral("home device relationship unknown"));
        if (item.sameDeviceAsHome != Knowledge::Yes) {
            QVector<TrashDiagnostic> topErrors;
            Fd top = openRoot(item.topDirectory, topErrors);
            if (top.value < 0) { r.shared.diagnostics = topErrors; r.privateRoot.diagnostics = topErrors; }
            else {
                const QString sharedPath = item.topDirectory + (item.topDirectory == "/" ? "" : "/") + QStringLiteral(".Trash");
                r.shared.path = sharedPath + "/" + QString::number(request.uid);
                Fd shared = openChild(top.value, QByteArrayLiteral(".Trash"), sharedPath, r.shared.diagnostics);
                if (shared.value >= 0) {
                    struct stat st {};
                    if (::fstat(shared.value, &st) != 0) { int e = errno; issue(r.shared.diagnostics, errorKind(e), sharedPath, QString::fromLocal8Bit(strerror(e)), e); }
                    else if (!(st.st_mode & S_ISVTX)) issue(r.shared.diagnostics, TrashIssue::MissingStickyBit, sharedPath, QStringLiteral("shared .Trash must have sticky bit"));
                    else r.shared = inspectLocation(shared.value, sharedPath, QString::number(request.uid), request.uid);
                } else if (!r.shared.diagnostics.isEmpty() && r.shared.diagnostics.last().issue == TrashIssue::Missing) r.shared.state = TrashState::Missing;
                r.privateRoot = inspectLocation(top.value, item.topDirectory, QStringLiteral(".Trash-%1").arg(request.uid), request.uid);
            }
        }
        report.items.push_back(r);
    }
    return report;
}

TrashInfoResult readTrashInfo(const QString &trashRoot, const QString &name)
{
    TrashInfoResult r;
    if (name.isEmpty() || name == "." || name == ".." || name.contains('/') || name.contains(QChar(0)) || QFile::encodeName(name).size() > 245) {
        issue(r.diagnostics, TrashIssue::InvalidInput, name, QStringLiteral("stored name must be a bounded single filename")); return r;
    }
    Fd root = openRoot(trashRoot, r.diagnostics);
    if (root.value < 0) return r;
    Fd info = openChild(root.value, QByteArrayLiteral("info"), trashRoot + "/info", r.diagnostics);
    if (info.value < 0) return r;
    QByteArray filename = QFile::encodeName(name) + ".trashinfo";
    int raw = ::openat(info.value, filename.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (raw < 0) { int e = errno; issue(r.diagnostics, errorKind(e), name, QString::fromLocal8Bit(strerror(e)), e); return r; }
    Fd fd(raw); struct stat st {};
    if (::fstat(fd.value, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size > 65536) {
        issue(r.diagnostics, TrashIssue::InvalidInfo, name, QStringLiteral("info must be a bounded regular file")); return r;
    }
    QByteArray bytes; char buffer[4096];
    for (;;) {
        ssize_t n = ::read(fd.value, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { int e = errno; issue(r.diagnostics, errorKind(e), name, QString::fromLocal8Bit(strerror(e)), e); return r; }
        if (!n) break;
        bytes.append(buffer, int(n));
        if (bytes.size() > 65536) { issue(r.diagnostics, TrashIssue::InvalidInfo, name, QStringLiteral("info exceeds size limit")); return r; }
    }
    auto invalid = [&]() { issue(r.diagnostics, TrashIssue::InvalidInfo, name, QStringLiteral("invalid Trash Info header, Path or DeletionDate")); };
    QList<QByteArray> lines = bytes.split('\n');
    if (!lines.isEmpty() && lines.first().endsWith('\r')) lines.first().chop(1);
    if (lines.isEmpty() || lines.first() != "[Trash Info]" || bytes.contains('\0')) { invalid(); return r; }
    QByteArray encoded, date; int paths = 0, dates = 0;
    for (int i = 1; i < lines.size(); ++i) {
        QByteArray line = lines.at(i); if (line.endsWith('\r')) line.chop(1);
        if (line.startsWith('[')) { invalid(); return r; }
        if (line.startsWith("Path=")) { encoded = line.mid(5); ++paths; }
        if (line.startsWith("DeletionDate=")) { date = line.mid(13); ++dates; }
    }
    if (paths != 1 || dates != 1 || encoded.isEmpty()) { invalid(); return r; }
    QByteArray decoded;
    for (int i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '%') {
            if (i + 2 >= encoded.size() || hex(encoded[i+1]) < 0 || hex(encoded[i+2]) < 0) { invalid(); return r; }
            decoded.append(char((hex(encoded[i+1]) << 4) | hex(encoded[i+2]))); i += 2;
        } else decoded.append(encoded[i]);
    }
    if (decoded.contains('\0') || (!decoded.startsWith('/') && decoded.split('/').contains(".."))) { invalid(); return r; }
    QString dateString = QString::fromLatin1(date);
    QDateTime parsed = QDateTime::fromString(dateString, QStringLiteral("yyyy-MM-dd'T'HH:mm:ss"));
    if (!parsed.isValid() || parsed.toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss")) != dateString) { invalid(); return r; }
    r.valid = true; r.originalPath = decoded; r.deletionDate = dateString; return r;
}
} // namespace files::integrations
