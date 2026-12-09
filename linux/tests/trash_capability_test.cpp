// Copyright (c) Files Community. Licensed under the MIT License.
#include "../src/integrations/trash_capability.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <sys/stat.h>
#include <unistd.h>

using namespace files::integrations;
namespace {
int failures = 0;
void check(bool ok, const char *name) { if (!ok) { QTextStream(stderr) << "FAIL: " << name << '\n'; ++failures; } }
bool has(const QVector<TrashDiagnostic> &ds, TrashIssue i) { for (const auto &d : ds) if (d.issue == i && !d.detail.isEmpty()) return true; return false; }
bool write(const QString &path, const QByteArray &data) { QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(data) == data.size(); }
void layout(const QString &path) { check(QDir().mkpath(path + "/files") && QDir().mkpath(path + "/info"), "fixture layout"); }
void mode(const QString &path, mode_t m) { check(::chmod(QFile::encodeName(path).constData(), m) == 0, "chmod fixture"); }
}
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    check(tmp.isValid(), "temporary fixture");
    QString base = tmp.path(), data = base + "/data", top = base + "/mount";
    check(QDir().mkpath(data) && QDir().mkpath(top), "fixture roots");
    quint32 uid = quint32(::geteuid());
    TrashRequest req{data, uid, {}};
    auto report = inspectTrash(req);
    check(report.home.state == TrashState::Missing && report.home.creationCandidate, "missing home, creatable hint");
    check(!QFile::exists(data + "/Trash"), "inspection did not create home Trash");
    layout(data + "/Trash");
    report = inspectTrash(req);
    check(report.home.state == TrashState::Available, "usable home layout");
    mode(data + "/Trash/info", 0500);
    report = inspectTrash(req);
    if (::geteuid() != 0) check(report.home.state == TrashState::Unavailable && has(report.home.diagnostics, TrashIssue::PermissionDenied), "unwritable info diagnostic");
    mode(data + "/Trash/info", 0700);
    mode(data + "/Trash/files", 0777);
    report = inspectTrash(req);
    check(has(report.home.diagnostics, TrashIssue::UnsafePermissions), "unsafe permissions rejected");
    mode(data + "/Trash/files", 0700);
    check(QDir().rmdir(data + "/Trash/files"), "remove fixture subdir");
    report = inspectTrash(req);
    check(report.home.state == TrashState::Unavailable && has(report.home.diagnostics, TrashIssue::Missing), "missing files directory");
    check(QDir().mkpath(data + "/Trash/files"), "restore fixture subdir");
    TrashItem item{top + "/sample", top, Knowledge::No,
                   {Knowledge::Yes, Knowledge::Yes, Knowledge::No},
                   {Knowledge::No, Knowledge::No, Knowledge::Yes}};
    req.items = {item};
    report = inspectTrash(req);
    auto r = report.items[0];
    check(has(r.diagnostics, TrashIssue::CrossDevice) && has(r.diagnostics, TrashIssue::ReadOnly) && has(r.diagnostics, TrashIssue::Full) && has(r.diagnostics, TrashIssue::FsckUnavailable), "per-item storage notes");
    check(r.shared.state == TrashState::Missing && r.privateRoot.state == TrashState::Missing && r.privateRoot.creationCandidate, "missing per-mount candidates");
    check(!QFile::exists(top + "/.Trash-" + QString::number(uid)), "no mount writes");
    check(QDir().mkpath(top + "/.Trash"), "shared fixture");
    layout(top + "/.Trash/" + QString::number(uid));
    layout(top + "/.Trash-" + QString::number(uid));
    report = inspectTrash(req); r = report.items[0];
    check(has(r.shared.diagnostics, TrashIssue::MissingStickyBit), "shared sticky required");
    check(r.privateRoot.state == TrashState::Available, "private fallback");
    mode(top + "/.Trash", 01777);
    report = inspectTrash(req); r = report.items[0];
    check(r.shared.state == TrashState::Available && r.privateRoot.state == TrashState::Available, "shared and private candidates");
    item.sameDeviceAsHome = Knowledge::Unknown; req.items = {item};
    check(has(inspectTrash(req).items[0].diagnostics, TrashIssue::StorageUnknown), "unknown device relationship is explicit");
    item.sameDeviceAsHome = Knowledge::Yes; req.items = {item};
    check(inspectTrash(req).items[0].shared.path.isEmpty(), "same device does not probe per-mount candidates");
    item.sameDeviceAsHome = Knowledge::No;
    TrashRequest wrongUid{data, uid + 1, {}};
    check(has(inspectTrash(wrongUid).home.diagnostics, TrashIssue::WrongOwner), "wrong owner rejected");
    item.path = top + "/../escape"; req.items = {item};
    check(has(inspectTrash(req).items[0].diagnostics, TrashIssue::InvalidInput), "traversal rejected");
    item.path = base + "/mount-other/file"; req.items = {item};
    check(has(inspectTrash(req).items[0].diagnostics, TrashIssue::InvalidInput), "prefix boundary rejected");
    check(::symlink(QFile::encodeName(data).constData(), QFile::encodeName(base + "/link").constData()) == 0, "symlink fixture");
    check(has(inspectTrash({base + "/link", uid, {}}).home.diagnostics, TrashIssue::Symlink), "symlink root rejected");
    check(has(inspectTrash({QStringLiteral("relative"), uid, {}}).home.diagnostics, TrashIssue::InvalidInput), "relative root rejected");
    check(write(base + "/not-directory", "x"), "non-directory fixture");
    check(has(inspectTrash({base + "/not-directory", uid, {}}).home.diagnostics, TrashIssue::NotDirectory), "non-directory root rejected");
    QString otherTop = base + "/other-mount";
    check(QDir().mkpath(otherTop), "other synthetic mount");
    check(::symlink(QFile::encodeName(top + "/.Trash").constData(), QFile::encodeName(otherTop + "/.Trash").constData()) == 0, "shared symlink fixture");
    item.path = otherTop + "/sample"; item.topDirectory = otherTop; req.items = {item};
    r = inspectTrash(req).items[0];
    check(has(r.shared.diagnostics, TrashIssue::Symlink) && r.privateRoot.creationCandidate, "shared symlink rejected and private considered");
    QString info = data + "/Trash/info/n.trashinfo";
    check(write(info, "[Trash Info]\nPath=/original/a%20b%25.txt\nDeletionDate=2026-12-09T15:16:17\n"), "info fixture write");
    auto result = readTrashInfo(data + "/Trash", "n");
    check(result.valid && result.originalPath == "/original/a b%.txt" && result.deletionDate == "2026-12-09T15:16:17", "info round trip");
    check(write(info, "[Trash Info]\nPath=dir/file%FF.txt\nDeletionDate=2024-02-29T00:00:00\n"), "relative bytes fixture");
    result = readTrashInfo(data + "/Trash", "n");
    check(result.valid && result.originalPath == QByteArray("dir/file\xff.txt", 13), "relative non-UTF8 bytes preserved");
    check(!readTrashInfo(data + "/Trash", "../n").valid, "name traversal rejected");
    check(write(info, "[Trash Info]\nPath=dir/%2e%2e/escape\nDeletionDate=2026-12-09T15:16:17\n"), "malicious fixture");
    check(has(readTrashInfo(data + "/Trash", "n").diagnostics, TrashIssue::InvalidInfo), "decoded traversal rejected");
    check(write(info, "[Trash Info]\nPath=/bad%XX\nDeletionDate=2026-12-09T00:00:00\n"), "invalid fixture");
    check(!readTrashInfo(data + "/Trash", "n").valid, "malformed percent encoding rejected");
    check(write(info, "[Trash Info]\nPath=/good\nDeletionDate=2026-02-30T00:00:00\n"), "invalid date fixture");
    check(!readTrashInfo(data + "/Trash", "n").valid, "invalid date rejected");
    check(write(info, "[Trash Info]\nPath=/a\nPath=/b\nDeletionDate=2026-12-09T15:16:17\n"), "duplicate fixture");
    check(!readTrashInfo(data + "/Trash", "n").valid, "duplicate keys rejected");
    check(write(info, "[Trash Info]\n[Other]\nPath=/a\nDeletionDate=2026-12-09T15:16:17\n"), "other group fixture");
    check(!readTrashInfo(data + "/Trash", "n").valid, "foreign group rejected");
    check(write(info, QByteArray(65537, 'x')), "oversize fixture");
    check(!readTrashInfo(data + "/Trash", "n").valid, "oversized info rejected");
    check(::symlink(QFile::encodeName(info).constData(), QFile::encodeName(data + "/Trash/info/s.trashinfo").constData()) == 0, "info symlink fixture");
    check(!readTrashInfo(data + "/Trash", "s").valid, "info symlink rejected");
    QTextStream(stdout) << (failures ? "FAIL" : "PASS") << ": trash capability, " << failures << " failures\n";
    return failures ? 1 : 0;
}
