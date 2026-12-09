// Copyright (c) Files Community. Licensed under the MIT License.
#include "thumbnail_capability.h"

#include <QDir>
#include <QFile>
#include <QStringList>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace files::integrations {
namespace {
struct Fd {
    int value = -1;
    explicit Fd(int fd = -1) : value(fd) {}
    ~Fd() { if (value >= 0) ::close(value); }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    Fd(Fd &&other) noexcept : value(other.value) { other.value = -1; }
    Fd &operator=(Fd &&other) noexcept {
        if (this != &other) { if (value >= 0) ::close(value); value = other.value; other.value = -1; }
        return *this;
    }
};
ThumbnailIssue issueFor(int error)
{
    if (error == ENOENT) return ThumbnailIssue::Missing;
    if (error == EACCES || error == EPERM || error == EROFS) return ThumbnailIssue::PermissionDenied;
    if (error == ELOOP) return ThumbnailIssue::Symlink;
    if (error == ENOTDIR) return ThumbnailIssue::NotDirectory;
    return ThumbnailIssue::Io;
}
void diagnostic(ThumbnailLocation &location, ThumbnailIssue issue, const QString &path,
                const QString &detail, int error = 0)
{ location.diagnostics.push_back({issue, path, detail, error}); }
void failed(ThumbnailLocation &location, const QString &path, int error)
{
    const auto issue = issueFor(error);
    location.state = issue == ThumbnailIssue::Missing ? ThumbnailLocationState::Missing : ThumbnailLocationState::Unavailable;
    diagnostic(location, issue, path, QString::fromLocal8Bit(std::strerror(error)), error);
}
bool validPath(const QString &path)
{
    if (path.isEmpty() || path.size() > 4096 || !path.startsWith('/') || path.contains(QChar(0)) ||
        QDir::cleanPath(path) != path || path.contains(QStringLiteral("//"))) return false;
    const QByteArray bytes = QFile::encodeName(path);
    if (bytes.size() > 4096 || QFile::decodeName(bytes) != path) return false;
    for (const QByteArray &part : bytes.split('/')) if (part.size() > 255) return false;
    return true;
}
Fd child(int parent, const QByteArray &name, const QString &path, ThumbnailLocation &location)
{
    struct stat st {};
    if (::fstatat(parent, name.constData(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
        failed(location, path, errno); return Fd();
    }
    if (S_ISLNK(st.st_mode)) {
        location.state = ThumbnailLocationState::Unavailable;
        diagnostic(location, ThumbnailIssue::Symlink, path, QStringLiteral("symbolic link rejected")); return Fd();
    }
    if (!S_ISDIR(st.st_mode)) {
        location.state = ThumbnailLocationState::Unavailable;
        diagnostic(location, ThumbnailIssue::NotDirectory, path, QStringLiteral("not a directory")); return Fd();
    }
    // O_PATH avoids requiring directory read access merely to walk it. O_NOFOLLOW
    // and O_DIRECTORY reject replacement by a symlink between stat and open.
    const int fd = ::openat(parent, name.constData(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) { failed(location, path, errno); return Fd(); }
    return Fd(fd);
}
ThumbnailAccess access(int fd, int mode, const QString &path, ThumbnailLocation &location, const char *label)
{
    if (::faccessat(fd, ".", mode, AT_EACCESS) == 0) return ThumbnailAccess::Yes;
    const int e = errno;
    const auto issue = issueFor(e);
    diagnostic(location, issue, path, QStringLiteral("%1 access: %2").arg(QLatin1String(label), QString::fromLocal8Bit(std::strerror(e))), e);
    return issue == ThumbnailIssue::PermissionDenied ? ThumbnailAccess::No : ThumbnailAccess::Unknown;
}
void assess(int fd, ThumbnailLocation &location)
{
    location.state = ThumbnailLocationState::Present;
    location.read = access(fd, R_OK, location.path, location, "read");
    location.search = access(fd, X_OK, location.path, location, "search");
    location.write = access(fd, W_OK, location.path, location, "write");
}
Fd root(const QString &path, ThumbnailLocation &location)
{
    if (!validPath(path)) {
        location.state = ThumbnailLocationState::Unavailable;
        diagnostic(location, ThumbnailIssue::InvalidPath, path, QStringLiteral("expected a bounded clean absolute filesystem path"));
        return Fd();
    }
    Fd fd(::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (fd.value < 0) { failed(location, QStringLiteral("/"), errno); return fd; }
    QString current;
    for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
        current += '/' + part;
        fd = child(fd.value, QFile::encodeName(part), current, location);
        if (fd.value < 0) return fd;
    }
    assess(fd.value, location);
    return fd;
}
Fd inspectChild(int parent, const char *name, ThumbnailLocation &location)
{
    if (parent < 0) return Fd();
    Fd fd = child(parent, QByteArray(name), location.path, location);
    if (fd.value >= 0) assess(fd.value, location);
    return fd;
}
QString join(const QString &parent, const char *name)
{ return parent + (parent.endsWith('/') ? QString() : QStringLiteral("/")) + QLatin1String(name); }
}

ThumbnailReport inspectThumbnailCapability(const QString &cacheRoot, ThumbnailServiceObservation service)
{
    ThumbnailReport r;
    switch (service) {
    case ThumbnailServiceObservation::Unknown:
    case ThumbnailServiceObservation::Available:
    case ThumbnailServiceObservation::Unavailable: r.service = service; break;
    default: r.serviceObservationValid = false; break;
    }
    if (cacheRoot.size() > 4096) {
        r.cacheRoot.path = cacheRoot.left(4096);
        r.cacheRoot.state = ThumbnailLocationState::Unavailable;
        diagnostic(r.cacheRoot, ThumbnailIssue::InvalidPath, r.cacheRoot.path,
                   QStringLiteral("root exceeds the 4096 character limit"));
        return r;
    }
    r.cacheRoot.path = cacheRoot;
    r.thumbnails.path = join(cacheRoot, "thumbnails");
    r.normal.path = join(r.thumbnails.path, "normal");
    r.large.path = join(r.thumbnails.path, "large");
    r.xLarge.path = join(r.thumbnails.path, "x-large");
    r.xxLarge.path = join(r.thumbnails.path, "xx-large");
    r.fail.path = join(r.thumbnails.path, "fail");
    Fd cache = root(cacheRoot, r.cacheRoot);
    Fd thumbs = inspectChild(cache.value, "thumbnails", r.thumbnails);
    for (auto entry : {std::pair<const char *, ThumbnailLocation *>("normal", &r.normal),
                       {"large", &r.large}, {"x-large", &r.xLarge},
                       {"xx-large", &r.xxLarge}, {"fail", &r.fail}}) {
        Fd bucket = inspectChild(thumbs.value, entry.first, *entry.second);
    }
    return r;
}
} // namespace files::integrations
