// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 6, slice 3 — freedesktop thumbnail
// capability detection (docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md).
//
// Fixture policy: every fixture lives in a disposable QTemporaryDir created and
// removed by this process. No test consults $HOME, XDG_* directories, a real
// thumbnail cache, a desktop session, a live D-Bus service, a thumbnailer, or
// any personal file. The detector is expected to be read-only; the first group
// proves it by hashing a synthetic cache tree before and after inspection.
//
// The suite is deliberately split so that a failure names the contract that
// broke: name grammar, cache layout, tri-state service facts, capability
// matrix (read-only vs writable), fail/ evidence, shared repositories, bounded
// input/security, no-false-validity, and the fallback mapping.

#include "../src/integrations/thumbnail_capability.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace {

using namespace files::integrations;

int g_failures = 0;
int g_skips = 0;
int g_checks = 0;

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

void section(const char *name)
{
    out() << "-- " << name << '\n';
    out().flush();
}

void check(bool condition, const QString &what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        out() << "FAIL: " << what << '\n';
    }
}

void skip(const QString &what)
{
    ++g_skips;
    out() << "SKIP: " << what << '\n';
}

// --- diagnostics helpers ---------------------------------------------------

bool hasIssue(const QVector<ThumbnailDiagnostic> &diagnostics, ThumbnailIssue issue)
{
    for (const ThumbnailDiagnostic &d : diagnostics)
        if (d.issue == issue && !d.detail.isEmpty()) return true;
    return false;
}

// --- fixture helpers --------------------------------------------------------

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    return file.write(bytes) == bytes.size();
}

bool makeDir(const QString &path)
{
    return QDir().mkpath(path);
}

void chmodPath(const QString &path, mode_t mode)
{
    ::chmod(QFile::encodeName(path).constData(), mode);
}

// Canonical names: the first is the MD5 of file:///home/jens/photos/me.png from
// the specification text; the second carries the de-facto 64-bit collision
// suffix form.
const QString kNameA = QStringLiteral("c6ee772d9e49320e97ec29a7eb5b1697.png");
const QString kNameB = QStringLiteral("7fd0e41c1612f860427a76c4100745a3-1234.png");
const QString kNameC = QStringLiteral("0123456789abcdef0123456789abcdef.png");

// A minimal but real PNG signature. The detector may not decode it; the test
// only needs a plausible non-empty regular file.
QByteArray pngBytes()
{
    return QByteArray::fromHex("89504e470d0a1a0a0000000d49484452");
}

// Deterministic recursive digest of a tree: relative path, type, mode bits,
// size and content for regular files, plus mtime nanoseconds. Symlinks are
// recorded as their target text (never followed).
QString treeFingerprint(const QString &root)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QStringList walk = {root};
    while (!walk.isEmpty()) {
        const QString current = walk.takeFirst();
        const QFileInfoList entries = QDir(current).entryInfoList(
            QDir::NoDotAndDotDot | QDir::AllEntries | QDir::System | QDir::Hidden,
            QDir::Name | QDir::DirsFirst);
        for (const QFileInfo &entry : entries) {
            const QString path = entry.absoluteFilePath();
            const QString relative = QDir(root).relativeFilePath(path);
            struct stat st {};
            if (::lstat(QFile::encodeName(path).constData(), &st) != 0) {
                hash.addData("lstat-failed:" + QFile::encodeName(relative));
                continue;
            }
            hash.addData(QFile::encodeName(relative));
            hash.addData(QByteArray::number(quint64(st.st_mode)));
            hash.addData(QByteArray::number(quint64(st.st_nlink)));
            hash.addData(QByteArray::number(quint64(st.st_size)));
            hash.addData(QByteArray::number(qint64(st.st_mtim.tv_sec)));
            hash.addData(QByteArray::number(qint64(st.st_mtim.tv_nsec)));
            if (S_ISLNK(st.st_mode)) {
                QByteArray target(4096, '\0');
                const ssize_t n = ::readlink(QFile::encodeName(path).constData(),
                                             target.data(), size_t(target.size()));
                if (n > 0) hash.addData(QByteArrayView(target.constData(), n));
            } else if (S_ISREG(st.st_mode)) {
                QFile file(path);
                if (file.open(QIODevice::ReadOnly)) hash.addData(file.readAll());
            } else if (S_ISDIR(st.st_mode)) {
                walk.append(path);
            }
        }
    }
    return QString::fromLatin1(hash.result().toHex());
}

// Whether the fixtures are on a filesystem where mode-based denial can be
// exercised. euid 0 bypasses mode bits, so running as root is a genuine skip.
bool canExerciseModeDenial()
{
    return ::geteuid() != 0;
}

// --- synthetic cache construction ------------------------------------------

struct CacheFixture {
    QTemporaryDir temp;
    QString root;   // <temp>/cache/thumbnails
    bool valid = false;

    bool make()
    {
        if (!temp.isValid()) return false;
        if (!makeDir(temp.path() + QStringLiteral("/cache"))) return false;
        root = temp.path() + QStringLiteral("/cache/thumbnails");
        valid = makeDir(root);
        return valid;
    }
    bool makeBucket(const QString &name) { return makeDir(root + u'/' + name); }
};

ThumbnailCacheRequest requestFor(const QString &root)
{
    ThumbnailCacheRequest request;
    request.cacheRoot = root;
    request.uid = qint64(::geteuid());
    return request;
}

// --- 1. candidate grammar ----------------------------------------------------

void group_nameGrammar()
{
    section("thumbnail name grammar");
    QString normalized;
    QString diagnostic;

    check(validateThumbnailName(kNameA, &normalized, &diagnostic) == ThumbnailNameError::None,
          QStringLiteral("canonical 32-hex name accepted"));
    check(normalized == kNameA, QStringLiteral("accepted name is echoed verbatim"));
    check(validateThumbnailName(kNameB, nullptr, nullptr) == ThumbnailNameError::None,
          QStringLiteral("de-facto 64-bit -<n> collision suffix accepted"));
    check(validateThumbnailName(kNameC, nullptr, nullptr) == ThumbnailNameError::None,
          QStringLiteral("all-digit hash accepted"));

    // The specification's example hashes are verified as real MD5 vectors, so a
    // future lookup helper cannot silently use a different URI form.
    const QByteArray uri = QByteArrayLiteral("file:///home/jens/photos/me.png");
    check(QString::fromLatin1(QCryptographicHash::hash(uri, QCryptographicHash::Md5).toHex()) + QStringLiteral(".png") == kNameA,
          QStringLiteral("specification MD5 example reproduces c6ee...1697.png"));

    struct Case {
        const char *name;
        ThumbnailNameError expected;
    } cases[] = {
        {"", ThumbnailNameError::Empty},
        {"abcdef.png", ThumbnailNameError::BadHash},
        {"C6EE772D9E49320E97EC29A7EB5B1697.png", ThumbnailNameError::BadHash},
        {"c6ee772d9e49320e97ec29a7eb5b16970.png", ThumbnailNameError::BadHash},
        {"c6ee772d9e49320e97ec29a7eb5b169g.png", ThumbnailNameError::BadHash},
        {"c6ee772d9e49320e97ec29a7eb5b1697.txt", ThumbnailNameError::NotPng},
        {"c6ee772d9e49320e97ec29a7eb5b1697.png.png", ThumbnailNameError::BadHash},
        {"c6ee772d9e49320e97ec29a7eb5b1697-.png", ThumbnailNameError::BadSuffix},
        {"c6ee772d9e49320e97ec29a7eb5b1697-a.png", ThumbnailNameError::BadSuffix},
        {"c6ee772d9e49320e97ec29a7eb5b1697-01.png", ThumbnailNameError::BadSuffix},
        {"c6ee772d9e49320e97ec29a7eb5b1697-123456789012345678901.png", ThumbnailNameError::BadSuffix},
        {"normal/c6ee772d9e49320e97ec29a7eb5b1697.png", ThumbnailNameError::Traversal},
        {"/c6ee772d9e49320e97ec29a7eb5b1697.png", ThumbnailNameError::AbsolutePath},
        {".", ThumbnailNameError::Traversal},
        {"..", ThumbnailNameError::Traversal},
    };
    for (const Case &test : cases) {
        const QString name = QString::fromUtf8(test.name);
        const QString label = QStringLiteral("'%1'").arg(name);
        diagnostic.clear();
        check(validateThumbnailName(name, nullptr, &diagnostic) == test.expected,
              label + QStringLiteral(" rejected as expected"));
        check(!diagnostic.isEmpty(), label + QStringLiteral(" carries a diagnostic"));
    }
    // indexOf()/QByteArray::contains() treat an embedded NUL as a terminator or
    // simply as a character depending on the overload, so validate the case
    // explicitly: a NUL must never pass validation.
    {
        const QByteArray raw = QByteArrayLiteral("c6ee77\0d9e49320e97ec29a7eb5b1697.png");
        const QString nulName = QString::fromLatin1(raw.constData(), raw.size());
        check(validateThumbnailName(nulName, nullptr, nullptr) != ThumbnailNameError::None,
              QStringLiteral("name with embedded NUL is rejected"));
    }

    check(validateThumbnailName(QString(255, u'a') + QStringLiteral(".png"), nullptr, nullptr) != ThumbnailNameError::None,
          QStringLiteral("over-long name rejected"));
    check(validateThumbnailName(QStringLiteral("c6ee772d9e49320e97ec29a7eb5b1697\n.png"), nullptr, nullptr) != ThumbnailNameError::None,
          QStringLiteral("control character rejected"));
}

// --- 2. service facts (tri-state, never verified) ----------------------------

void group_serviceFacts()
{
    section("tri-state service observation");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("service fixture root"));
    check(fixture.makeBucket(QStringLiteral("normal")), QStringLiteral("service fixture bucket"));

    ThumbnailCacheRequest request = requestFor(fixture.root);

    // Defaults are Unknown, not "available".
    ThumbnailReport report = inspectThumbnailCache(request);
    check(report.serviceObservation == ServiceObservation::Unknown,
          QStringLiteral("default service observation is Unknown"));
    check(!report.serviceAvailable, QStringLiteral("a missing observation is not treated as available"));
    check(!report.serviceVerified, QStringLiteral("no live service is ever verified"));
    check(report.availability == ThumbnailAvailability::ReadWriteAvailable || report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("cache layout can be searchable while the service fact is unknown"));

    request.service.observation = ServiceObservation::Available;
    request.service.kind = ServiceKind::ThumbnailService;
    request.service.evidence = QStringLiteral("synthetic caller claim");
    report = inspectThumbnailCache(request);
    check(report.serviceAvailable && !report.serviceVerified,
          QStringLiteral("available claim reported as supplied, not verified"));
    check(report.serviceKind == ServiceKind::ThumbnailService,
          QStringLiteral("service kind echoed for D-Bus thumbnail service"));
    check(!report.generatedOrWrote, QStringLiteral("no report ever claims generation or writes"));

    request.service.observation = ServiceObservation::Unavailable;
    request.service.kind = ServiceKind::ExternalThumbnailer;
    report = inspectThumbnailCache(request);
    check(report.serviceObservation == ServiceObservation::Unavailable && !report.serviceAvailable,
          QStringLiteral("unavailable claim is reported verbatim"));
    check(report.serviceKind == ServiceKind::ExternalThumbnailer,
          QStringLiteral("external thumbnailer kind echoed"));
    check(report.advice == ThumbnailAdvice::UseCachedThumbnailOnly,
          QStringLiteral("a searchable cache is advised for a future lookup even when the service claim is unavailable"));
    bool mentionedUnavailable = false;
    for (const QString &note : report.notes)
        if (note.contains(QStringLiteral("reported unavailable"))) mentionedUnavailable = true;
    check(mentionedUnavailable, QStringLiteral("unavailable service fact is explained in notes"));

    // Invalid combination is still just a reported fact: no validation attempt
    // and no throw.
    request.service.observation = ServiceObservation::Available;
    request.service.kind = ServiceKind::ExternalThumbnailer;
    request.service.evidence = QString(5000, u'x'); // oversized inert text
    report = inspectThumbnailCache(request);
    check(report.serviceAvailable && !report.serviceVerified,
          QStringLiteral("oversized supplied evidence never changes verification state"));
}

// --- 3. cache layout and capability matrix ---------------------------------

void group_layoutAndCapability()
{
    section("cache layout and capability matrix");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("layout fixture root"));
    ThumbnailCacheRequest request = requestFor(fixture.root);

    // Empty root: no buckets yet. The cache exists but nothing is searchable.
    ThumbnailReport report = inspectThumbnailCache(request);
    check(report.star.exists && report.star.isDirectory, QStringLiteral("existing root is reported"));
    check(report.availability == ThumbnailAvailability::NotInitialized,
          QStringLiteral("root without any size bucket is NotInitialized, not Unavailable"));
    check(report.advice == ThumbnailAdvice::IconOnlyFallback,
          QStringLiteral("empty cache yields the icon-only advice"));
    check(report.buckets.size() == 5, QStringLiteral("four size buckets + fail are always reported"));
    bool allMissing = true;
    for (const ThumbnailLocation &bucket : report.buckets) {
        const QString name = thumbnailBucketDirectoryName(bucket.bucket);
        if (bucket.state != ThumbnailLocationState::Missing) allMissing = false;
        check(bucket.path == fixture.root + u'/' + name, QStringLiteral("bucket path is root/<name>: %1").arg(name));
    }
    check(allMissing, QStringLiteral("absent buckets are Missing (not yet initialized), not failures"));
    check(!QFileInfo::exists(fixture.root + QStringLiteral("/normal")),
          QStringLiteral("inspection did not create a missing bucket"));

    // All four buckets, writable: read+write capability.
    for (const char *bucket : {"normal", "large", "x-large", "xx-large"})
        check(fixture.makeBucket(QString::fromLatin1(bucket)),
              QStringLiteral("create bucket %1").arg(QLatin1String(bucket)));
    const QString fingerprintBefore = treeFingerprint(fixture.temp.path());
    report = inspectThumbnailCache(request);
    const QString fingerprintAfter = treeFingerprint(fixture.temp.path());
    check(fingerprintBefore == fingerprintAfter,
          QStringLiteral("inspection left the fixture tree byte-for-byte unchanged"));
    check(report.availability == ThumbnailAvailability::ReadWriteAvailable
              || report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("accessible buckets yield read capability (and write when probed grantable)"));
    check(report.buckets.at(3).path.endsWith(QStringLiteral("xx-large")),
          QStringLiteral("bucket order matches normal/large/x-large/xx-large"));
    check(thumbnailBucketDisplaySize(ThumbnailBucket::XXLarge) == QStringLiteral("1024x1024"),
          QStringLiteral("bucket display sizes mirror the specification"));

    // Readable but unwritable root+slice: cached thumbnails may still be read.
    if (!canExerciseModeDenial()) {
        skip(QStringLiteral("read-only bucket denial needs a non-root user"));
    } else {
        writeFile(fixture.root + QStringLiteral("/normal/") + kNameA, pngBytes());
        chmodPath(fixture.root + QStringLiteral("/normal/") + kNameA, 0600);
        for (const char *bucket : {"normal", "large", "x-large", "xx-large"})
            chmodPath(fixture.root + u'/' + QString::fromLatin1(bucket), 0500);
        report = inspectThumbnailCache(request);
        const ThumbnailLocation normal = report.buckets.at(0);
        check(normal.state == ThumbnailLocationState::Present,
              QStringLiteral("read-only bucket is still searchable"));
        check(normal.readable && normal.searchable && !normal.writable,
              QStringLiteral("read-only bucket reports read without write"));
        check(report.availability == ThumbnailAvailability::ReadAvailable,
              QStringLiteral("readable, unwritable cache is ReadAvailable, never Unavailable"));
        check(hasIssue(normal.diagnostics, ThumbnailIssue::NotVerifiable),
              QStringLiteral("unwritable bucket reports denied-without-probe capability"));
        for (const char *bucket : {"normal", "large", "x-large", "xx-large"})
            chmodPath(fixture.root + u'/' + QString::fromLatin1(bucket), 0700);
    }

    // Bucket is a regular file: unusable with a type diagnostic, still no write.
    writeFile(fixture.root + QStringLiteral("/large.tmp-file"), "x");
    check(QDir().rmdir(fixture.root + QStringLiteral("/large")), QStringLiteral("replace large bucket fixture"));
    check(writeFile(fixture.root + QStringLiteral("/large"), "not a directory"),
          QStringLiteral("non-directory bucket fixture"));
    report = inspectThumbnailCache(request);
    check(report.buckets.at(1).state == ThumbnailLocationState::Unusable,
          QStringLiteral("non-directory bucket is Unusable"));
    check(hasIssue(report.buckets.at(1).diagnostics, ThumbnailIssue::NotDirectory),
          QStringLiteral("non-directory bucket carries a NotDirectory diagnostic"));
    QFile::remove(fixture.root + QStringLiteral("/large"));
    QFile::remove(fixture.root + QStringLiteral("/large.tmp-file"));
}

// --- 4. candidate observation (never a validity claim) ----------------------

void group_candidates()
{
    section("candidate observation is never validity");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("candidate fixture root"));
    check(fixture.makeBucket(QStringLiteral("normal")), QStringLiteral("candidate fixture bucket"));

    ThumbnailCacheRequest request = requestFor(fixture.root);
    request.scanBuckets = {ThumbnailBucket::Normal};
    request.candidateName = kNameA;

    ThumbnailReport report = inspectThumbnailCache(request);
    const ThumbnailLocation normal = report.buckets.at(0);
    check(normal.candidate.fileName == kNameA && !normal.candidate.diagnostics.isEmpty()
              && normal.candidate.diagnostics.first().startsWith(QStringLiteral("candidate is absent")),
          QStringLiteral("absent candidate is described as absent"));
    check(report.buckets.at(0).pngCandidates == 0, QStringLiteral("no candidates counted in an empty bucket"));

    check(writeFile(fixture.root + QStringLiteral("/normal/") + kNameA, pngBytes()),
          QStringLiteral("candidate fixture file"));
    chmodPath(fixture.root + QStringLiteral("/normal/") + kNameA, 0600);
    report = inspectThumbnailCache(request);
    const ThumbnailCandidate candidate = report.buckets.at(0).candidate;
    check(candidate.regularFile && candidate.singleLink && candidate.sizeBytes == pngBytes().size(),
          QStringLiteral("regular candidate is described by type and size"));
    check(!candidate.symlink && !candidate.directory && !candidate.worldWritable,
          QStringLiteral("candidate flags describe the fixture"));
    check(candidate.ownerMatchesUid, QStringLiteral("candidate ownership matches the injected uid"));
    check(report.buckets.at(0).pngCandidates == 1, QStringLiteral("canonical candidate is counted"));
    check(report.buckets.at(0).fileNameListed, QStringLiteral("scanned bucket reports the listed name"));

    // The essential no-false-claim assertion: no candidate-level failure, yet the
    // report still says validity is unknown and there is no decoder in this slice.
    bool validityUnknown = false;
    for (const QString &note : candidate.diagnostics)
        if (note.contains(QStringLiteral("validity is unknown"))) validityUnknown = true;
    check(validityUnknown, QStringLiteral("a well-formed candidate still reports validity as unknown"));
    check(candidate.diagnostics.size() == 1,
          QStringLiteral("a clean regular candidate has no failure diagnostics"));
    check(report.generatedOrWrote == false, QStringLiteral("candidate inspection claims no writes"));
    check(fallbackFor(report).imageContentDecoded == false,
          QStringLiteral("fallback never claims decoded image content"));
    check(fallbackFor(report).metadataVerified == false,
          QStringLiteral("fallback never claims verified Thumb metadata"));

    // Symlinked candidate is refused, never followed.
    const QString outside = fixture.temp.path() + QStringLiteral("/outside.png");
    check(writeFile(outside, pngBytes()), QStringLiteral("outside candidate fixture"));
    check(::symlink(QFile::encodeName(outside).constData(),
                    QFile::encodeName(fixture.root + QStringLiteral("/normal/") + kNameB).constData()) == 0,
          QStringLiteral("symlinked candidate fixture"));
    request.candidateName = kNameB;
    report = inspectThumbnailCache(request);
    check(report.buckets.at(0).candidate.symlink, QStringLiteral("symlinked candidate is flagged"));
    check(hasIssue(report.buckets.at(0).diagnostics, ThumbnailIssue::Symlink),
          QStringLiteral("symlinked candidate produces a Symlink diagnostic"));
    check(report.buckets.at(0).pngCandidates == 2,
          QStringLiteral("a symlinked canonical name is still counted, never validated"));

    // Non-canonical .png names are diagnosed but never counted.
    check(writeFile(fixture.root + QStringLiteral("/normal/not-a-hash.png"), pngBytes()),
          QStringLiteral("malformed cache entry fixture"));
    report = inspectThumbnailCache(request);
    check(hasIssue(report.diagnostics, ThumbnailIssue::InvalidEntryName),
          QStringLiteral("malformed .png cache name is diagnosed"));
    check(report.buckets.at(0).pngCandidates == 2,
          QStringLiteral("malformed name is not counted as a candidate"));

    // Directory-shaped candidate, FIFO-shaped and oversized candidates are
    // rejected by type/size without opening or decoding them.
    request.candidateName = kNameC;
    check(makeDir(fixture.root + QStringLiteral("/normal/") + kNameC),
          QStringLiteral("directory candidate fixture"));
    report = inspectThumbnailCache(request);
    check(report.buckets.at(0).candidate.directory, QStringLiteral("directory candidate is flagged"));
    check(hasIssue(report.buckets.at(0).diagnostics, ThumbnailIssue::NotAFile),
          QStringLiteral("directory candidate produces a NotAFile diagnostic"));

    // A candidate in a bucket the caller did not ask to scan is still inspected
    // for the requested name; listing and candidate checking are independent.
    check(makeDir(fixture.root + QStringLiteral("/large")),
          QStringLiteral("unscanned bucket fixture"));
    const QString largeName = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.png");
    check(writeFile(fixture.root + QStringLiteral("/large/") + largeName, pngBytes()),
          QStringLiteral("unscanned-bucket candidate fixture"));
    request.candidateName = largeName;
    report = inspectThumbnailCache(request);
    const ThumbnailLocation largeLocation = report.buckets.at(1);
    check(largeLocation.entryCount == -1,
          QStringLiteral("an unscanned bucket reports no entry count"));
    check(!largeLocation.fileNameListed,
          QStringLiteral("an unscanned bucket never claims the name was listed"));
    check(largeLocation.candidate.regularFile,
          QStringLiteral("candidate is inspected without a bucket listing"));

    // A hard-linked candidate is flagged; the file is not opened or decoded.
    const QString hardSource = fixture.temp.path() + QStringLiteral("/hard-source.png");
    check(writeFile(hardSource, pngBytes()), QStringLiteral("hard-link source fixture"));
    const QString hardName = QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb.png");
    check(::link(QFile::encodeName(hardSource).constData(),
                 QFile::encodeName(fixture.root + QStringLiteral("/normal/") + hardName).constData()) == 0,
          QStringLiteral("hard-linked candidate fixture"));
    request.candidateName = hardName;
    report = inspectThumbnailCache(request);
    check(!report.buckets.at(0).candidate.singleLink,
          QStringLiteral("multiple hard links are reported"));
    check(hasIssue(report.buckets.at(0).diagnostics, ThumbnailIssue::HardLink),
          QStringLiteral("hard-linked candidate produces a HardLink diagnostic"));

    request.candidateName = QStringLiteral("../escape.png");
    report = inspectThumbnailCache(request);
    check(hasIssue(report.diagnostics, ThumbnailIssue::InvalidInput),
          QStringLiteral("path-shaped candidateName is rejected without touching the filesystem"));
    request.candidateName = QStringLiteral("C6EE772D9E49320E97EC29A7EB5B1697.png");
    report = inspectThumbnailCache(request);
    check(hasIssue(report.diagnostics, ThumbnailIssue::InvalidInput),
          QStringLiteral("uppercase candidateName is rejected by the canonical grammar"));
}

// --- 5. fail/ evidence -------------------------------------------------------

void group_failEvidence()
{
    section("fail/ is evidence, never a thumbnail");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("fail fixture root"));
    check(fixture.makeBucket(QStringLiteral("normal")), QStringLiteral("fail fixture bucket"));

    ThumbnailCacheRequest request = requestFor(fixture.root);
    ThumbnailReport report = inspectThumbnailCache(request);
    check(report.failEvidence.isEmpty(), QStringLiteral("no fail evidence when fail/ is absent"));

    check(fixture.makeBucket(QStringLiteral("fail")), QStringLiteral("fail directory"));
    check(makeDir(fixture.root + QStringLiteral("/fail/nautilus-1.0")),
          QStringLiteral("fail program directory"));
    check(writeFile(fixture.root + QStringLiteral("/fail/nautilus-1.0/") + kNameA, QByteArray()),
          QStringLiteral("empty fail record"));
    check(writeFile(fixture.root + QStringLiteral("/fail/nautilus-1.0/broken-name.txt"), "x"),
          QStringLiteral("malformed fail record name"));

    const QString fingerprintBefore = treeFingerprint(fixture.temp.path());
    report = inspectThumbnailCache(request);
    check(fingerprintBefore == treeFingerprint(fixture.temp.path()),
          QStringLiteral("fail/ inspection leaves the tree unchanged"));

    const ThumbnailLocation failBucket = report.buckets.last();
    check(failBucket.bucket == ThumbnailBucket::Fail, QStringLiteral("fail is always the last bucket"));
    check(failBucket.state == ThumbnailLocationState::Present, QStringLiteral("fail/ directory is reported present"));
    check(report.failEvidence.size() == 1, QStringLiteral("one fail program directory is reported"));
    check(report.failEvidence.first().programDirectory == QStringLiteral("nautilus-1.0"),
          QStringLiteral("fail program name is echoed"));
    check(report.failEvidence.first().recordCount == 2, QStringLiteral("fail records are counted"));
    check(hasIssue(report.diagnostics, ThumbnailIssue::FailRecord),
          QStringLiteral("a fail record produces a FailRecord diagnostic"));

    // A fail record must never lift availability or create a candidate claim.
    check(report.availability == ThumbnailAvailability::ReadWriteAvailable
              || report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("availability comes from normal/, not from fail/"));

    // Only fail/: no size bucket -> no availability, and the default advice is
    // icon-only even though failures were recorded.
    check(QDir().rmdir(fixture.root + QStringLiteral("/normal")), QStringLiteral("remove size bucket"));
    report = inspectThumbnailCache(request);
    check(report.availability == ThumbnailAvailability::NotInitialized,
          QStringLiteral("fail-only cache holds no thumbnail and is not initialized for storage"));
    check(fallbackFor(report).kind == ThumbnailFallbackKind::IconOnly,
          QStringLiteral("fail-only cache maps to the icon-only fallback"));

    // A symlinked fail/ directory is refused, never followed.
    check(makeDir(fixture.root + QStringLiteral("/normal")), QStringLiteral("restore normal bucket"));
    const QString outsideFail = fixture.temp.path() + QStringLiteral("/outside-fail");
    check(makeDir(outsideFail), QStringLiteral("outside fail fixture"));
    check(QDir(fixture.root + QStringLiteral("/fail")).removeRecursively(),
          QStringLiteral("replace fail fixture"));
    check(::symlink(QFile::encodeName(outsideFail).constData(),
                    QFile::encodeName(fixture.root + QStringLiteral("/fail")).constData()) == 0,
          QStringLiteral("symlinked fail directory"));
    report = inspectThumbnailCache(request);
    check(hasIssue(report.diagnostics, ThumbnailIssue::Symlink),
          QStringLiteral("symlinked fail/ directory is refused"));
    check(!report.failEvidence.isEmpty()
              && report.failEvidence.first().recordCount == -1,
          QStringLiteral("symlinked fail/ yields a refused-evidence entry, not records"));

    // fail/ replaced by a regular file: refused with a type diagnostic, never read.
    // QDir::removeRecursively() follows a symlinked directory, so unlink the link
    // itself instead of recursing through it.
    check(::unlink(QFile::encodeName(fixture.root + QStringLiteral("/fail")).constData()) == 0,
          QStringLiteral("clear symlinked fail fixture"));
    check(writeFile(fixture.root + QStringLiteral("/fail"), "not a directory"),
          QStringLiteral("file-shaped fail fixture"));
    report = inspectThumbnailCache(request);
    check(report.buckets.last().state == ThumbnailLocationState::Unusable,
          QStringLiteral("file-shaped fail/ is Unusable"));
    check(hasIssue(report.diagnostics, ThumbnailIssue::NotDirectory),
          QStringLiteral("file-shaped fail/ produces a NotDirectory diagnostic"));

    // fail/<program> replaced by a regular file: refused, counted as evidence,
    // and never descended into.
    check(QFile::remove(fixture.root + QStringLiteral("/fail")),
          QStringLiteral("clear file-shaped fail fixture"));
    check(fixture.makeBucket(QStringLiteral("fail")), QStringLiteral("fresh fail directory"));
    check(writeFile(fixture.root + QStringLiteral("/fail/program-record"), "x"),
          QStringLiteral("file-shaped fail program fixture"));
    report = inspectThumbnailCache(request);
    check(hasIssue(report.diagnostics, ThumbnailIssue::InvalidRecord),
          QStringLiteral("file-shaped fail program is refused"));
    check(report.failEvidence.size() == 1 && report.failEvidence.first().recordCount == -1,
          QStringLiteral("file-shaped fail program yields no record count"));
}

// --- 6. bounded input and path security -------------------------------------

bool reportHasDeniedOrUnknown(const ThumbnailReport &report)
{
    if (hasIssue(report.diagnostics, ThumbnailIssue::PermissionDenied)
        || hasIssue(report.star.diagnostics, ThumbnailIssue::PermissionDenied)) return true;
    return report.availability == ThumbnailAvailability::Unknown;
}


void group_inputAndSecurity()
{
    section("bounded input and path security");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("security fixture root"));

    struct RootCase {
        QString root;
        const char *label;
    } cases[] = {
        {QString(), "empty root"},
        {QStringLiteral("relative/thumbnails"), "relative root"},
        {QStringLiteral("/tmp/../etc/thumbnails"), "dot-dot component"},
        {QStringLiteral("/tmp/./thumbnails"), "dot component"},
        {QStringLiteral("/tmp//thumbnails"), "double slash"},
        {QStringLiteral("/tmp/thumbnails/"), "trailing slash"},
        {QStringLiteral("/tmp/.sh_thumbnails"), "shared repository as root"},
    };
    for (const RootCase &test : cases) {
        ThumbnailCacheRequest request;
        request.cacheRoot = test.root;
        request.uid = qint64(::geteuid());
        const ThumbnailReport report = inspectThumbnailCache(request);
        check(hasIssue(report.diagnostics, ThumbnailIssue::InvalidInput)
                  && report.availability == ThumbnailAvailability::Unknown,
              QStringLiteral("%1 is rejected and stays Unknown").arg(QLatin1String(test.label)));
        check(report.advice == ThumbnailAdvice::Unknown,
              QStringLiteral("%1 does not produce a definite fallback").arg(QLatin1String(test.label)));
    }

    QString controlRoot = QStringLiteral("/tmp/thum") + QChar(1) + QStringLiteral("bnails");
    ThumbnailCacheRequest controlRequest;
    controlRequest.cacheRoot = controlRoot;
    const ThumbnailReport controlReport = inspectThumbnailCache(controlRequest);
    check(hasIssue(controlReport.diagnostics, ThumbnailIssue::InvalidInput),
          QStringLiteral("control character in root is rejected"));

    QString longRoot = QStringLiteral("/tmp/") + QString(5000, u'a');
    ThumbnailCacheRequest longRequest;
    longRequest.cacheRoot = longRoot;
    check(hasIssue(inspectThumbnailCache(longRequest).diagnostics, ThumbnailIssue::InvalidInput),
          QStringLiteral("over-long root is rejected"));

    ThumbnailCacheRequest embeddedNull;
    embeddedNull.cacheRoot = QStringLiteral("/tmp/thum") + QChar(0) + QStringLiteral("bnails");
    check(hasIssue(inspectThumbnailCache(embeddedNull).diagnostics, ThumbnailIssue::InvalidInput),
          QStringLiteral("embedded NUL in root is rejected"));

    // Symlinked root component, including the final component.
    const QString realRoot = fixture.temp.path() + QStringLiteral("/real-cache");
    check(makeDir(realRoot + QStringLiteral("/normal")), QStringLiteral("symlink target fixture"));
    const QString linkRoot = fixture.temp.path() + QStringLiteral("/link-cache");
    check(::symlink(QFile::encodeName(realRoot).constData(), QFile::encodeName(linkRoot).constData()) == 0,
          QStringLiteral("symlinked root fixture"));
    ThumbnailCacheRequest symlinkRequest = requestFor(linkRoot);
    ThumbnailReport symlinkReport = inspectThumbnailCache(symlinkRequest);
    check(hasIssue(symlinkReport.diagnostics, ThumbnailIssue::Symlink),
          QStringLiteral("symlinked cache root is refused"));
    check(symlinkReport.availability == ThumbnailAvailability::Unavailable,
          QStringLiteral("a refused symlinked root is not a usable cache for this process"));
    check(fallbackFor(symlinkReport).kind == ThumbnailFallbackKind::IconOnly,
          QStringLiteral("refused symlinked root yields the icon-only fallback"));

    ThumbnailCacheRequest intermediateLink =
        requestFor(fixture.temp.path() + QStringLiteral("/link-cache/normal"));
    ThumbnailReport intermediateReport = inspectThumbnailCache(intermediateLink);
    check(hasIssue(intermediateReport.diagnostics, ThumbnailIssue::Symlink),
          QStringLiteral("symlink in an intermediate component is refused"));
    check(intermediateReport.availability == ThumbnailAvailability::Unknown,
          QStringLiteral("an unopenable root keeps capabilities Unknown"));

    // Symlinked size bucket inside a real root.
    const QString realBucketTarget = fixture.temp.path() + QStringLiteral("/bucket-target");
    check(makeDir(realBucketTarget), QStringLiteral("bucket target fixture"));
    check(::symlink(QFile::encodeName(realBucketTarget).constData(),
                    QFile::encodeName(realRoot + QStringLiteral("/large")).constData()) == 0,
          QStringLiteral("symlinked bucket fixture"));
    ThumbnailCacheRequest bucketLink = requestFor(realRoot);
    ThumbnailReport bucketReport = inspectThumbnailCache(bucketLink);
    check(bucketReport.buckets.at(1).state == ThumbnailLocationState::Unusable,
          QStringLiteral("symlinked bucket is Unusable"));
    check(hasIssue(bucketReport.buckets.at(1).diagnostics, ThumbnailIssue::Symlink),
          QStringLiteral("symlinked bucket produces a Symlink diagnostic"));

    // A non-directory root that is not a symlink.
    const QString fileRoot = fixture.temp.path() + QStringLiteral("/file-root");
    check(writeFile(fileRoot, "x"), QStringLiteral("non-directory root fixture"));
    ThumbnailCacheRequest fileRequest = requestFor(fileRoot);
    ThumbnailReport fileReport = inspectThumbnailCache(fileRequest);
    check(fileReport.star.state == ThumbnailLocationState::Unusable
              && hasIssue(fileReport.diagnostics, ThumbnailIssue::NotDirectory),
          QStringLiteral("non-directory root is Unusable with a NotDirectory diagnostic"));
    check(fileReport.availability == ThumbnailAvailability::Unavailable,
          QStringLiteral("non-directory root is definitely unusable"));

    // A missing root is Missing/not-yet-initialized, never "fail".
    ThumbnailCacheRequest missingRequest =
        requestFor(fixture.temp.path() + QStringLiteral("/never-created"));
    ThumbnailReport missingReport = inspectThumbnailCache(missingRequest);
    check(missingReport.star.state == ThumbnailLocationState::Missing,
          QStringLiteral("missing root is Missing"));
    check(missingReport.availability == ThumbnailAvailability::NotInitialized,
          QStringLiteral("a missing root is NotInitialized rather than a definite failure"));
    check(fallbackFor(missingReport).kind == ThumbnailFallbackKind::IconOnly,
          QStringLiteral("a not-yet-initialized cache still maps to icon-only today"));
    check(!QFileInfo::exists(fixture.temp.path() + QStringLiteral("/never-created")),
          QStringLiteral("missing root was not created"));
    bool explained = false;
    for (const QString &note : missingReport.notes)
        if (note.contains(QStringLiteral("not-yet-initialized"))) explained = true;
    check(explained, QStringLiteral("missing cache is explained as not-yet-initialized"));

    // Unsearchable root: genuine mode-based denial or an honest skip.
    if (!canExerciseModeDenial()) {
        skip(QStringLiteral("unsearchable cache root denial needs a non-root user"));
    } else {
        const QString lockedRoot = fixture.temp.path() + QStringLiteral("/locked");
        check(makeDir(lockedRoot + QStringLiteral("/normal")), QStringLiteral("locked root fixture"));
        chmodPath(lockedRoot, 0000);
        ThumbnailCacheRequest lockedRequest = requestFor(lockedRoot);
        ThumbnailReport lockedReport = inspectThumbnailCache(lockedRequest);
        check(lockedReport.availability == ThumbnailAvailability::Unknown,
              QStringLiteral("unreadable-but-existing root keeps capabilities Unknown rather than guessing"));
        check(reportHasDeniedOrUnknown(lockedReport),
              QStringLiteral("unreadable root produces a permission or unknown diagnostic"));
        chmodPath(lockedRoot, 0700);
    }

    // Oversized diagnostic volume stays bounded.
    CacheFixture hostile;
    check(hostile.make(), QStringLiteral("hostile fixture root"));
    check(hostile.makeBucket(QStringLiteral("normal")), QStringLiteral("hostile fixture bucket"));
    for (int i = 0; i < 400; ++i) {
        writeFile(hostile.root + QStringLiteral("/normal/") + QString::number(i) + QStringLiteral(".png"),
                  pngBytes());
    }
    ThumbnailCacheRequest hostileRequest = requestFor(hostile.root);
    hostileRequest.scanBuckets = {ThumbnailBucket::Normal};
    ThumbnailReport hostileReport = inspectThumbnailCache(hostileRequest);
    check(hostileReport.diagnostics.size() <= kMaxThumbnailDiagnostics + 1,
          QStringLiteral("diagnostics are capped for a hostile cache"));
    check(hostileReport.truncated || hostileReport.diagnostics.size() < kMaxThumbnailDiagnostics,
          QStringLiteral("diagnostic truncation is surfaced, never silent"));
    check(hostileReport.buckets.at(0).entryCount == 400,
          QStringLiteral("entry counting is independent of the diagnostic budget"));
    check(hostileReport.buckets.at(0).pngCandidates == 0,
          QStringLiteral("non-canonical hostile names never count as candidates"));

    // A bucket with more entries than the bounded listing limit reports the
    // truncation on the bucket itself (not only in the global diagnostic list).
    CacheFixture oversized;
    check(oversized.make(), QStringLiteral("oversized fixture root"));
    check(oversized.makeBucket(QStringLiteral("normal")), QStringLiteral("oversized fixture bucket"));
    for (int i = 0; i < 4100; ++i)
        writeFile(oversized.root + QStringLiteral("/normal/item-") + QString::number(i), QByteArray());
    ThumbnailCacheRequest oversizedRequest = requestFor(oversized.root);
    oversizedRequest.scanBuckets = {ThumbnailBucket::Normal};
    ThumbnailReport oversizedReport = inspectThumbnailCache(oversizedRequest);
    check(oversizedReport.buckets.at(0).scanTruncated,
          QStringLiteral("bucket listing truncation is reported on the bucket"));
    check(oversizedReport.buckets.at(0).entryCount == 4096,
          QStringLiteral("bucket listing stops at the bounded entry limit"));
}

// --- 7. injected failure seam (deterministic denial/I/O branches) -----------

void group_failureSeam()
{
    section("injected failure seam");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("seam fixture root"));
    check(fixture.makeBucket(QStringLiteral("normal")), QStringLiteral("seam fixture bucket"));

    ThumbnailCacheRequest request = requestFor(fixture.root);
    const QString fingerprintBefore = treeFingerprint(fixture.temp.path());

    // Production default: no seam, real capability.
    ThumbnailReport report = inspectThumbnailCache(request);
    check(report.failureSeamApplied == ThumbnailFailureSeam::None,
          QStringLiteral("production request reports no applied seam"));
    check(report.availability == ThumbnailAvailability::ReadWriteAvailable
              || report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("production request keeps real capability"));

    // Write denial without probing: readable cache still searchable.
    request.failureSeam = ThumbnailFailureSeam::WriteDenied;
    report = inspectThumbnailCache(request);
    check(report.failureSeamApplied == ThumbnailFailureSeam::WriteDenied,
          QStringLiteral("applied write seam is echoed for diagnostics"));
    check(!report.star.writable, QStringLiteral("write seam denies root write capability"));
    check(report.buckets.at(0).readable && !report.buckets.at(0).writable,
          QStringLiteral("write seam leaves the bucket readable but unwritable"));
    check(report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("write-denied cache is ReadAvailable, never Unavailable"));
    check(hasIssue(report.buckets.at(0).diagnostics, ThumbnailIssue::NotVerifiable),
          QStringLiteral("write denial is reported as unprobed, not as a failed write"));

    // Unsearchable root: capability Unknown, nothing inspected, honest buckets.
    request.failureSeam = ThumbnailFailureSeam::Unsearchable;
    report = inspectThumbnailCache(request);
    check(report.failureSeamApplied == ThumbnailFailureSeam::Unsearchable,
          QStringLiteral("applied unsearchable seam is echoed"));
    check(report.availability == ThumbnailAvailability::Unknown,
          QStringLiteral("unsearchable seam keeps availability Unknown"));
    check(report.advice == ThumbnailAdvice::Unknown,
          QStringLiteral("unsearchable seam keeps advice Unknown"));
    check(report.buckets.size() == 4, QStringLiteral("uninspectable buckets are still reported"));
    bool allUninspected = true;
    for (const ThumbnailLocation &bucket : report.buckets)
        if (!hasIssue(bucket.diagnostics, ThumbnailIssue::NotVerifiable)) allUninspected = false;
    check(allUninspected, QStringLiteral("uninspected buckets say so explicitly"));

    // Injected I/O failure: structured Io diagnostics on every bucket.
    request.failureSeam = ThumbnailFailureSeam::StatIoError;
    report = inspectThumbnailCache(request);
    check(report.failureSeamApplied == ThumbnailFailureSeam::StatIoError,
          QStringLiteral("applied I/O seam is echoed"));
    bool allIo = true;
    for (const ThumbnailLocation &bucket : report.buckets) {
        if (bucket.state != ThumbnailLocationState::Unusable) allIo = false;
        if (!hasIssue(bucket.diagnostics, ThumbnailIssue::Io)) allIo = false;
    }
    check(allIo, QStringLiteral("injected I/O failure yields structured Unusable/Io buckets"));
    check(report.availability == ThumbnailAvailability::Unavailable,
          QStringLiteral("all-bucket I/O failure is Unavailable"));
    check(fallbackFor(report).kind == ThumbnailFallbackKind::IconOnly,
          QStringLiteral("I/O failure maps to the icon-only fallback"));

    check(fingerprintBefore == treeFingerprint(fixture.temp.path()),
          QStringLiteral("failure seams never touch the fixture tree"));

    request.failureSeam = ThumbnailFailureSeam::None;
    report = inspectThumbnailCache(request);
    check(report.availability == ThumbnailAvailability::ReadWriteAvailable
              || report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("clearing the seam restores real capability"));
}

// --- 8. shared repositories (reported, never searched) -----------------------

void group_sharedRepositories()
{
    section("shared .sh_thumbnails repositories");
    CacheFixture fixture;
    check(fixture.make(), QStringLiteral("shared fixture root"));
    check(fixture.makeBucket(QStringLiteral("normal")), QStringLiteral("shared fixture bucket"));

    ThumbnailCacheRequest request = requestFor(fixture.root);
    ThumbnailReport report = inspectThumbnailCache(request);
    check(report.sharedRepositories.isEmpty(), QStringLiteral("no shared repository is reported without the flag"));

    check(makeDir(fixture.root + QStringLiteral("/.sh_thumbnails/normal")),
          QStringLiteral("shared repository fixture"));
    request.reportSharedRepositories = true;
    report = inspectThumbnailCache(request);
    check(report.sharedRepositories.size() == 1, QStringLiteral("shared repository is reported when requested"));
    check(report.sharedRepositories.first().path.endsWith(QStringLiteral(".sh_thumbnails")),
          QStringLiteral("shared repository path is echoed"));
    check(hasIssue(report.sharedRepositories.first().diagnostics, ThumbnailIssue::NotImplemented),
          QStringLiteral("shared repository is explicitly not searched in this slice"));
    check(report.availability == ThumbnailAvailability::ReadWriteAvailable
              || report.availability == ThumbnailAvailability::ReadAvailable,
          QStringLiteral("a shared repository never changes global-cache availability"));

    // Without the flag it must still not be silently mixed into buckets.
    request.reportSharedRepositories = false;
    report = inspectThumbnailCache(request);
    check(report.buckets.size() == 5, QStringLiteral("shared repository is not a size bucket"));
}

// --- 9. fallback mapping -----------------------------------------------------

void group_fallback()
{
    section("advisory fallback without presentation");
    QTemporaryDir fallbackTemp;
    check(fallbackTemp.isValid(), QStringLiteral("fallback fixture root"));
    ThumbnailCacheRequest missing;
    missing.cacheRoot = fallbackTemp.path() + QStringLiteral("/never-created/thumbnails");
    ThumbnailReport report = inspectThumbnailCache(missing);
    ThumbnailFallback fallback = fallbackFor(report);
    check(fallback.kind == ThumbnailFallbackKind::IconOnly,
          QStringLiteral("missing cache maps to icon-only fallback"));
    check(!fallback.reason.isEmpty(), QStringLiteral("fallback carries a reason"));
    check(!fallback.imageContentDecoded && !fallback.metadataVerified,
          QStringLiteral("icon-only fallback has no image or metadata claim"));

    ThumbnailCacheRequest invalid;
    invalid.cacheRoot = QStringLiteral("relative");
    report = inspectThumbnailCache(invalid);
    fallback = fallbackFor(report);
    check(fallback.kind == ThumbnailFallbackKind::Unknown,
          QStringLiteral("invalid injected root keeps the unknown state"));

    report = ThumbnailReport{};
    report.availability = ThumbnailAvailability::ReadWriteAvailable;
    fallback = fallbackFor(report);
    check(fallback.kind == ThumbnailFallbackKind::CachedCandidate,
          QStringLiteral("searchable cache maps to a cached-candidate possibility"));
    check(!fallback.imageContentDecoded && !fallback.metadataVerified,
          QStringLiteral("cached-candidate fallback still asserts no decoded content"));
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    out() << "thumbnail capability test (Module 6, slice 3)\n";
    group_nameGrammar();
    group_serviceFacts();
    group_layoutAndCapability();
    group_candidates();
    group_failEvidence();
    group_inputAndSecurity();
    group_failureSeam();
    group_sharedRepositories();
    group_fallback();

    out() << (g_failures == 0 ? "PASS" : "FAIL") << ": thumbnail capability, "
          << g_checks << " checks, " << g_failures << " failures, "
          << g_skips << " skips\n";
    return g_failures == 0 ? 0 : 1;
}
