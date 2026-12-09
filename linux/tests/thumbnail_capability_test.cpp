// Copyright (c) Files Community. Licensed under the MIT License.
#include "../src/integrations/thumbnail_capability.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <sys/stat.h>
#include <unistd.h>

using namespace files::integrations;
namespace {
int failures = 0;
int skips = 0;
void check(bool ok, const char *message) { if (!ok) { ++failures; QTextStream(stderr) << "FAIL: " << message << '\n'; } }
bool has(const ThumbnailLocation &location, ThumbnailIssue issue) {
    for (const auto &d : location.diagnostics) if (d.issue == issue && !d.path.isEmpty() && !d.detail.isEmpty()) return true;
    return false;
}
void mkdir(const QString &path) { check(QDir().mkpath(path), "create fixture directory"); }
void write(const QString &path, const QByteArray &data) {
    QFile file(path); check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "create fixture file");
}
void chmodPath(const QString &path, mode_t mode) { check(::chmod(QFile::encodeName(path).constData(), mode) == 0, "chmod fixture"); }
QStringList snapshot(const QString &root) {
    QStringList result;
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next(); struct stat st {};
        check(::lstat(QFile::encodeName(path).constData(), &st) == 0, "snapshot lstat");
        result << path.mid(root.size()) + ':' + QString::number(st.st_mode) + ':' + QString::number(st.st_size)
                  + ':' + QString::number(st.st_mtim.tv_sec) + ':' + QString::number(st.st_mtim.tv_nsec);
        if (S_ISREG(st.st_mode)) { QFile f(path); check(f.open(QIODevice::ReadOnly), "snapshot read"); result << QString::fromLatin1(f.readAll().toHex()); }
    }
    result.sort(); return result;
}
}
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp; check(tmp.isValid(), "temporary directory");
    const QString base = tmp.path(), cache = base + "/cache", thumbs = cache + "/thumbnails";
    auto r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown);
    check(r.cacheRoot.state == ThumbnailLocationState::Missing && has(r.cacheRoot, ThumbnailIssue::Missing), "missing cache root");
    check(r.thumbnails.state == ThumbnailLocationState::NotChecked && r.normal.state == ThumbnailLocationState::NotChecked, "missing ancestor not inferred child");
    check(!QFile::exists(cache), "missing root not created");
    mkdir(cache);
    r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unavailable);
    check(r.cacheRoot.state == ThumbnailLocationState::Present && r.thumbnails.state == ThumbnailLocationState::Missing, "uninitialized cache");
    check(!QFile::exists(thumbs), "thumbnail folder not created");
    mkdir(thumbs + "/normal"); mkdir(thumbs + "/large"); mkdir(thumbs + "/x-large"); mkdir(thumbs + "/xx-large"); mkdir(thumbs + "/fail/provider-1");
    write(thumbs + "/normal/00000000000000000000000000000000.png", "not a PNG");
    write(thumbs + "/fail/provider-1/00000000000000000000000000000000.png", "failure record");
    const QStringList before = snapshot(base);
    for (auto observation : {ThumbnailServiceObservation::Unknown, ThumbnailServiceObservation::Available, ThumbnailServiceObservation::Unavailable}) {
        r = inspectThumbnailCapability(cache, observation);
        check(r.service == observation && r.serviceObservationValid, "service is supplied observation");
        check(r.thumbnails.state == ThumbnailLocationState::Present && r.normal.state == ThumbnailLocationState::Present &&
              r.large.state == ThumbnailLocationState::Present && r.xLarge.state == ThumbnailLocationState::Present &&
              r.xxLarge.state == ThumbnailLocationState::Present && r.fail.state == ThumbnailLocationState::Present, "all bucket locations");
        check(r.normal.read == ThumbnailAccess::Yes && r.normal.search == ThumbnailAccess::Yes, "read and search reported independently");
        check(r.itemStatus == ThumbnailReport::ItemStatus::Unknown && r.fallback == ThumbnailReport::Fallback::IconOnlyThumbnailUnverified, "no successful thumbnail claim");
    }
    r = inspectThumbnailCapability(cache, static_cast<ThumbnailServiceObservation>(999));
    check(!r.serviceObservationValid && r.service == ThumbnailServiceObservation::Unknown, "invalid service observation fails closed");
    check(snapshot(base) == before, "detector leaves fixture contents and metadata unchanged");
    chmodPath(thumbs + "/normal", 0500);
    r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unavailable);
    if (::geteuid() == 0 || r.normal.write == ThumbnailAccess::Yes) { ++skips; QTextStream(stdout) << "SKIP: fixture mode denial bypassed by privileges\n"; }
    else check(r.normal.read == ThumbnailAccess::Yes && r.normal.search == ThumbnailAccess::Yes && r.normal.write == ThumbnailAccess::No && has(r.normal, ThumbnailIssue::PermissionDenied), "readable unwritable bucket");
    chmodPath(thumbs + "/normal", 0700);
    chmodPath(cache, 0500);
    r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown);
    if (::geteuid() != 0 && r.cacheRoot.write != ThumbnailAccess::Yes)
        check(r.cacheRoot.write == ThumbnailAccess::No && r.normal.read == ThumbnailAccess::Yes, "unwritable root does not suppress readable bucket");
    chmodPath(cache, 0700);
    check(QDir().rmdir(thumbs + "/large"), "remove bucket"); write(thumbs + "/large", "file");
    r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown);
    check(r.large.state == ThumbnailLocationState::Unavailable && has(r.large, ThumbnailIssue::NotDirectory), "non-directory bucket");
    check(r.normal.state == ThumbnailLocationState::Present, "one bad bucket does not suppress others");
    check(QDir().rmdir(thumbs + "/x-large"), "remove x-large");
    r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown);
    check(r.xLarge.state == ThumbnailLocationState::Missing && has(r.xLarge, ThumbnailIssue::Missing), "missing bucket diagnostic");
    write(base + "/file", "x");
    check(has(inspectThumbnailCapability(base + "/file", ThumbnailServiceObservation::Unknown).cacheRoot, ThumbnailIssue::NotDirectory), "non-directory root");
    const QStringList bad{QString(), QStringLiteral("relative"), base + "/../escape", base + "//cache", base + "/./cache", base + "/cache/", QString(4097, 'x'), base + '/' + QString(256, 'a'), base + QChar(0) + "/cache"};
    for (const auto &path : bad) {
        r = inspectThumbnailCapability(path, ThumbnailServiceObservation::Unknown);
        // Empty path is a valid diagnostic path even though it contains no characters.
        check(r.cacheRoot.state == ThumbnailLocationState::Unavailable && !r.cacheRoot.diagnostics.isEmpty() && r.cacheRoot.diagnostics[0].issue == ThumbnailIssue::InvalidPath, "invalid root rejected");
        check(r.thumbnails.state == ThumbnailLocationState::NotChecked, "invalid root has no child probes");
    }
    mkdir(base + "/outside");
    check(::symlink(QFile::encodeName(base + "/outside").constData(), QFile::encodeName(base + "/link").constData()) == 0, "root symlink fixture");
    check(has(inspectThumbnailCapability(base + "/link/child", ThumbnailServiceObservation::Unknown).cacheRoot, ThumbnailIssue::Symlink), "intermediate root symlink rejected");
    check(::symlink(QFile::encodeName(base + "/outside").constData(), QFile::encodeName(thumbs + "/x-large").constData()) == 0, "bucket symlink fixture");
    check(has(inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown).xLarge, ThumbnailIssue::Symlink), "bucket symlink rejected");
    check(QFile::remove(thumbs + "/x-large"), "remove bucket symlink");
    check(::symlink("missing", QFile::encodeName(thumbs + "/x-large").constData()) == 0, "dangling symlink fixture");
    check(has(inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown).xLarge, ThumbnailIssue::Symlink), "dangling symlink rejected");
    chmodPath(thumbs, 0000);
    r = inspectThumbnailCapability(cache, ThumbnailServiceObservation::Unknown);
    if (::geteuid() == 0 || r.thumbnails.search == ThumbnailAccess::Yes) { ++skips; QTextStream(stdout) << "SKIP: search denial bypassed by privileges\n"; }
    else check(r.thumbnails.search == ThumbnailAccess::No && has(r.normal, ThumbnailIssue::PermissionDenied), "search denial with diagnostic");
    chmodPath(thumbs, 0700);
    QTextStream(stdout) << (failures ? "FAIL" : "PASS") << ": thumbnail capability, " << failures << " failures, " << skips << " skips\n";
    return failures ? 1 : 0;
}
