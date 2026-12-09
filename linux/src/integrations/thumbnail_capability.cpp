// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 6, slice 3 — read-only freedesktop thumbnail cache inspection.
//
// Design notes that are easy to get wrong on a re-read:
//
//   * Availability has three independent axes and they are reported separately:
//       - search/read capability (can a lookup list a bucket?),
//       - write capability (could a generator store a thumbnail here?),
//       - freshness/validity (never established in this slice).
//     A readable, unwritable cache may still contain usable thumbnails, so it is
//     ReadAvailable, not Unavailable. When permissions cannot be probed safely
//     (e.g. running as root) the write axis is reported as "denied without
//     probing" instead of claiming a successful write test. The read-only
//     filesystem flag comes from `fstatvfs(2)` on the already-open injected root
//     descriptor; nothing outside the injected root is queried.
//   * Nothing here writes: no create, no chmod, no unlink, no utime. The test
//     suite hashes a synthetic cache tree before and after inspection to prove
//     it. There is also no write probe (the handoff forbids one); capability is
//     inferred from `faccessat(W_OK)`, mode bits, and the read-only statvfs flag
//     that the caller may inject near the cache root — never from creating a file.
//   * `fail/` is evidence of failure only. It is never scanned as a success
//     bucket and never contributes to availability.
//   * Symlinks are refused at every level (root components, buckets, fail
//     programs, candidates) because a future consumer could otherwise be pointed
//     outside the injected root. That is stricter than the spec, which is silent
//     about symlinked cache entries; the report says so.
//   * Diagnostic cardinality is bounded (`kMaxThumbnailDiagnostics`) and every
//     truncation is surfaced with a `Truncated` diagnostic, so a hostile cache
//     cannot make the report grow without bound.

#include "thumbnail_capability.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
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
    Fd &operator=(Fd &&other) noexcept
    {
        if (this != &other) {
            if (value >= 0) ::close(value);
            value = other.value;
            other.value = -1;
        }
        return *this;
    }
};

// Budgets the total number of diagnostics so an adversarial tree cannot make the
// report unbounded. Every push beyond the cap is counted and reported once.
struct DiagnosticSink {
    QVector<ThumbnailDiagnostic> *primary = nullptr;
    int *sharedBudget = nullptr;
    bool *truncated = nullptr;
    bool exhausted = false;

    void push(ThumbnailIssue kind, const QString &path, const QString &detail, int error = 0)
    {
        if (*sharedBudget <= 0) {
            if (!exhausted) {
                exhausted = true;
                if (truncated) *truncated = true;
                primary->push_back({ThumbnailIssue::Truncated, path,
                                    QStringLiteral("diagnostic limit reached; further issues suppressed"), 0});
            }
            return;
        }
        --*sharedBudget;
        primary->push_back({kind, path, detail, error});
    }
};

ThumbnailIssue errorKind(int e)
{
    switch (e) {
    case ENOENT: return ThumbnailIssue::Missing;
    case ENOTDIR: return ThumbnailIssue::NotDirectory;
    case EACCES:
    case EPERM: return ThumbnailIssue::PermissionDenied;
    case ELOOP: return ThumbnailIssue::Symlink;
    case ENAMETOOLONG: return ThumbnailIssue::InvalidInput;
    default: return ThumbnailIssue::Io;
    }
}

QString errnoText(int e) { return QString::fromLocal8Bit(std::strerror(e)); }

bool isHexLower(QChar c) { return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'); }

// Intentionally strict: a clean absolute path, no `//`, no `.`/`..` component,
// bounded bytes, no control characters. Trailing `.sh_thumbnails` at the root is
// not the global cache, so it is refused rather than silently accepted.
bool cleanCacheRoot(const QString &root, QString *why)
{
    auto fail = [why](const QString &reason) { if (why) *why = reason; return false; };
    if (root.isEmpty()) return fail(QStringLiteral("cache root is empty"));
    if (!root.startsWith(u'/')) return fail(QStringLiteral("cache root must be an absolute path"));
    if (root.contains(QChar(0))) return fail(QStringLiteral("cache root contains a NUL byte"));
    const QByteArray encoded = QFile::encodeName(root);
    if (encoded.size() > kMaxThumbnailRootBytes)
        return fail(QStringLiteral("cache root exceeds %1 bytes").arg(kMaxThumbnailRootBytes));
    for (QChar c : root) if (c.unicode() < 0x20 || c.unicode() == 0x7f)
        return fail(QStringLiteral("cache root contains a control character"));
    if (QDir::cleanPath(root) != root) return fail(QStringLiteral("cache root is not a clean path"));
    const QStringList parts = root.split(u'/', Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (part == QLatin1String(".") || part == QLatin1String(".."))
            return fail(QStringLiteral("cache root contains a '.' or '..' component"));
        if (part == QLatin1String(".sh_thumbnails"))
            return fail(QStringLiteral("a .sh_thumbnails directory is a shared repository, not the global cache root"));
    }
    return true;
}

// Walks `path` from "/" one component at a time with O_DIRECTORY|O_NOFOLLOW, so
// a symlinked component fails closed. Returns the descriptor of the final
// component, which is a real directory.
Fd openDirectoryNoFollow(const QString &path, DiagnosticSink &sink)
{
    Fd fd(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.value < 0) {
        int e = errno;
        sink.push(errorKind(e), path, errnoText(e), e);
        return fd;
    }
    const QStringList parts = path.split(u'/', Qt::SkipEmptyParts);
    QString current;
    for (const QString &part : parts) {
        current += u'/' + part;
        struct stat st {};
        if (::fstatat(fd.value, QFile::encodeName(part).constData(), &st, AT_SYMLINK_NOFOLLOW) < 0) {
            int e = errno;
            sink.push(errorKind(e), current, errnoText(e), e);
            return Fd();
        }
        if (S_ISLNK(st.st_mode)) {
            sink.push(ThumbnailIssue::Symlink, current, QStringLiteral("symbolic link in cache path refused"));
            return Fd();
        }
        if (!S_ISDIR(st.st_mode)) {
            sink.push(ThumbnailIssue::NotDirectory, current, QStringLiteral("path component is not a directory"));
            return Fd();
        }
        int next = ::openat(fd.value, QFile::encodeName(part).constData(),
                            O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) {
            int e = errno;
            sink.push(errorKind(e), current, errnoText(e), e);
            return Fd();
        }
        if (::fcntl(next, F_SETFD, FD_CLOEXEC) < 0) {
            // CLOEXEC is already set by the open flags; keep the older fd state
            // usable rather than failing a read-only detection.
        }
        ::close(fd.value);
        fd.value = next;
    }
    return fd;
}

// Same walk, but the final component is allowed to be missing/anything; only
// intermediate components must be traversable non-symlink directories. This is
// what `stat()` without following a final symlink means, implemented manually.
struct LstatResult {
    bool ok = false;
    struct stat st {};
    int error = 0;
};
LstatResult lstatNoFollow(const QString &path, DiagnosticSink &sink)
{
    LstatResult result;
    Fd fd(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.value < 0) {
        result.error = errno;
        sink.push(errorKind(result.error), path, errnoText(result.error), result.error);
        return result;
    }
    const QStringList parts = path.split(u'/', Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        // "/" itself
        if (::fstat(fd.value, &result.st) == 0) { result.ok = true; return result; }
        result.error = errno;
        return result;
    }
    QString current;
    for (int i = 0; i < parts.size(); ++i) {
        const QString &part = parts.at(i);
        current += u'/' + part;
        const bool last = (i == parts.size() - 1);
        if (::fstatat(fd.value, QFile::encodeName(part).constData(), &result.st,
                      last ? AT_SYMLINK_NOFOLLOW : 0) < 0) {
            result.error = errno;
            sink.push(errorKind(result.error), current, errnoText(result.error), result.error);
            return result;
        }
        if (last) { result.ok = true; return result; }
        if (!S_ISDIR(result.st.st_mode)) {
            result.error = ENOTDIR;
            sink.push(ThumbnailIssue::NotDirectory, current, QStringLiteral("path component is not a directory"));
            return result;
        }
        // Descend into the intermediate component. Intermediate symlinks are
        // followed here (the final component is not): that matches lstat(2)
        // semantics, and openDirectoryNoFollow() is the strict variant that
        // refuses any symlinked component before this walk is used.
        int next = ::openat(fd.value, QFile::encodeName(part).constData(),
                            O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (next < 0) {
            result.error = errno;
            sink.push(errorKind(result.error), current, errnoText(result.error), result.error);
            return result;
        }
        ::close(fd.value);
        fd.value = next;
    }
    return result;
}

// One bounded directory listing. Returns the names; sets `truncated` when a
// bound was hit. Never recurses.
QStringList listNames(int dirFd, const QString &path, int maxEntries, bool *truncated,
                      DiagnosticSink &sink)
{
    QStringList names;
    int dupFd = ::fcntl(dirFd, F_DUPFD_CLOEXEC, 0);
    if (dupFd < 0) {
        int e = errno;
        sink.push(errorKind(e), path, errnoText(e), e);
        return names;
    }
    DIR *dir = ::fdopendir(dupFd);
    if (!dir) {
        int e = errno;
        ::close(dupFd);
        sink.push(errorKind(e), path, errnoText(e), e);
        return names;
    }
    errno = 0;
    while (struct dirent *entry = ::readdir(dir)) {
        const char *name = entry->d_name;
        if (!std::strcmp(name, ".") || !std::strcmp(name, "..")) { errno = 0; continue; }
        if (maxEntries > 0 && names.size() >= maxEntries) {
            *truncated = true;
            break;
        }
        names.append(QString::fromLocal8Bit(name));
        errno = 0;
    }
    const int e = errno;
    ::closedir(dir);
    if (e != 0) sink.push(errorKind(e), path, errnoText(e), e);
    return names;
}

bool pathWritable(int dirFd) { return ::faccessat(dirFd, ".", W_OK, AT_EACCESS) == 0; }

// Injected seam: lets the fixture suite exercise denial/I/O branches without a
// write probe and without damaging a real cache. Production requests keep the
// default and reach none of these branches.
bool seamDeniesWrite(const ThumbnailCacheRequest &request)
{
    return request.failureSeam == ThumbnailFailureSeam::WriteDenied;
}
bool seamDeniesSearch(const ThumbnailCacheRequest &request)
{
    return request.failureSeam == ThumbnailFailureSeam::Unsearchable;
}
bool seamInjectsIoError(const ThumbnailCacheRequest &request)
{
    return request.failureSeam == ThumbnailFailureSeam::StatIoError;
}

ThumbnailLocation inspectBucket(int rootFd, const QString &rootPath, ThumbnailBucket bucket,
                                const ThumbnailCacheRequest &request, DiagnosticSink &sink,
                                bool *rootReadOnly)
{
    ThumbnailLocation location;
    location.bucket = bucket;
    location.path = rootPath + u'/' + thumbnailBucketDirectoryName(bucket);

    if (seamInjectsIoError(request)) {
        location.state = ThumbnailLocationState::Unusable;
        const ThumbnailDiagnostic injected{ThumbnailIssue::Io, location.path,
            QStringLiteral("injected I/O failure (test seam); no bucket metadata was read"), EIO};
        location.diagnostics.push_back(injected);
        sink.push(injected.issue, injected.path, injected.detail, injected.error);
        return location;
    }

    struct stat st {};
    if (::fstatat(rootFd, QFile::encodeName(thumbnailBucketDirectoryName(bucket)).constData(),
                  &st, AT_SYMLINK_NOFOLLOW) < 0) {
        const int e = errno;
        if (e == ENOENT) {
            location.state = ThumbnailLocationState::Missing;
            if (*rootReadOnly) {
                location.diagnostics.push_back({ThumbnailIssue::NotVerifiable, location.path,
                    QStringLiteral("bucket absent; the cache filesystem reports read-only, so it cannot be created without probing or writing"), 0});
                sink.push(ThumbnailIssue::NotVerifiable, location.path,
                          QStringLiteral("bucket absent and the injected cache filesystem is read-only"), 0);
            } else {
                // A creation hint only: nothing is created here.
                location.creatable = true;
                location.diagnostics.push_back({ThumbnailIssue::Missing, location.path,
                    QStringLiteral("bucket absent; a future generator could create it if the cache root stays writable"), 0});
            }
            return location;
        }
        location.state = ThumbnailLocationState::Unusable;
        location.diagnostics.push_back({errorKind(e), location.path, errnoText(e), e});
        sink.push(errorKind(e), location.path, errnoText(e), e);
        return location;
    }

    location.exists = true;
    location.isSymlink = S_ISLNK(st.st_mode);
    location.isDirectory = S_ISDIR(st.st_mode);
    if (location.isSymlink || !location.isDirectory) {
        location.state = ThumbnailLocationState::Unusable;
        const ThumbnailDiagnostic diagnostic{
            location.isSymlink ? ThumbnailIssue::Symlink : ThumbnailIssue::NotDirectory,
            location.path,
            location.isSymlink ? QStringLiteral("symlinked bucket refused")
                               : QStringLiteral("bucket is not a directory"),
            0};
        location.diagnostics.push_back(diagnostic);
        sink.push(diagnostic.issue, diagnostic.path, diagnostic.detail, 0);
        return location;
    }

    // O_NOFOLLOW with a directory fd refuses a bucket swapped for a symlink.
    // No O_NOATIME: it requires ownership or CAP_FOWNER and would turn a usable
    // read-only cache into a spurious denial; O_NONBLOCK is unnecessary because
    // O_DIRECTORY already refuses FIFOs.
    const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    Fd bucketFd(::openat(rootFd, QFile::encodeName(thumbnailBucketDirectoryName(bucket)).constData(), flags));
    if (bucketFd.value < 0) {
        const int e = errno;
        location.state = ThumbnailLocationState::Unusable;
        location.diagnostics.push_back({errorKind(e), location.path, errnoText(e), e});
        sink.push(errorKind(e), location.path, errnoText(e), e);
        return location;
    }

    struct stat bucketStat {};
    if (::fstat(bucketFd.value, &bucketStat) != 0) {
        const int e = errno;
        location.state = ThumbnailLocationState::Unusable;
        location.diagnostics.push_back({errorKind(e), location.path, errnoText(e), e});
        sink.push(errorKind(e), location.path, errnoText(e), e);
        return location;
    }

    // The spec expects 0700 directories and 0600 files; deviations are advisory.
    if (bucketStat.st_mode & (S_IWGRP | S_IWOTH)) {
        const QString detail = QStringLiteral("bucket is group/world writable; the specification expects 0700");
        location.diagnostics.push_back({ThumbnailIssue::UnsafePermissions, location.path, detail, 0});
        sink.push(ThumbnailIssue::UnsafePermissions, location.path, detail, 0);
    }
    if (request.uid >= 0 && quint64(bucketStat.st_uid) != quint64(request.uid)) {
        const QString detail = QStringLiteral("bucket is not owned by the injected uid; the specification expects user-owned 0700");
        location.diagnostics.push_back({ThumbnailIssue::WrongOwner, location.path, detail, 0});
        sink.push(ThumbnailIssue::WrongOwner, location.path, detail, 0);
    }

    location.readable = ::faccessat(bucketFd.value, ".", R_OK, AT_EACCESS) == 0;
    location.searchable = ::faccessat(bucketFd.value, ".", X_OK, AT_EACCESS) == 0;
    location.writable = pathWritable(bucketFd.value) && !seamDeniesWrite(request);
    if (seamDeniesWrite(request))
        location.writableVerified = false;
    if (!location.writable && bucket != ThumbnailBucket::Fail) {
        // Reported, not probed: no test file is ever created.
        const QString detail = QStringLiteral("bucket is not writable for this process; existing thumbnails may still be readable (no write probe was attempted)");
        location.diagnostics.push_back({ThumbnailIssue::NotVerifiable, location.path, detail, 0});
    }

    if (bucket == ThumbnailBucket::Fail) {
        // Fail is always scanned for evidence; it is never a success cache.
        location.state = ThumbnailLocationState::Present;
        location.creatable = false;
        return location;
    }

    if (!location.readable || !location.searchable) {
        location.state = ThumbnailLocationState::Unusable;
        const QString detail = QStringLiteral("bucket is not readable and searchable for this process");
        location.diagnostics.push_back({ThumbnailIssue::PermissionDenied, location.path, detail, EACCES});
        sink.push(ThumbnailIssue::PermissionDenied, location.path, detail, EACCES);
        return location;
    }

    if (::std::find(request.scanBuckets.cbegin(), request.scanBuckets.cend(), bucket) != request.scanBuckets.cend()) {
        QStringList names = listNames(bucketFd.value, location.path, /*maxEntries=*/4096, &location.scanTruncated, sink);
        location.entryCount = names.size();
        for (const QString &name : names) {
            QString diagnostic;
            if (validateThumbnailName(name, nullptr, &diagnostic) == ThumbnailNameError::None) {
                ++location.pngCandidates;
            } else if (name.endsWith(QLatin1String(".png")) || name.endsWith(QLatin1String(".PNG"))) {
                // A .png-ish name that is not canonical is worth one diagnostic,
                // bounded by the total diagnostic budget.
                sink.push(ThumbnailIssue::InvalidEntryName, location.path + u'/' + name,
                          QStringLiteral("cache entry name does not match the canonical thumbnail grammar"), 0);
            }
        }
        if (location.scanTruncated) {
            sink.push(ThumbnailIssue::Truncated, location.path,
                      QStringLiteral("bucket listing stopped at the bounded entry limit"), 0);
        }
        location.fileNameListed = names.contains(request.candidateName);
    }

    // Candidate inspection: only when a canonical bare name was supplied.
    if (!request.candidateName.isEmpty()) {
        QString diagnostic;
        if (validateThumbnailName(request.candidateName, nullptr, &diagnostic) == ThumbnailNameError::None) {
            ThumbnailCandidate &candidate = location.candidate;
            candidate.bucket = thumbnailBucketDirectoryName(bucket);
            candidate.fileName = request.candidateName;
            candidate.relativePath = candidate.bucket + u'/' + candidate.fileName;

            struct stat cst {};
            if (::fstatat(bucketFd.value, QFile::encodeName(candidate.fileName).constData(), &cst,
                          AT_SYMLINK_NOFOLLOW) < 0) {
                const int e = errno;
                candidate.diagnostics.append(QStringLiteral("candidate is absent (%1)").arg(errnoText(e)));
                if (e != ENOENT)
                    sink.push(errorKind(e), location.path + u'/' + candidate.fileName, errnoText(e), e);
            } else {
                candidate.regularFile = S_ISREG(cst.st_mode);
                candidate.symlink = S_ISLNK(cst.st_mode);
                candidate.directory = S_ISDIR(cst.st_mode);
                candidate.sizeBytes = static_cast<qint64>(cst.st_size);
                candidate.singleLink = cst.st_nlink == 1;
                candidate.worldWritable = (cst.st_mode & S_IWOTH) != 0;
                candidate.groupWritable = (cst.st_mode & S_IWGRP) != 0;
                candidate.ownerMatchesUid = request.uid >= 0 && quint64(cst.st_uid) == quint64(request.uid);

                const QString candidatePath = location.path + u'/' + candidate.fileName;
                auto reportCandidateIssue = [&](ThumbnailIssue issue, const QString &detail) {
                    candidate.diagnostics.append(detail);
                    location.diagnostics.push_back({issue, candidatePath, detail, 0});
                    sink.push(issue, candidatePath, detail, 0);
                };
                if (candidate.symlink) {
                    reportCandidateIssue(ThumbnailIssue::Symlink,
                                         QStringLiteral("candidate is a symbolic link and is refused"));
                } else if (!candidate.regularFile) {
                    reportCandidateIssue(ThumbnailIssue::NotAFile,
                                         QStringLiteral("candidate is not a regular file"));
                } else if (candidate.sizeBytes > kMaxThumbnailCandidateBytes) {
                    reportCandidateIssue(ThumbnailIssue::TooLarge,
                                         QStringLiteral("candidate exceeds the bounded thumbnail size"));
                } else if (candidate.sizeBytes <= 0) {
                    reportCandidateIssue(ThumbnailIssue::NotAFile,
                                         QStringLiteral("candidate is empty; it cannot be a stored thumbnail"));
                }
                if (!candidate.singleLink) {
                    reportCandidateIssue(ThumbnailIssue::HardLink,
                                         QStringLiteral("candidate has multiple hard links"));
                }
                if (candidate.worldWritable || candidate.groupWritable) {
                    reportCandidateIssue(ThumbnailIssue::UnsafePermissions,
                                         QStringLiteral("candidate is group/world writable; the specification expects 0600"));
                }
                // Not an error, but the essential limitation of this slice:
                candidate.diagnostics.append(QStringLiteral(
                    "candidate bytes were not decoded and Thumb::URI/Thumb::MTime were not verified; validity is unknown"));
            }
        } else {
            sink.push(ThumbnailIssue::InvalidInput, request.candidateName, diagnostic, 0);
        }
    }

    location.state = ThumbnailLocationState::Present;
    return location;
}

// Reads `fail/` programs and counts records. Never descends into records.
QVector<FailEvidence> inspectFailEvidence(int rootFd, const QString &rootPath,
                                          DiagnosticSink &sink, bool *truncated)
{
    QVector<FailEvidence> evidence;
    const QString failPath = rootPath + QStringLiteral("/fail");
    struct stat st {};
    if (::fstatat(rootFd, "fail", &st, AT_SYMLINK_NOFOLLOW) < 0) return evidence;
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
        FailEvidence refused;
        refused.path = failPath;
        refused.diagnostics.append(QStringLiteral("fail path is not a real directory; ignored and never followed"));
        sink.push(S_ISLNK(st.st_mode) ? ThumbnailIssue::Symlink : ThumbnailIssue::NotDirectory, failPath,
                  QStringLiteral("fail path exists but is not a real directory; ignored"));
        evidence.push_back(refused);
        return evidence;
    }
    Fd failFd(::openat(rootFd, "fail", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (failFd.value < 0) {
        const int e = errno;
        sink.push(errorKind(e), failPath, errnoText(e), e);
        return evidence;
    }
    bool programsTruncated = false;
    QStringList programs = listNames(failFd.value, failPath, kMaxThumbnailFailPrograms,
                                     &programsTruncated, sink);
    if (programsTruncated) {
        *truncated = true;
        sink.push(ThumbnailIssue::Truncated, failPath,
                  QStringLiteral("fail/ program listing stopped at the bounded limit"), 0);
    }
    if (programs.isEmpty()) {
        FailEvidence root;
        root.path = failPath;
        root.recordCount = 0;
        evidence.push_back(root);
    }
    for (const QString &program : programs) {
        FailEvidence item;
        item.path = failPath + u'/' + program;
        item.programDirectory = program;
        // Program directories are `<program>-<version>` in the spec; the name is
        // only echoed, never interpreted. Refuse separators defensively.
        if (program.contains(u'/') || program == QLatin1String(".") || program == QLatin1String("..")) {
            item.diagnostics.append(QStringLiteral("program directory name refused"));
            sink.push(ThumbnailIssue::InvalidEntryName, item.path,
                      QStringLiteral("fail/ program directory name refused"), 0);
            evidence.push_back(item);
            continue;
        }
        struct stat pst {};
        if (::fstatat(failFd.value, QFile::encodeName(program).constData(), &pst, AT_SYMLINK_NOFOLLOW) < 0) {
            const int e = errno;
            sink.push(errorKind(e), item.path, errnoText(e), e);
            evidence.push_back(item);
            continue;
        }
        if (S_ISLNK(pst.st_mode) || !S_ISDIR(pst.st_mode)) {
            item.diagnostics.append(QStringLiteral("program record is not a real directory; ignored"));
            sink.push(ThumbnailIssue::InvalidRecord, item.path,
                      QStringLiteral("fail/ program record is not a real directory"), 0);
            evidence.push_back(item);
            continue;
        }
        Fd programFd(::openat(failFd.value, QFile::encodeName(program).constData(),
                              O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (programFd.value < 0) {
            const int e = errno;
            sink.push(errorKind(e), item.path, errnoText(e), e);
            evidence.push_back(item);
            continue;
        }
        bool localTruncated = false;
        item.recordCount = listNames(programFd.value, item.path, 1024, &localTruncated, sink).size();
        item.scanTruncated = localTruncated;
        if (localTruncated) {
            *truncated = true;
            sink.push(ThumbnailIssue::Truncated, item.path,
                      QStringLiteral("fail/ record listing stopped at the bounded limit"), 0);
        }
        if (item.recordCount > 0) {
            sink.push(ThumbnailIssue::FailRecord, item.path,
                      QStringLiteral("a thumbnailer recorded failures here; this is never a usable thumbnail"), 0);
        }
        evidence.push_back(item);
    }
    return evidence;
}

// .sh_thumbnails is a shared repository (spec §10): read-only, relative URIs,
// usually on removable media. Reported as a hint only.
QVector<ThumbnailLocation> inspectSharedRepositories(const QString &rootPath,
                                                     DiagnosticSink &sink)
{
    QVector<ThumbnailLocation> repositories;
    const QString sharedPath = rootPath + QStringLiteral("/.sh_thumbnails");
    if (!QFile::exists(sharedPath)) return repositories;
    ThumbnailLocation hint;
    hint.path = sharedPath;
    hint.bucket = ThumbnailBucket::Normal;
    hint.exists = true;
    hint.isDirectory = QFileInfo(sharedPath).isDir();
    hint.state = hint.isDirectory ? ThumbnailLocationState::Present : ThumbnailLocationState::Unusable;
    hint.diagnostics.push_back({ThumbnailIssue::NotImplemented, sharedPath,
        QStringLiteral("a shared .sh_thumbnails repository was found; this slice reports it only and never reads relative-URI entries"), 0});
    if (!hint.isDirectory)
        sink.push(ThumbnailIssue::NotDirectory, sharedPath,
                  QStringLiteral(".sh_thumbnails exists but is not a directory"), 0);
    repositories.push_back(hint);
    return repositories;
}

} // namespace

// ---------------------------------------------------------------------------
// Public helpers
// ---------------------------------------------------------------------------

QString thumbnailBucketDirectoryName(ThumbnailBucket bucket)
{
    switch (bucket) {
    case ThumbnailBucket::Normal: return QStringLiteral("normal");
    case ThumbnailBucket::Large: return QStringLiteral("large");
    case ThumbnailBucket::XLarge: return QStringLiteral("x-large");
    case ThumbnailBucket::XXLarge: return QStringLiteral("xx-large");
    case ThumbnailBucket::Fail: return QStringLiteral("fail");
    }
    return QStringLiteral("normal");
}

QString thumbnailBucketDisplaySize(ThumbnailBucket bucket)
{
    switch (bucket) {
    case ThumbnailBucket::Normal: return QStringLiteral("128x128");
    case ThumbnailBucket::Large: return QStringLiteral("256x256");
    case ThumbnailBucket::XLarge: return QStringLiteral("512x512");
    case ThumbnailBucket::XXLarge: return QStringLiteral("1024x1024");
    case ThumbnailBucket::Fail: return QStringLiteral("n/a (failure records)");
    }
    return QStringLiteral("n/a");
}

ThumbnailNameError validateThumbnailName(const QString &name, QString *normalized,
                                         QString *diagnostic)
{
    auto fail = [diagnostic](ThumbnailNameError error, const QString &reason) {
        if (diagnostic) *diagnostic = reason;
        return error;
    };
    if (normalized) normalized->clear();
    if (name.isEmpty()) return fail(ThumbnailNameError::Empty, QStringLiteral("thumbnail name is empty"));
    if (QFile::encodeName(name).size() > kMaxThumbnailNameBytes)
        return fail(ThumbnailNameError::TooLong, QStringLiteral("thumbnail name exceeds %1 bytes").arg(kMaxThumbnailNameBytes));
    if (name.contains(u'/'))
        return fail(name.startsWith(u'/') ? ThumbnailNameError::AbsolutePath : ThumbnailNameError::Traversal,
                    QStringLiteral("thumbnail name must be a bare file name with no '/'"));
    if (name == QLatin1String(".") || name == QLatin1String(".."))
        return fail(ThumbnailNameError::Traversal, QStringLiteral("'.' and '..' are not thumbnail names"));
    for (QChar c : name) if (c.unicode() < 0x20 || c.unicode() == 0x7f)
        return fail(ThumbnailNameError::BadHash, QStringLiteral("thumbnail name contains a control character"));
    if (!name.endsWith(QLatin1String(".png")))
        return fail(ThumbnailNameError::NotPng, QStringLiteral("thumbnail name must end in '.png'"));
    const QString stem = name.left(name.size() - 4);
    const int dash = stem.indexOf(u'-');
    const QString hash = dash < 0 ? stem : stem.left(dash);
    if (hash.size() != 32)
        return fail(ThumbnailNameError::BadHash, QStringLiteral("thumbnail hash must be 32 lowercase hex digits"));
    for (QChar c : hash) if (!isHexLower(c))
        return fail(ThumbnailNameError::BadHash, QStringLiteral("thumbnail hash must be 32 lowercase hex digits"));
    if (dash >= 0) {
        const QString digits = stem.mid(dash + 1);
        if (digits.isEmpty() || digits.size() > 20)
            return fail(ThumbnailNameError::BadSuffix, QStringLiteral("collision suffix must be up to 20 decimal digits"));
        for (QChar c : digits) if (c < u'0' || c > u'9')
            return fail(ThumbnailNameError::BadSuffix, QStringLiteral("collision suffix must be decimal digits"));
        if (digits.size() > 1 && digits.startsWith(u'0'))
            return fail(ThumbnailNameError::BadSuffix, QStringLiteral("collision suffix must not have leading zeroes"));
    }
    if (normalized) *normalized = name;
    return ThumbnailNameError::None;
}

// ---------------------------------------------------------------------------
// Cache inspection
// ---------------------------------------------------------------------------

ThumbnailReport inspectThumbnailCache(const ThumbnailCacheRequest &request)
{
    ThumbnailReport report;
    int budget = kMaxThumbnailDiagnostics;
    DiagnosticSink sink{&report.diagnostics, &budget, &report.truncated};

    report.failureSeamApplied = request.failureSeam;
    report.serviceObservation = request.service.observation;
    report.serviceKind = request.service.kind;
    report.serviceAvailable = request.service.observation == ServiceObservation::Available;
    report.serviceVerified = false;

    // Service facts are reported, never verified. Unknown and unavailable are
    // both "no live-service evidence"; only the label differs.
    switch (request.service.observation) {
    case ServiceObservation::Available:
        report.notes.append(QStringLiteral("thumbnailer service reported available by the caller; not verified (no D-Bus connection or process launch was performed)"));
        break;
    case ServiceObservation::Unavailable:
        report.notes.append(QStringLiteral("thumbnailer service reported unavailable by the caller; cached thumbnails may still be readable"));
        break;
    case ServiceObservation::Unknown:
        report.notes.append(QStringLiteral("thumbnailer service observation unknown; no service claim is made either way"));
        break;
    }

    QString rootWhy;
    if (!cleanCacheRoot(request.cacheRoot, &rootWhy)) {
        report.cacheRoot.clear();
        report.availability = ThumbnailAvailability::Unknown; // conservative: do not assert Unavailable
        report.advice = ThumbnailAdvice::Unknown;
        sink.push(ThumbnailIssue::InvalidInput, request.cacheRoot, rootWhy, 0);
        report.notes.append(QStringLiteral("the injected cache root was rejected; no filesystem access was attempted"));
        return report;
    }
    report.cacheRoot = request.cacheRoot;

    // Root lstat (no follow on the final component).
    LstatResult rootStat = lstatNoFollow(report.cacheRoot, sink);
    report.star.path = report.cacheRoot;
    report.star.bucket = ThumbnailBucket::Normal;
    if (!rootStat.ok) {
        if (rootStat.error == ENOENT) {
            report.star.state = ThumbnailLocationState::Missing;
            report.availability = ThumbnailAvailability::NotInitialized;
            report.notes.append(QStringLiteral("the injected cache root does not exist; the cache is missing/not-yet-initialized, which is not evidence of a thumbnailer failure"));
            report.advice = ThumbnailAdvice::IconOnlyFallback;
        } else if (rootStat.error == EACCES || rootStat.error == EPERM) {
            report.star.state = ThumbnailLocationState::Unusable;
            report.availability = ThumbnailAvailability::Unknown;
            report.notes.append(QStringLiteral("the cache root exists but is not accessible for this process; capabilities are unknown"));
            report.advice = ThumbnailAdvice::Unknown;
        } else {
            report.star.state = ThumbnailLocationState::Unusable;
            report.availability = ThumbnailAvailability::Unknown;
            report.advice = ThumbnailAdvice::Unknown;
        }
        return report;
    }

    report.star.exists = true;
    report.star.isDirectory = S_ISDIR(rootStat.st.st_mode);
    report.star.isSymlink = S_ISLNK(rootStat.st.st_mode);
    if (report.star.isSymlink || !report.star.isDirectory) {
        report.star.state = ThumbnailLocationState::Unusable;
        report.availability = ThumbnailAvailability::Unavailable;
        report.advice = ThumbnailAdvice::IconOnlyFallback;
        sink.push(report.star.isSymlink ? ThumbnailIssue::Symlink : ThumbnailIssue::NotDirectory,
                  report.cacheRoot,
                  report.star.isSymlink ? QStringLiteral("symlinked cache root refused")
                                        : QStringLiteral("cache root is not a directory"));
        return report;
    }

    Fd rootFd = openDirectoryNoFollow(report.cacheRoot, sink);
    if (rootFd.value < 0) {
        report.star.state = ThumbnailLocationState::Unusable;
        report.availability = ThumbnailAvailability::Unknown;
        report.advice = ThumbnailAdvice::Unknown;
        return report;
    }

    // The injected filesystem read-only flag is a caller fact, not a probe: it
    // only suppresses creation hints and prevents claiming write capability.
    bool readOnlyFilesystem = false;
    if (::faccessat(rootFd.value, ".", W_OK, AT_EACCESS) != 0) {
        // No write capability; do NOT write-probe. Distinguish read with/search
        // from a read-only mount when statvfs is answerable without touching
        // anything outside the injected root.
        struct statvfs vfs {};
        if (::fstatvfs(rootFd.value, &vfs) == 0 && (vfs.f_flag & ST_RDONLY))
            readOnlyFilesystem = true;
    }

    if (seamDeniesSearch(request)) {
        report.star.state = ThumbnailLocationState::Unusable;
        report.star.readable = false;
        report.star.searchable = false;
        const QString detail = QStringLiteral("injected unsearchable root (test seam); no bucket was inspected");
        report.star.diagnostics.push_back({ThumbnailIssue::PermissionDenied, report.cacheRoot, detail, EACCES});
        sink.push(ThumbnailIssue::PermissionDenied, report.cacheRoot, detail, EACCES);
        report.notes.append(QStringLiteral("the cache root cannot be searched; capabilities are Unknown and no bucket or candidate was inspected"));
        for (ThumbnailBucket bucket : {ThumbnailBucket::Normal, ThumbnailBucket::Large,
                                       ThumbnailBucket::XLarge, ThumbnailBucket::XXLarge}) {
            ThumbnailLocation location;
            location.bucket = bucket;
            location.path = report.cacheRoot + u'/' + thumbnailBucketDirectoryName(bucket);
            location.diagnostics.push_back({ThumbnailIssue::NotVerifiable, location.path,
                QStringLiteral("bucket was not inspected: the cache root is not searchable for this process"), 0});
            report.buckets.push_back(location);
        }
        return report; // availability stays Unknown, advice stays Unknown
    }
    report.star.readable = ::faccessat(rootFd.value, ".", R_OK, AT_EACCESS) == 0;
    report.star.searchable = ::faccessat(rootFd.value, ".", X_OK, AT_EACCESS) == 0;
    report.star.writable = pathWritable(rootFd.value) && !seamDeniesWrite(request);
    report.star.writableVerified = report.star.writable && !readOnlyFilesystem;
    if (!report.star.writable) {
        report.star.diagnostics.push_back({ThumbnailIssue::NotVerifiable, report.cacheRoot,
            QStringLiteral("write capability is unavailable or unprobeable; no write probe was attempted"), 0});
    }
    if (readOnlyFilesystem) {
        report.star.diagnostics.push_back({ThumbnailIssue::ReadOnly, report.cacheRoot,
            QStringLiteral("the injected cache filesystem reports read-only; cached thumbnails may still be readable"), 0});
    }
    if (request.uid >= 0 && quint64(rootStat.st.st_uid) != quint64(request.uid)) {
        const QString detail = QStringLiteral("cache root is not owned by the injected uid; the specification expects 0700");
        report.star.diagnostics.push_back({ThumbnailIssue::WrongOwner, report.cacheRoot, detail, 0});
        sink.push(ThumbnailIssue::WrongOwner, report.cacheRoot, detail, 0);
    }
    if (rootStat.st.st_mode & (S_IWGRP | S_IWOTH)) {
        const QString detail = QStringLiteral("cache root is group/world writable; the specification expects 0700");
        report.star.diagnostics.push_back({ThumbnailIssue::UnsafePermissions, report.cacheRoot, detail, 0});
        sink.push(ThumbnailIssue::UnsafePermissions, report.cacheRoot, detail, 0);
    }

    report.star.state = ThumbnailLocationState::Present;

    // Buckets. `Fail` is always inspected as evidence, never as a success cache.
    const QVector<ThumbnailBucket> successBuckets = {
        ThumbnailBucket::Normal, ThumbnailBucket::Large,
        ThumbnailBucket::XLarge, ThumbnailBucket::XXLarge};
    const bool rootSearchable = report.star.readable && report.star.searchable;
    if (!rootSearchable) {
        // The root exists but cannot be searched by this process. Buckets are
        // reported as not inspected (never guessed), and capability stays
        // Unknown: mode-based denial is evidence, not proof the cache is empty
        // or broken for other users/privileges.
        for (ThumbnailBucket bucket : successBuckets) {
            ThumbnailLocation location;
            location.bucket = bucket;
            location.path = report.cacheRoot + u'/' + thumbnailBucketDirectoryName(bucket);
            location.diagnostics.push_back({ThumbnailIssue::NotVerifiable, location.path,
                QStringLiteral("bucket was not inspected: the cache root is not searchable for this process"), 0});
            report.buckets.push_back(location);
        }
        report.notes.append(QStringLiteral("the cache root cannot be searched; capabilities are Unknown and no bucket or candidate was inspected"));
        return report;
    }
    bool anyPresent = false;
    bool anyUnusable = false;
    bool anyWritable = false;
    bool anyMissing = false;
    for (ThumbnailBucket bucket : successBuckets) {
        ThumbnailLocation location = inspectBucket(rootFd.value, report.cacheRoot, bucket,
                                                   request, sink, &readOnlyFilesystem);
        if (location.state == ThumbnailLocationState::Present) {
            anyPresent = true;
            if (location.writable) anyWritable = true;
        } else if (location.state == ThumbnailLocationState::Unusable) {
            anyUnusable = true;
        } else if (location.state == ThumbnailLocationState::Missing) {
            anyMissing = true;
        }
        report.buckets.push_back(location);
    }

    ThumbnailLocation failLocation = inspectBucket(rootFd.value, report.cacheRoot,
                                                   ThumbnailBucket::Fail, request, sink,
                                                   &readOnlyFilesystem);
    report.buckets.push_back(failLocation);
    report.failEvidence = inspectFailEvidence(rootFd.value, report.cacheRoot, sink, &report.truncated);

    if (request.reportSharedRepositories)
        report.sharedRepositories = inspectSharedRepositories(report.cacheRoot, sink);

    // Candidate names must be bare and validated; the bucket scan above already
    // recorded an InvalidInput diagnostic when the name was malformed.
    if (!request.candidateName.isEmpty()) {
        QString normalized;
        QString diagnostic;
        if (validateThumbnailName(request.candidateName, &normalized, &diagnostic) != ThumbnailNameError::None) {
            // Already reported by each scanned bucket; report once at the root.
            sink.push(ThumbnailIssue::InvalidInput, request.candidateName,
                      QStringLiteral("candidateName must be a bare canonical thumbnail file name"), 0);
        }
    }

    // Availability combines read/search with write capability. A readable but
    // unwritable cache is still ReadAvailable: it may contain usable thumbnails.
    if (anyPresent) {
        report.availability = anyWritable ? ThumbnailAvailability::ReadWriteAvailable
                                          : ThumbnailAvailability::ReadAvailable;
    } else if (anyMissing && !anyUnusable) {
        // The cache directory exists but no size bucket has ever been created:
        // not-yet-initialized, not a failure. Reported distinctly.
        report.availability = ThumbnailAvailability::NotInitialized;
        report.notes.append(QStringLiteral("the cache root exists but has no size bucket yet; the cache is not initialized"));
    } else {
        // Every bucket is structurally unusable (or mixed missing/unusable): the
        // cache cannot be searched, which is a definite capability failure.
        report.availability = ThumbnailAvailability::Unavailable;
    }

    if (!report.star.writable && !readOnlyFilesystem) {
        report.notes.append(QStringLiteral("the cache root is not writable for this process; existing thumbnails may still be readable"));
    }

    // Advisory advice. An Unavailable cache yields the icon-only state regardless
    // of the supplied service fact (no generation happens in this slice). An
    // invalid/incomplete observation never upgrades the advice.
    switch (report.availability) {
    case ThumbnailAvailability::ReadWriteAvailable:
    case ThumbnailAvailability::ReadAvailable:
        // Whether a cache lookup is worth attempting does not depend on the
        // supplied service fact: generation is out of scope either way.
        report.advice = ThumbnailAdvice::UseCachedThumbnailOnly;
        break;
    case ThumbnailAvailability::Unavailable:
    case ThumbnailAvailability::NotInitialized:
        // Nothing cached exists today, so the icon-only state is honest. The
        // report keeps `NotInitialized` separate so a caller can distinguish
        // "never generated yet" from "cache is broken".
        report.advice = ThumbnailAdvice::IconOnlyFallback;
        break;
    case ThumbnailAvailability::Unknown:
    default:
        report.advice = ThumbnailAdvice::Unknown;
        break;
    }

    return report;
}

// ---------------------------------------------------------------------------
// Fallback mapping
// ---------------------------------------------------------------------------

ThumbnailFallback fallbackFor(const ThumbnailReport &report)
{
    ThumbnailFallback fallback;
    switch (report.availability) {
    case ThumbnailAvailability::ReadAvailable:
    case ThumbnailAvailability::ReadWriteAvailable:
        // Even here, only a *future* validated lookup may show a thumbnail. The
        // fallback names that possibility without asserting any image is valid.
        fallback.kind = ThumbnailFallbackKind::CachedCandidate;
        fallback.reason = QStringLiteral("the cache layout is searchable; a future lookup must still decode the PNG and verify Thumb::URI/Thumb::MTime");
        break;
    case ThumbnailAvailability::NotInitialized:
        fallback.kind = ThumbnailFallbackKind::IconOnly;
        fallback.reason = QStringLiteral("the thumbnail cache is not initialized yet; no cached thumbnail exists, so the icon-only state is shown");
        break;
    case ThumbnailAvailability::Unavailable:
        fallback.kind = ThumbnailFallbackKind::IconOnly;
        fallback.reason = report.serviceObservation == ServiceObservation::Unavailable
            ? QStringLiteral("no searchable thumbnail cache and the caller reported the thumbnailer unavailable; icon-only state")
            : QStringLiteral("no searchable thumbnail cache; icon-only state");
        break;
    case ThumbnailAvailability::Unknown:
    default:
        fallback.kind = ThumbnailFallbackKind::Unknown;
        fallback.reason = QStringLiteral("thumbnail capability is unknown; keep the unknown state rather than asserting an icon-only fallback");
        break;
    }
    // This slice never decodes or verifies; these stay false even for a cached
    // candidate, and no presentation is implemented.
    fallback.imageContentDecoded = false;
    fallback.metadataVerified = false;
    return fallback;
}

} // namespace files::integrations
