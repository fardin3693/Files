// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 6, slices 1 and 4 — MIME/open-with
// capability detection plus desktop-entry root containment: MIME type
// validation, desktop file id validation, tool probing (xdg-mime / gio)
// against injected search paths, desktop entry reading, default-handler
// resolution from synthetic mimeapps.list + desktop-entry roots
// (docs/OMARCHY-MIME-OPEN-WITH-SLICE.md), and the descriptor-relative
// no-follow containment walk for every component of a desktop file id
// (docs/OMARCHY-MIME-CONTAINMENT-SLICE.md).
//
// Fixture policy: every fixture lives in a disposable QTemporaryDir created
// and removed per test. No test consults $HOME, XDG_* directories, the host's
// PATH, or any real mimeapps.list / desktop entry. Nothing is executed,
// installed, launched, or opened.

#include "../src/integrations/mime_open_with.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QTextStream>

#include <sys/stat.h>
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

// Writes a file under `root`, creating parent directories, with explicit permissions.
bool writeFile(const QString &root, const QString &relativePath, const QByteArray &contents, mode_t mode = 0644)
{
    const QString absolute = root + QLatin1Char('/') + relativePath;
    const QString parentDir = absolute.left(absolute.lastIndexOf(QLatin1Char('/')));
    if (!QDir().mkpath(parentDir))
        return false;
    QFile file(absolute);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(contents);
    file.close();
    return ::chmod(QFile::encodeName(absolute).constData(), mode) == 0;
}

QByteArray desktopEntry(const QByteArray &type,
                        const QByteArray &name,
                        const QByteArray &execLine = QByteArrayLiteral("Exec=editor %f"))
{
    QByteArray body = QByteArrayLiteral("[Desktop Entry]\nType=") + type + "\n";
    if (!name.isNull())
        body += QByteArrayLiteral("Name=") + name + "\n";
    if (!execLine.isNull())
        body += execLine + "\n";
    return body;
}

// ---------------------------------------------------------------------------
// Group 1 — MIME type validation
// ---------------------------------------------------------------------------

void testMimeTypeValidation()
{
    QString normalized;
    QString diagnostic;

    const QStringList valid = {
        QStringLiteral("text/plain"),
        QStringLiteral("IMAGE/PNG"),                    // case-insensitive
        QStringLiteral("x-scheme-handler/http"),
        QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document"),
        QStringLiteral("application/x-7z-compressed"),
        QStringLiteral("inode/directory"),
        QStringLiteral("text/x-c++"),
        QStringLiteral("a+b/c-d.e_f~g!h#i$j%k&l'm*n+o-p^q_r`s|t"),
    };
    for (const QString &mime : valid) {
        checkEqual(int(validateMimeType(mime, &normalized, &diagnostic)), int(MimeTypeError::None),
                   QStringLiteral("valid MIME type: %1").arg(mime));
    }

    checkEqual(validateMimeType(QStringLiteral("TEXT/Plain"), &normalized), MimeTypeError::None,
               QStringLiteral("mixed case validates"));
    checkEqual(normalized, QStringLiteral("text/plain"), QStringLiteral("normalizes to lowercase"));

    const struct { QString input; MimeTypeError expected; } invalid[] = {
        {QStringLiteral(""), MimeTypeError::Empty},
        {QStringLiteral("text"), MimeTypeError::MissingSeparator},
        {QStringLiteral("text/"), MimeTypeError::EmptySubtype},
        {QStringLiteral("/plain"), MimeTypeError::EmptyType},
        {QStringLiteral("a/b/c"), MimeTypeError::TooManySeparators},
        {QStringLiteral("text/pl ain"), MimeTypeError::InvalidCharacter},
        {QStringLiteral("text/plain; charset=utf-8"), MimeTypeError::InvalidCharacter},
        {QStringLiteral("text/pla(in)"), MimeTypeError::InvalidCharacter},
        {QStringLiteral("text/\u0041"), MimeTypeError::None}, // control-free sanity: 'A' is a tchar
        {QStringLiteral("ünïcödé/plain"), MimeTypeError::InvalidCharacter},
        {QStringLiteral("text/\x01plain"), MimeTypeError::InvalidCharacter},
        {QString(300, QLatin1Char('a')) + QStringLiteral("/plain"), MimeTypeError::TooLong},
        {QStringLiteral("text/") + QString(260, QLatin1Char('b')), MimeTypeError::TooLong},
    };
    for (const auto &row : invalid)
        checkEqual(int(validateMimeType(row.input, nullptr, &diagnostic)), int(row.expected),
                   QStringLiteral("MIME type %1 rejected").arg(row.input));
}

// ---------------------------------------------------------------------------
// Group 2 — desktop file ID validation
// ---------------------------------------------------------------------------

void testDesktopFileIdValidation()
{
    const QStringList valid = {
        QStringLiteral("org.gnome.TextEditor.desktop"),
        QStringLiteral("kde/org.kde.dolphin.desktop"),
        QStringLiteral("a.desktop"),
        QStringLiteral("A_B-C.d.desktop"),
        QStringLiteral("deep/nested/dir/app.desktop"),
    };
    for (const QString &id : valid)
        checkEqual(int(validateDesktopFileId(id)), int(DesktopIdError::None),
                   QStringLiteral("valid desktop id: %1").arg(id));

    const struct { QString input; DesktopIdError expected; } invalid[] = {
        {QStringLiteral(""), DesktopIdError::Empty},
        {QStringLiteral("/etc/passwd"), DesktopIdError::AbsolutePath},
        {QStringLiteral("../evil.desktop"), DesktopIdError::TraversalComponent},
        {QStringLiteral("dir/../../evil.desktop"), DesktopIdError::TraversalComponent},
        {QStringLiteral("./evil.desktop"), DesktopIdError::TraversalComponent},
        {QStringLiteral("a//b.desktop"), DesktopIdError::EmptyComponent},
        {QStringLiteral("dir/"), DesktopIdError::EmptyComponent},
        {QStringLiteral("foo.txt"), DesktopIdError::NotDesktopFile},
        {QStringLiteral(".desktop"), DesktopIdError::NotDesktopFile},
        {QStringLiteral("back\\slash.desktop"), DesktopIdError::InvalidCharacter},
        {QStringLiteral("has space.desktop"), DesktopIdError::InvalidCharacter},
        {QStringLiteral("semi;colon.desktop"), DesktopIdError::InvalidCharacter},
        {QStringLiteral("q\u0001q.desktop"), DesktopIdError::InvalidCharacter},
        {QString(600, QLatin1Char('a')) + QStringLiteral(".desktop"), DesktopIdError::TooLong},
        {QString(300, QLatin1Char('a')) + QStringLiteral("/b.desktop"), DesktopIdError::TooLong},
    };
    for (const auto &row : invalid)
        checkEqual(int(validateDesktopFileId(row.input)), int(row.expected),
                   QStringLiteral("desktop id rejected: %1").arg(row.input));
}

// ---------------------------------------------------------------------------
// Group 3 — tool probing (xdg-mime / gio)
// ---------------------------------------------------------------------------

void testToolProbing()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), QStringLiteral("fixture temp dir is valid"));
    const QString binDir = fixture.path() + QStringLiteral("/bin");
    const QString gioDir = fixture.path() + QStringLiteral("/gio-only");
    check(writeFile(fixture.path(), QStringLiteral("bin/xdg-mime"), QByteArrayLiteral("#!/bin/sh\nexit 0\n"), 0755),
          QStringLiteral("xdg-mime fixture written"));
    check(writeFile(fixture.path(), QStringLiteral("bin/gio"), QByteArrayLiteral("#!/bin/sh\nexit 0\n"), 0755),
          QStringLiteral("gio fixture written"));
    check(writeFile(fixture.path(), QStringLiteral("gio-only/gio"), QByteArrayLiteral("#!/bin/sh\nexit 0\n"), 0755),
          QStringLiteral("gio-only gio fixture written"));

    // 3a. both tools found in the first root; second root not needed.
    DesktopToolReport report = probeDesktopTools({binDir});
    check(report.xdgMime.found, QStringLiteral("xdg-mime found in injected bin dir"));
    check(report.gio.found, QStringLiteral("gio found in injected bin dir"));
    checkEqual(report.xdgMime.resolvedPath, binDir + QStringLiteral("/xdg-mime"),
               QStringLiteral("xdg-mime resolved to the injected path"));
    check(report.anyAvailable(), QStringLiteral("anyAvailable is true"));
    check(report.installHint.isEmpty(), QStringLiteral("no install hint when tools are available"));

    // 3b. missing tools -> advisory hint, never executed, never installed.
    check(QDir().mkpath(fixture.path() + QStringLiteral("/empty-dir")), QStringLiteral("empty dir created"));
    DesktopToolReport missing = probeDesktopTools({fixture.path() + QStringLiteral("/empty-dir")});
    check(!missing.xdgMime.found && !missing.gio.found, QStringLiteral("tools not found in empty root"));
    check(!missing.anyAvailable(), QStringLiteral("anyAvailable is false"));
    check(!missing.installHint.isEmpty(), QStringLiteral("advisory install hint present"));

    // 3c. precedence: first root wins for gio.
    DesktopToolReport ordered = probeDesktopTools({gioDir, binDir});
    checkEqual(ordered.gio.resolvedPath, gioDir + QStringLiteral("/gio"),
               QStringLiteral("earlier search root wins for gio"));

    // 3d. non-executable candidate is rejected with a diagnostic.
    QTemporaryDir noExec;
    check(noExec.isValid(), QStringLiteral("noExec fixture valid"));
    check(writeFile(noExec.path(), QStringLiteral("tool/xdg-mime"), QByteArrayLiteral("data"), 0644),
          QStringLiteral("non-executable xdg-mime written"));
    DesktopToolReport noExecReport = probeDesktopTools({noExec.path() + QStringLiteral("/tool")});
    check(!noExecReport.xdgMime.found, QStringLiteral("non-executable xdg-mime rejected"));
    check(noExecReport.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("execute")),
          QStringLiteral("diagnostic mentions the missing execute bit"));

    // 3e. a directory named like the tool is not a tool.
    QTemporaryDir dirNamed;
    check(dirNamed.isValid(), QStringLiteral("dirNamed fixture valid"));
    QDir(dirNamed.path()).mkpath(QStringLiteral("root/xdg-mime"));
    DesktopToolReport dirNamedReport = probeDesktopTools({dirNamed.path() + QStringLiteral("/root")});
    check(!dirNamedReport.xdgMime.found, QStringLiteral("directory named xdg-mime rejected"));

    // 3f. dangling symlink is rejected with a diagnostic.
    QTemporaryDir dangling;
    check(dangling.isValid(), QStringLiteral("dangling fixture valid"));
    QDir(dangling.path()).mkpath(QStringLiteral("root"));
    if (::symlink(QFile::encodeName(dangling.path() + QStringLiteral("/nowhere")).constData(),
                  QFile::encodeName(dangling.path() + QStringLiteral("/root/xdg-mime")).constData()) != 0)
        skip(QStringLiteral("symlink() unavailable; dangling symlink case not exercised"));
    DesktopToolReport danglingReport = probeDesktopTools({dangling.path() + QStringLiteral("/root")});
    check(!danglingReport.xdgMime.found, QStringLiteral("dangling symlink rejected"));
    check(danglingReport.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("dangling")),
          QStringLiteral("diagnostic mentions the dangling symlink"));

    // 3g. symlink to a real executable resolves.
    QTemporaryDir linked;
    check(linked.isValid(), QStringLiteral("linked fixture valid"));
    check(writeFile(linked.path(), QStringLiteral("real/gio"), QByteArrayLiteral("#!/bin/sh\n"), 0755),
          QStringLiteral("real gio written"));
    QDir(linked.path()).mkpath(QStringLiteral("link"));
    if (::symlink(QFile::encodeName(linked.path() + QStringLiteral("/real/gio")).constData(),
                  QFile::encodeName(linked.path() + QStringLiteral("/link/gio")).constData()) != 0)
        skip(QStringLiteral("symlink() unavailable; symlinked tool case not exercised"));
    DesktopToolReport linkedReport = probeDesktopTools({linked.path() + QStringLiteral("/link")});
    check(linkedReport.gio.found, QStringLiteral("symlinked gio resolves"));

    // 3h. relative roots are skipped with a diagnostic.
    DesktopToolReport relativeReport = probeDesktopTools({QStringLiteral("relative/dir")});
    check(relativeReport.searchedRoots.isEmpty(), QStringLiteral("relative root not searched"));
    check(relativeReport.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("non-absolute")),
          QStringLiteral("diagnostic explains the relative root was skipped"));

    // 3i. nonexistent root is a diagnostic, not a crash.
    DesktopToolReport missingRoot = probeDesktopTools({fixture.path() + QStringLiteral("/does-not-exist")});
    check(missingRoot.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("missing or not a directory")),
          QStringLiteral("diagnostic for missing root"));

    // 3j. empty root string is skipped with a diagnostic.
    DesktopToolReport emptyRoot = probeDesktopTools({QString()});
    check(emptyRoot.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("non-absolute")),
          QStringLiteral("diagnostic for empty root"));
}

// ---------------------------------------------------------------------------
// Fixture helpers for association resolution
// ---------------------------------------------------------------------------

struct ResolutionFixture {
    QTemporaryDir base;
    QString apps;   // desktop-entry root
    QString fileA;  // higher-precedence mimeapps.list
    QString fileB;  // lower-precedence mimeapps.list

    ResolutionFixture()
    {
        if (!base.isValid())
            return;
        apps = base.path() + QStringLiteral("/applications");
        QDir().mkpath(apps);
        fileA = base.path() + QStringLiteral("/a-mimeapps.list");
        fileB = base.path() + QStringLiteral("/b-mimeapps.list");
    }

    bool writeAppsFile(const QString &id, const QByteArray &contents)
    {
        return writeFile(apps, id, contents, 0644);
    }

    bool writeList(const QString &absolutePath, const QByteArray &contents)
    {
        const QString prefix = base.path() + QLatin1Char('/');
        if (!absolutePath.startsWith(prefix))
            return false;
        return writeFile(base.path(), absolutePath.mid(prefix.size()), contents, 0644);
    }

    MimeAssociationRoots roots(const QStringList &lists, const QStringList &entryRoots = {}) const
    {
        MimeAssociationRoots r;
        r.mimeAppsListFiles = lists;
        r.desktopEntryRoots = entryRoots.isEmpty() ? QStringList{apps} : entryRoots;
        return r;
    }
};

const QByteArray kEditorDesktop =
    "[Desktop Entry]\nType=Application\nName=Text Editor\nExec=text-editor %f\nIcon=accessories-text-editor\n";
const QByteArray kTerminalDesktop =
    "[Desktop Entry]\nType=Application\nName=Terminal\nExec=terminal --exec\n";

// ---------------------------------------------------------------------------
// Group 4 — desktop entry reading (direct API)
// ---------------------------------------------------------------------------

void testDesktopEntryReading()
{
    ResolutionFixture fixture;
    check(fixture.base.isValid(), QStringLiteral("resolution fixture valid"));
    check(fixture.writeAppsFile(QStringLiteral("editor.desktop"), kEditorDesktop), QStringLiteral("editor entry written"));

    // 4a. valid entry: fields parsed, Exec recorded raw (never expanded).
    DesktopEntryRead read = readDesktopEntry(QStringLiteral("editor.desktop"), {fixture.apps});
    checkEqual(int(read.kind), int(DesktopEntryReadKind::Found), QStringLiteral("valid entry resolves"));
    checkEqual(read.info.name, QStringLiteral("Text Editor"), QStringLiteral("Name parsed"));
    checkEqual(read.info.exec, QStringLiteral("text-editor %f"), QStringLiteral("Exec carried raw, field codes intact"));
    checkEqual(read.info.icon, QStringLiteral("accessories-text-editor"), QStringLiteral("Icon parsed"));
    check(!read.info.noDisplay, QStringLiteral("NoDisplay defaults to false"));
    checkEqual(read.info.path, fixture.apps + QStringLiteral("/editor.desktop"), QStringLiteral("path reported"));

    // 4b. Exec field codes are not expanded and nothing is launched.
    check(read.info.exec.contains(QStringLiteral("%f")), QStringLiteral("field codes preserved raw"));

    // 4c. Type != Application is malformed.
    check(fixture.writeAppsFile(QStringLiteral("link.desktop"), desktopEntry("Link", "A Link", QByteArray())),
          QStringLiteral("link entry written"));
    DesktopEntryRead linkRead = readDesktopEntry(QStringLiteral("link.desktop"), {fixture.apps});
    checkEqual(int(linkRead.kind), int(DesktopEntryReadKind::Malformed), QStringLiteral("Type=Link rejected"));

    // 4d. missing Name is malformed.
    check(fixture.writeAppsFile(QStringLiteral("noname.desktop"), desktopEntry("Application", QByteArray(), QByteArray())),
          QStringLiteral("noname entry written"));
    DesktopEntryRead noNameRead = readDesktopEntry(QStringLiteral("noname.desktop"), {fixture.apps});
    checkEqual(int(noNameRead.kind), int(DesktopEntryReadKind::Malformed), QStringLiteral("missing Name rejected"));

    // 4e. Hidden=true is treated as uninstalled, not as a broken file.
    check(fixture.writeAppsFile(QStringLiteral("hidden.desktop"),
              QByteArrayLiteral("[Desktop Entry]\nType=Application\nName=Hidden App\nHidden=true\n")),
          QStringLiteral("hidden entry written"));
    DesktopEntryRead hiddenRead = readDesktopEntry(QStringLiteral("hidden.desktop"), {fixture.apps});
    checkEqual(int(hiddenRead.kind), int(DesktopEntryReadKind::Hidden), QStringLiteral("Hidden=true reported"));

    // 4f. desktop id path traversal never opens files outside the root.
    DesktopEntryRead traversal = readDesktopEntry(QStringLiteral("../evil.desktop"), {fixture.apps});
    checkEqual(int(traversal.kind), int(DesktopEntryReadKind::Malformed), QStringLiteral("traversal id rejected"));
    check(traversal.diagnostic.contains(QStringLiteral("invalid desktop file id")),
          QStringLiteral("diagnostic explains the id rejection"));

    // 4g. symlink escaping the root is rejected.
    const QString outsideDir = fixture.base.path() + QStringLiteral("/outside");
    check(QDir().mkpath(outsideDir), QStringLiteral("outside dir created"));
    check(writeFile(outsideDir, QStringLiteral("evil.desktop"), kEditorDesktop, 0644),
          QStringLiteral("outside entry written"));
    if (::symlink(QFile::encodeName(outsideDir + QStringLiteral("/evil.desktop")).constData(),
                  QFile::encodeName(fixture.apps + QStringLiteral("/escape.desktop")).constData()) != 0)
        skip(QStringLiteral("symlink() unavailable; escaping symlink case not exercised"));
    DesktopEntryRead escapeRead = readDesktopEntry(QStringLiteral("escape.desktop"), {fixture.apps});
    checkEqual(int(escapeRead.kind), int(DesktopEntryReadKind::EscapedRoot),
               QStringLiteral("symlink escaping the root rejected"));

    // 4h. symlink that stays inside the root is fine.
    check(fixture.writeAppsFile(QStringLiteral("real/inner.desktop"), kEditorDesktop),
          QStringLiteral("inner entry written"));
    if (::symlink(QFile::encodeName(fixture.apps + QStringLiteral("/real/inner.desktop")).constData(),
                  QFile::encodeName(fixture.apps + QStringLiteral("/alias.desktop")).constData()) != 0)
        skip(QStringLiteral("symlink() unavailable; in-root symlink case not exercised"));
    DesktopEntryRead aliasRead = readDesktopEntry(QStringLiteral("alias.desktop"), {fixture.apps});
    checkEqual(int(aliasRead.kind), int(DesktopEntryReadKind::Found),
               QStringLiteral("symlink within the root is accepted"));

    // 4i. subdirectory desktop id resolves.
    check(fixture.writeAppsFile(QStringLiteral("kde/dolphin.desktop"),
              QByteArrayLiteral("[Desktop Entry]\nType=Application\nName=Dolphin\nExec=dolphin %f\n")),
          QStringLiteral("subdirectory entry written"));
    DesktopEntryRead subRead = readDesktopEntry(QStringLiteral("kde/dolphin.desktop"), {fixture.apps});
    checkEqual(int(subRead.kind), int(DesktopEntryReadKind::Found),
               QStringLiteral("subdirectory desktop id resolves"));

    // 4j. oversized entries are rejected.
    check(fixture.writeAppsFile(QStringLiteral("oversized.desktop"),
                                QByteArray(600 * 1024, 'x')),
          QStringLiteral("oversized entry written"));
    DesktopEntryRead oversizedRead = readDesktopEntry(QStringLiteral("oversized.desktop"), {fixture.apps});
    check(oversizedRead.kind != DesktopEntryReadKind::Found, QStringLiteral("oversized entry rejected"));

    // 4k. CRLF and BOM tolerated.
    check(fixture.writeAppsFile(QStringLiteral("crlf.desktop"),
                                QByteArrayLiteral("\xEF\xBB\xBF[Desktop Entry]\r\nType=Application\r\nName=CRLF App\r\nExec=crlf %f\r\n")),
          QStringLiteral("crlf entry written"));
    DesktopEntryRead crlfRead = readDesktopEntry(QStringLiteral("crlf.desktop"), {fixture.apps});
    checkEqual(int(crlfRead.kind), int(DesktopEntryReadKind::Found), QStringLiteral("CRLF/BOM entry parses"));

    // 4l. escaped Name value is unescaped; unknown escapes kept verbatim.
    check(fixture.writeAppsFile(QStringLiteral("escaped.desktop"),
                                QByteArrayLiteral("[Desktop Entry]\nType=Application\nName=Text\\sEditor\\qX\nExec=escaped %f\n")),
          QStringLiteral("escaped entry written"));
    DesktopEntryRead escapedRead = readDesktopEntry(QStringLiteral("escaped.desktop"), {fixture.apps});
    checkEqual(escapedRead.info.name, QStringLiteral("Text Editor\\qX"),
               QStringLiteral("\\s unescaped, unknown escape kept verbatim"));

    // 4m. Exec from [Desktop Action ...] groups is not picked up.
    check(fixture.writeAppsFile(QStringLiteral("action.desktop"),
                                QByteArrayLiteral("[Desktop Entry]\nType=Application\nName=Action App\nExec=main %f\n[Desktop Action new]\nName=New Window\nExec=action-exec --new\n")),
          QStringLiteral("action entry written"));
    DesktopEntryRead actionRead = readDesktopEntry(QStringLiteral("action.desktop"), {fixture.apps});
    checkEqual(actionRead.info.exec, QStringLiteral("main %f"), QStringLiteral("Desktop Action Exec ignored"));

    // 4n. a directory named like a desktop entry is not a handler.
    check(QDir().mkpath(fixture.apps + QStringLiteral("/dir.desktop")), QStringLiteral("dir.desktop directory created"));
    DesktopEntryRead dirRead = readDesktopEntry(QStringLiteral("dir.desktop"), {fixture.apps});
    checkEqual(int(dirRead.kind), int(DesktopEntryReadKind::NotFound), QStringLiteral("directory is not a desktop entry"));

    // 4o. TryExec is carried raw and not validated this slice.
    check(fixture.writeAppsFile(QStringLiteral("tryexec.desktop"),
                                QByteArrayLiteral("[Desktop Entry]\nType=Application\nName=Try Exec\nTryExec=some-binary-that-does-not-exist\nExec=tryexec %f\n")),
          QStringLiteral("tryexec entry written"));
    DesktopEntryRead tryExecRead = readDesktopEntry(QStringLiteral("tryexec.desktop"), {fixture.apps});
    checkEqual(int(tryExecRead.kind), int(DesktopEntryReadKind::Found),
               QStringLiteral("unverifiable TryExec does not block resolution this slice"));
    checkEqual(tryExecRead.info.tryExec, QStringLiteral("some-binary-that-does-not-exist"),
               QStringLiteral("TryExec recorded raw"));

    // 4p. relative entry roots are skipped, never resolved.
    DesktopEntryRead relativeRead = readDesktopEntry(QStringLiteral("editor.desktop"), {QStringLiteral("relative/apps")});
    checkEqual(int(relativeRead.kind), int(DesktopEntryReadKind::NotFound),
               QStringLiteral("relative root skipped"));
}

// ---------------------------------------------------------------------------
// Group 5 — default-handler resolution from synthetic configuration
// ---------------------------------------------------------------------------

void testResolution()
{
    ResolutionFixture fixture;
    check(fixture.base.isValid(), QStringLiteral("resolution fixture valid"));
    check(fixture.writeAppsFile(QStringLiteral("editor.desktop"), kEditorDesktop), QStringLiteral("editor entry written"));
    check(fixture.writeAppsFile(QStringLiteral("terminal.desktop"), kTerminalDesktop), QStringLiteral("terminal entry written"));
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("# comment\n[Default Applications]\ntext/plain=editor.desktop;\nx-scheme-handler/http=terminal.desktop\n")),
          QStringLiteral("list A written"));
    check(fixture.writeList(fixture.fileB,
              QByteArrayLiteral("[Default Applications]\ntext/plain=terminal.desktop\n")),
          QStringLiteral("list B written"));

    // 5a. default association resolved; install hint empty; source recorded.
    MimeOpenWithResult resolved = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA, fixture.fileB}));
    checkEqual(int(resolved.kind), int(MimeResolutionKind::Resolved), QStringLiteral("default resolved"));
    checkEqual(resolved.handler.desktopFileId, QStringLiteral("editor.desktop"), QStringLiteral("first list wins over later list"));
    checkEqual(resolved.handler.name, QStringLiteral("Text Editor"), QStringLiteral("resolved handler name"));
    checkEqual(resolved.handler.sourceAssociationFile, fixture.fileA, QStringLiteral("source association file recorded"));
    check(resolved.installHint.isEmpty(), QStringLiteral("no install hint when resolved"));
    check(!resolved.usedAddedAssociations, QStringLiteral("added fallback not used"));
    checkEqual(resolved.associationFilesRead, 2, QStringLiteral("both lists read"));

    // 5b. MIME type keys are case-insensitive; caller input is normalized.
    MimeOpenWithResult mixed = resolveDefaultHandler(QStringLiteral("Text/Plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(mixed.kind), int(MimeResolutionKind::Resolved), QStringLiteral("case-insensitive MIME lookup"));
    checkEqual(mixed.mimeType, QStringLiteral("text/plain"), QStringLiteral("normalized MIME type reported"));

    // 5c. invalid MIME type input is rejected before any file access.
    MimeOpenWithResult invalid = resolveDefaultHandler(QStringLiteral("text plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(invalid.kind), int(MimeResolutionKind::InvalidMimeType), QStringLiteral("invalid MIME rejected"));
    check(invalid.mimeType.isEmpty(), QStringLiteral("no normalized type on invalid input"));
    check(!invalid.diagnostics.isEmpty(), QStringLiteral("diagnostics explain the rejection"));

    // 5d. unsupported/unknown but valid MIME type -> UnknownMimeType.
    MimeOpenWithResult unknown = resolveDefaultHandler(QStringLiteral("application/x-definitely-not-known"), fixture.roots({fixture.fileA}));
    checkEqual(int(unknown.kind), int(MimeResolutionKind::UnknownMimeType), QStringLiteral("unknown type reported"));
    check(!unknown.installHint.isEmpty(), QStringLiteral("advisory hint for unknown type"));

    // 5e. a mention under Removed Associations only is not a handler.
    check(fixture.writeList(fixture.fileB,
              QByteArrayLiteral("[Removed Associations]\napplication/x-lonely=editor.desktop\n")),
          QStringLiteral("removed-only list written"));
    MimeOpenWithResult removedOnly = resolveDefaultHandler(QStringLiteral("application/x-lonely"), fixture.roots({fixture.fileB}));
    checkEqual(int(removedOnly.kind), int(MimeResolutionKind::UnknownMimeType),
               QStringLiteral("removed-only mention is not a handler"));

    // 5f. no lists injected -> NoAssociationFiles.
    MimeOpenWithResult none = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({}));
    checkEqual(int(none.kind), int(MimeResolutionKind::NoAssociationFiles), QStringLiteral("no lists injected"));
    check(!none.installHint.isEmpty(), QStringLiteral("hint explains missing configuration"));

    // 5g. injected but unreadable lists -> NoAssociationFiles with diagnostics.
    MimeOpenWithResult missingLists = resolveDefaultHandler(QStringLiteral("text/plain"),
        fixture.roots({fixture.base.path() + QStringLiteral("/nope-1.list"),
                       fixture.base.path() + QStringLiteral("/nope-2.list")}));
    checkEqual(int(missingLists.kind), int(MimeResolutionKind::NoAssociationFiles), QStringLiteral("unreadable lists reported"));
    checkEqual(missingLists.associationFilesRead, 0, QStringLiteral("no lists read"));
    check(missingLists.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("cannot open")),
          QStringLiteral("diagnostics name the unreadable files"));

    // 5h. one readable list + one unreadable: resolution proceeds, read count 1.
    MimeOpenWithResult partial = resolveDefaultHandler(QStringLiteral("text/plain"),
        fixture.roots({fixture.base.path() + QStringLiteral("/nope.list"), fixture.fileA}));
    checkEqual(int(partial.kind), int(MimeResolutionKind::Resolved), QStringLiteral("resolution proceeds with one readable list"));
    checkEqual(partial.associationFilesRead, 1, QStringLiteral("one list read"));

    // 5i. precedence across files: the first readable list providing a default wins.
    check(fixture.writeList(fixture.fileB,
              QByteArrayLiteral("[Default Applications]\ntext/plain=terminal.desktop\n")),
          QStringLiteral("precedence list B rewritten"));
    MimeOpenWithResult precedence = resolveDefaultHandler(QStringLiteral("text/plain"),
        fixture.roots({fixture.fileB, fixture.fileA}));
    checkEqual(precedence.handler.desktopFileId, QStringLiteral("terminal.desktop"),
               QStringLiteral("higher-precedence file wins"));

    // 5j. duplicate key inside one file: first value kept, diagnostic recorded.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=editor.desktop\ntext/plain=terminal.desktop\n")),
          QStringLiteral("duplicate-key list written"));
    MimeOpenWithResult duplicate = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(duplicate.handler.desktopFileId, QStringLiteral("editor.desktop"), QStringLiteral("first duplicate kept"));
    check(duplicate.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("duplicate")),
          QStringLiteral("duplicate key diagnosed"));

    // 5k. default points at a missing entry -> Added fallback resolves.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=missing.desktop\n[Added Associations]\ntext/plain=terminal.desktop;\n")),
          QStringLiteral("fallback list written"));
    MimeOpenWithResult fallback = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(fallback.kind), int(MimeResolutionKind::Resolved), QStringLiteral("added fallback resolves"));
    checkEqual(fallback.handler.desktopFileId, QStringLiteral("terminal.desktop"), QStringLiteral("fallback picks the added entry"));
    check(fallback.usedAddedAssociations, QStringLiteral("added fallback recorded"));
    check(fallback.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("not found")),
          QStringLiteral("diagnostic explains the missing default candidate"));

    // 5l. invalid default id is dropped; added fallback resolves.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=bad id.desktop\n[Added Associations]\ntext/plain=editor.desktop;\n")),
          QStringLiteral("invalid default list written"));
    MimeOpenWithResult invalidDefault = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(invalidDefault.kind), int(MimeResolutionKind::Resolved), QStringLiteral("invalid default dropped"));
    checkEqual(invalidDefault.handler.desktopFileId, QStringLiteral("editor.desktop"),
               QStringLiteral("fallback picks the valid added entry"));
    check(invalidDefault.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("invalid desktop file id")),
          QStringLiteral("diagnostic explains the dropped candidate"));

    // 5m. everything broken -> MissingHandler, advisory hint, diagnostics.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=missing.desktop\n[Added Associations]\ntext/plain=also-missing.desktop\n")),
          QStringLiteral("all-broken list written"));
    MimeOpenWithResult broken = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(broken.kind), int(MimeResolutionKind::MissingHandler), QStringLiteral("missing handler reported"));
    check(!broken.installHint.isEmpty(), QStringLiteral("advisory install hint present"));
    check(broken.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("missing.desktop")),
          QStringLiteral("diagnostics name the missing default candidate"));
    check(broken.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("also-missing.desktop")),
          QStringLiteral("diagnostics name the missing added candidate"));

    // 5n. Removed Associations filter the added fallback.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Added Associations]\napplication/x-filtered=editor.desktop;terminal.desktop;\n[Removed Associations]\napplication/x-filtered=editor.desktop;\n")),
          QStringLiteral("removed-filter list written"));
    MimeOpenWithResult filtered = resolveDefaultHandler(QStringLiteral("application/x-filtered"), fixture.roots({fixture.fileA}));
    checkEqual(int(filtered.kind), int(MimeResolutionKind::Resolved), QStringLiteral("surviving added candidate resolves"));
    checkEqual(filtered.handler.desktopFileId, QStringLiteral("terminal.desktop"),
               QStringLiteral("removed application is filtered out"));
    check(filtered.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("filtered removed application")),
          QStringLiteral("diagnostic records the filtering"));

    // 5o. if every added candidate is removed -> MissingHandler.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Added Associations]\napplication/x-gone=editor.desktop;\n[Removed Associations]\napplication/x-gone=editor.desktop;\n")),
          QStringLiteral("removed-only list written"));
    MimeOpenWithResult allRemoved = resolveDefaultHandler(QStringLiteral("application/x-gone"), fixture.roots({fixture.fileA}));
    checkEqual(int(allRemoved.kind), int(MimeResolutionKind::MissingHandler),
               QStringLiteral("all candidates removed -> missing handler"));

    // 5p. explicit empty default list falls through to added.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=\n[Added Associations]\ntext/plain=editor.desktop;\n")),
          QStringLiteral("empty default list written"));
    MimeOpenWithResult emptyDefault = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(emptyDefault.kind), int(MimeResolutionKind::Resolved), QStringLiteral("empty default falls back to added"));
    checkEqual(emptyDefault.handler.desktopFileId, QStringLiteral("editor.desktop"),
               QStringLiteral("added entry used when default list is empty"));
    check(emptyDefault.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("empty default")),
          QStringLiteral("diagnostic records the empty default list"));

    // 5q. explicitly empty value with no added fallback -> MissingHandler.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\napplication/x-explicit-empty=\n")),
          QStringLiteral("explicit empty list written"));
    MimeOpenWithResult explicitEmpty = resolveDefaultHandler(QStringLiteral("application/x-explicit-empty"), fixture.roots({fixture.fileA}));
    checkEqual(int(explicitEmpty.kind), int(MimeResolutionKind::MissingHandler),
               QStringLiteral("explicitly empty association -> missing handler"));

    // 5r. added-only association resolves (usedAddedAssociations recorded).
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Added Associations]\napplication/x-added-only=editor.desktop;\n")),
          QStringLiteral("added-only list written"));
    MimeOpenWithResult addedOnly = resolveDefaultHandler(QStringLiteral("application/x-added-only"), fixture.roots({fixture.fileA}));
    checkEqual(int(addedOnly.kind), int(MimeResolutionKind::Resolved), QStringLiteral("added-only association resolves"));
    check(addedOnly.usedAddedAssociations, QStringLiteral("added usage recorded"));

    // 5s. malformed lines are skipped; valid lines still parse.
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("this line has no equals sign\n[Default Applications]\ntext/plain=editor.desktop\nbad%key=editor.desktop\n=editor.desktop\n")),
          QStringLiteral("malformed list written"));
    MimeOpenWithResult malformed = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(malformed.kind), int(MimeResolutionKind::Resolved), QStringLiteral("malformed lines do not block resolution"));
    check(malformed.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("malformed line")),
          QStringLiteral("malformed line diagnosed"));
    check(malformed.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("invalid MIME type key")),
          QStringLiteral("invalid key diagnosed"));

    // 5t. CRLF line endings and a UTF-8 BOM are tolerated.
    check(fixture.writeList(fixture.fileA,
              QByteArray("\xEF\xBB\xBF[Default Applications]\r\ntext/plain=editor.desktop\r\n")),
          QStringLiteral("crlf list written"));
    MimeOpenWithResult crlf = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(crlf.kind), int(MimeResolutionKind::Resolved), QStringLiteral("CRLF/BOM mimeapps.list parses"));

    // 5u. hidden default candidate rejected; added fallback resolves.
    check(fixture.writeAppsFile(QStringLiteral("hidden-default.desktop"),
              QByteArrayLiteral("[Desktop Entry]\nType=Application\nName=Hidden Default\nHidden=true\nExec=hidden %f\n")),
          QStringLiteral("hidden default written"));
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=hidden-default.desktop\n[Added Associations]\ntext/plain=editor.desktop;\n")),
          QStringLiteral("hidden default list written"));
    MimeOpenWithResult hiddenDefault = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(hiddenDefault.kind), int(MimeResolutionKind::Resolved), QStringLiteral("hidden default rejected, fallback resolves"));
    checkEqual(hiddenDefault.handler.desktopFileId, QStringLiteral("editor.desktop"),
               QStringLiteral("added fallback used after hidden default"));
    check(hiddenDefault.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("Hidden=true")),
          QStringLiteral("diagnostic records the hidden candidate"));

    // 5v. escaping symlink candidate is rejected; resolution fails closed.
    const QString outsideDir = fixture.base.path() + QStringLiteral("/outside-entries");
    check(QDir().mkpath(outsideDir), QStringLiteral("outside entries dir created"));
    check(writeFile(outsideDir, QStringLiteral("evil.desktop"), kEditorDesktop, 0644),
          QStringLiteral("outside entry written"));
    const QString escapeLink = fixture.apps + QStringLiteral("/escape.desktop");
    if (::symlink(QFile::encodeName(outsideDir + QStringLiteral("/evil.desktop")).constData(),
                  QFile::encodeName(escapeLink).constData()) == 0) {
        check(fixture.writeList(fixture.fileA,
                  QByteArrayLiteral("[Default Applications]\ntext/plain=escape.desktop\n")),
              QStringLiteral("escape list written"));
        MimeOpenWithResult escape = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
        checkEqual(int(escape.kind), int(MimeResolutionKind::MissingHandler),
                   QStringLiteral("escaping symlink candidate rejected, handler missing"));
        check(escape.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("outside root")),
              QStringLiteral("diagnostic records the escape rejection"));
    } else {
        skip(QStringLiteral("symlink() unavailable; escaping candidate case not exercised"));
    }

    // 5w. the diagnostics list always has content for failure kinds.
    check(!broken.diagnostics.isEmpty() && !unknown.diagnostics.isEmpty(),
          QStringLiteral("diagnostics populated for failure kinds"));

    // 5x. unsupported Type candidate is rejected with a diagnostic.
    check(fixture.writeAppsFile(QStringLiteral("linktype.desktop"), desktopEntry("Link", "Link Type")),
          QStringLiteral("link-type entry written"));
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=linktype.desktop\n")),
          QStringLiteral("link-type list written"));
    MimeOpenWithResult linkType = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(linkType.kind), int(MimeResolutionKind::MissingHandler),
               QStringLiteral("Type=Link candidate rejected"));
    check(linkType.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("not Application")),
          QStringLiteral("diagnostic explains the Type rejection"));
}

// ---------------------------------------------------------------------------
// Group 6 — diagnostics and structured-result contract
// ---------------------------------------------------------------------------

void testResultContract()
{
    ResolutionFixture fixture;
    check(fixture.base.isValid(), QStringLiteral("resolution fixture valid"));
    check(fixture.writeAppsFile(QStringLiteral("editor.desktop"), kEditorDesktop), QStringLiteral("editor entry written"));
    check(fixture.writeList(fixture.fileA,
              QByteArrayLiteral("[Default Applications]\ntext/plain=editor.desktop;\n")),
          QStringLiteral("contract list written"));

    // Resolved case: handler carries the full structured record.
    MimeOpenWithResult resolved = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({fixture.fileA}));
    checkEqual(int(resolved.kind), int(MimeResolutionKind::Resolved), QStringLiteral("resolved"));
    check(!resolved.handler.path.isEmpty() && QFile::exists(resolved.handler.path),
          QStringLiteral("handler path points at a real, readable desktop entry"));
    check(resolved.installHint.isEmpty(), QStringLiteral("no advisory hint when resolved"));

    // Every non-resolved kind carries a non-empty advisory hint.
    MimeOpenWithResult unknown = resolveDefaultHandler(QStringLiteral("application/x-no-such-type"), fixture.roots({fixture.fileA}));
    check(!unknown.installHint.isEmpty(), QStringLiteral("install hint for unknown type"));
    MimeOpenWithResult none = resolveDefaultHandler(QStringLiteral("text/plain"), fixture.roots({}));
    check(!none.installHint.isEmpty(), QStringLiteral("install hint for missing configuration"));

    // The hint is advisory text only: no executable instruction smuggled in.
    check(!none.installHint.contains(QStringLiteral("system(")) && !none.installHint.contains(QStringLiteral("popen")),
          QStringLiteral("hint is inert text"));

    // Association counts are reported for diagnostics.
    checkEqual(resolved.associationFilesRead, 1, QStringLiteral("one list read"));
}

// ---------------------------------------------------------------------------
// Group 7 — desktop-entry root containment (Module 6, slice 4)
//
// Fixture-only: a disposable QTemporaryDir holds the injected roots, an
// outside directory, and every symlink/fifo/hardlink used below. These cases
// pin the descriptor-relative no-follow walk: intermediate components (the
// confirmed escape), final symlinks, dangling links, grammar rejections,
// non-regular and oversize leaves, unreadable directories (skip printed when
// privileges bypass mode bits), independent multi-root probing, and
// read-only fixture metadata.
// ---------------------------------------------------------------------------

void testRootContainment()
{
    QTemporaryDir base;
    check(base.isValid(), QStringLiteral("containment fixture valid"));
    const QString apps = base.path() + QStringLiteral("/apps");
    const QString apps2 = base.path() + QStringLiteral("/apps2");
    const QString outside = base.path() + QStringLiteral("/outside");
    check(QDir().mkpath(apps) && QDir().mkpath(apps2) && QDir().mkpath(outside),
          QStringLiteral("containment roots created"));

    check(writeFile(outside, QStringLiteral("evil.desktop"), kEditorDesktop, 0644),
          QStringLiteral("outside entry written"));
    check(writeFile(outside, QStringLiteral("nested/deep.desktop"), kEditorDesktop, 0644),
          QStringLiteral("outside nested entry written"));
    // The valid counterpart of the hostile id, in the second root.
    check(writeFile(apps2, QStringLiteral("sub/evil.desktop"), kEditorDesktop, 0644),
          QStringLiteral("second-root entry written"));

    // Snapshot fixture metadata: reads below must not modify anything.
    struct stat beforeStat {};
    const QByteArray outsideEntry = QFile::encodeName(outside + QStringLiteral("/evil.desktop"));
    check(::stat(outsideEntry.constData(), &beforeStat) == 0,
          QStringLiteral("outside entry stat before reads"));

    // 7a. THE Step-0 reproduction: `apps/sub -> outside`, id
    // "sub/evil.desktop". The final component is a regular file outside the
    // root; only the intermediate component is a symlink. Must not be Found.
    const QByteArray subLink = QFile::encodeName(apps + QStringLiteral("/sub"));
    if (::symlink(outside.toUtf8().constData(), subLink.constData()) == 0) {
        const DesktopEntryRead repro =
            readDesktopEntry(QStringLiteral("sub/evil.desktop"), {apps});
        check(repro.kind != DesktopEntryReadKind::Found,
              QStringLiteral("intermediate symlink escape no longer returns Found"));
        checkEqual(repro.kind, DesktopEntryReadKind::EscapedRoot,
                   QStringLiteral("single intermediate symlink rejected as containment violation"));
        check(repro.diagnostic.contains(QStringLiteral("symlink")),
              QStringLiteral("diagnostic names the symlinked component"));

        // 7b. nested: the escape still fails two levels down.
        const DesktopEntryRead nested =
            readDesktopEntry(QStringLiteral("sub/nested/deep.desktop"), {apps});
        check(nested.kind != DesktopEntryReadKind::Found,
              QStringLiteral("nested intermediate symlink escape no longer returns Found"));
        checkEqual(nested.kind, DesktopEntryReadKind::EscapedRoot,
                   QStringLiteral("nested intermediate symlink rejected"));

        // 7c. multiple roots: hostile first, valid second — one bad root
        // must not suppress the other (independent probing, first-wins).
        const DesktopEntryRead multi =
            readDesktopEntry(QStringLiteral("sub/evil.desktop"), {apps, apps2});
        checkEqual(multi.kind, DesktopEntryReadKind::Found,
                   QStringLiteral("second root resolves when the first is hostile"));
        checkEqual(multi.info.path, apps2 + QStringLiteral("/sub/evil.desktop"),
                   QStringLiteral("resolved path comes from the valid root"));
        checkEqual(multi.info.name, QStringLiteral("Text Editor"),
                   QStringLiteral("valid entry parsed from the second root"));
    } else {
        skip(QStringLiteral("symlink() unavailable; intermediate symlink cases not exercised"));
    }

    // 7d. an intermediate symlink that points INSIDE the root is rejected
    // too: every component must be a real directory (documented strictness,
    // not a containment hole — the target is reachable by its real path).
    check(writeFile(apps, QStringLiteral("real/inner.desktop"), kEditorDesktop, 0644),
          QStringLiteral("inner entry written"));
    const QByteArray linkDir = QFile::encodeName(apps + QStringLiteral("/linkdir"));
    if (::symlink(QFile::encodeName(apps + QStringLiteral("/real")).constData(),
                  linkDir.constData()) == 0) {
        const DesktopEntryRead inRootLink =
            readDesktopEntry(QStringLiteral("linkdir/inner.desktop"), {apps});
        checkEqual(inRootLink.kind, DesktopEntryReadKind::EscapedRoot,
                   QStringLiteral("in-root intermediate symlink rejected (components must be real)"));
        check(inRootLink.diagnostic.contains(QStringLiteral("symlink")),
              QStringLiteral("diagnostic names the symlinked component"));
    } else {
        skip(QStringLiteral("symlink() unavailable; in-root intermediate case not exercised"));
    }

    // 7e. final symlink escaping the root keeps the slice-1 diagnostic.
    const QByteArray escapeLink = QFile::encodeName(apps + QStringLiteral("/escape.desktop"));
    if (::symlink(outsideEntry.constData(), escapeLink.constData()) == 0) {
        const DesktopEntryRead escape =
            readDesktopEntry(QStringLiteral("escape.desktop"), {apps});
        checkEqual(escape.kind, DesktopEntryReadKind::EscapedRoot,
                   QStringLiteral("final escaping symlink rejected"));
        check(escape.diagnostic.contains(QStringLiteral("outside root")),
              QStringLiteral("diagnostic records the outside-root rejection"));
    } else {
        skip(QStringLiteral("symlink() unavailable; final escaping symlink case not exercised"));
    }

    // 7f. final symlink that stays inside the root still resolves (the
    // resolved target path is walked descriptor-relative).
    const QByteArray aliasLink = QFile::encodeName(apps + QStringLiteral("/alias.desktop"));
    if (::symlink(QFile::encodeName(apps + QStringLiteral("/real/inner.desktop")).constData(),
                  aliasLink.constData()) == 0) {
        const DesktopEntryRead alias =
            readDesktopEntry(QStringLiteral("alias.desktop"), {apps});
        checkEqual(alias.kind, DesktopEntryReadKind::Found,
                   QStringLiteral("in-root final symlink still resolves"));
        checkEqual(alias.info.path, apps + QStringLiteral("/real/inner.desktop"),
                   QStringLiteral("in-root symlink reports the resolved target path"));
    } else {
        skip(QStringLiteral("symlink() unavailable; in-root final symlink case not exercised"));
    }

    // 7g. dangling symlinks: a dangling final symlink is "not installed";
    // a dangling intermediate component is still a symlink (rejected).
    const QByteArray danglingLink = QFile::encodeName(apps + QStringLiteral("/dangling.desktop"));
    const QByteArray danglingTarget =
        QFile::encodeName(base.path() + QStringLiteral("/nowhere"));
    if (::symlink(danglingTarget.constData(), danglingLink.constData()) == 0) {
        const DesktopEntryRead dangling =
            readDesktopEntry(QStringLiteral("dangling.desktop"), {apps});
        checkEqual(dangling.kind, DesktopEntryReadKind::NotFound,
                   QStringLiteral("dangling final symlink is not found"));
    } else {
        skip(QStringLiteral("symlink() unavailable; dangling final symlink case not exercised"));
    }
    const QByteArray ghostLink = QFile::encodeName(apps + QStringLiteral("/ghost"));
    if (::symlink(danglingTarget.constData(), ghostLink.constData()) == 0) {
        const DesktopEntryRead ghost =
            readDesktopEntry(QStringLiteral("ghost/evil.desktop"), {apps});
        check(ghost.kind != DesktopEntryReadKind::Found,
              QStringLiteral("dangling intermediate symlink never resolves"));
        checkEqual(ghost.kind, DesktopEntryReadKind::EscapedRoot,
                   QStringLiteral("dangling intermediate symlink is still a symlink (rejected)"));
    } else {
        skip(QStringLiteral("symlink() unavailable; dangling intermediate case not exercised"));
    }

    // 7h. grammar rejections happen before any filesystem access.
    checkEqual(int(readDesktopEntry(QStringLiteral("/tmp/evil.desktop"), {apps}).kind),
               int(DesktopEntryReadKind::Malformed),
               QStringLiteral("absolute id rejected"));
    checkEqual(int(readDesktopEntry(QString(), {apps}).kind),
               int(DesktopEntryReadKind::Malformed),
               QStringLiteral("empty id rejected"));
    checkEqual(int(readDesktopEntry(QStringLiteral("a//b.desktop"), {apps}).kind),
               int(DesktopEntryReadKind::Malformed),
               QStringLiteral("empty-component id rejected"));
    checkEqual(int(readDesktopEntry(QStringLiteral("../evil.desktop"), {apps}).kind),
               int(DesktopEntryReadKind::Malformed),
               QStringLiteral("traversal id rejected"));
    const QString nulId = QString::fromLatin1("ev\0il.desktop", 13);
    checkEqual(int(readDesktopEntry(nulId, {apps}).kind),
               int(DesktopEntryReadKind::Malformed),
               QStringLiteral("NUL byte in id rejected"));
    QStringList tooMany;
    for (int i = 0; i < 64; ++i)
        tooMany.append(QStringLiteral("d"));
    tooMany.append(QStringLiteral("x.desktop"));
    checkEqual(int(readDesktopEntry(tooMany.join(QLatin1Char('/')), {apps}).kind),
               int(DesktopEntryReadKind::Malformed),
               QStringLiteral("id with more than 64 components rejected"));
    checkEqual(int(validateDesktopFileId(tooMany.join(QLatin1Char('/')))),
               int(DesktopIdError::TooLong),
               QStringLiteral("component-count cap reported as TooLong"));

    // 7i. non-regular leaves are never handlers.
    const QByteArray fifoPath = QFile::encodeName(apps + QStringLiteral("/fifo.desktop"));
    if (::mkfifo(fifoPath.constData(), 0644) == 0) {
        const DesktopEntryRead fifo = readDesktopEntry(QStringLiteral("fifo.desktop"), {apps});
        checkEqual(fifo.kind, DesktopEntryReadKind::NotFound,
                   QStringLiteral("fifo leaf is not a desktop entry"));
        check(fifo.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("not a regular file")),
              QStringLiteral("diagnostic records the non-regular leaf"));
    } else {
        skip(QStringLiteral("mkfifo() unavailable; fifo leaf case not exercised"));
    }
    check(QDir().mkpath(apps + QStringLiteral("/dir.desktop")),
          QStringLiteral("dir.desktop directory created"));
    const DesktopEntryRead dirLeaf = readDesktopEntry(QStringLiteral("dir.desktop"), {apps});
    checkEqual(dirLeaf.kind, DesktopEntryReadKind::NotFound,
               QStringLiteral("directory leaf is not a desktop entry"));

    // 7j. oversize leaf is rejected with a size-limit diagnostic.
    check(writeFile(apps, QStringLiteral("big.desktop"), QByteArray(600 * 1024, 'x'), 0644),
          QStringLiteral("oversize entry written"));
    const DesktopEntryRead oversize = readDesktopEntry(QStringLiteral("big.desktop"), {apps});
    checkEqual(oversize.kind, DesktopEntryReadKind::NotFound,
               QStringLiteral("oversize entry rejected"));
    check(oversize.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("byte limit")),
          QStringLiteral("diagnostic records the size limit"));

    // 7k. a hardlinked leaf fails closed (single-link rule).
    check(writeFile(apps, QStringLiteral("hard.desktop"), kEditorDesktop, 0644),
          QStringLiteral("hardlink source written"));
    const QByteArray hardSource = QFile::encodeName(apps + QStringLiteral("/hard.desktop"));
    const QByteArray hardOther = QFile::encodeName(apps + QStringLiteral("/hard-other.desktop"));
    if (::link(hardSource.constData(), hardOther.constData()) == 0) {
        const DesktopEntryRead hard = readDesktopEntry(QStringLiteral("hard.desktop"), {apps});
        checkEqual(hard.kind, DesktopEntryReadKind::NotFound,
                   QStringLiteral("hardlinked leaf rejected"));
        check(hard.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("hard link")),
              QStringLiteral("diagnostic records the hardlink rejection"));
        ::unlink(hardOther.constData());
    } else {
        skip(QStringLiteral("link() unavailable; hardlink case not exercised"));
    }

    // 7l. unreadable directory: mode-based denial, skipped when privileges
    // bypass the mode bits (never claimed untested).
    check(writeFile(apps2, QStringLiteral("locked/evil.desktop"), kEditorDesktop, 0644),
          QStringLiteral("locked entry written"));
    const QByteArray lockedDir = QFile::encodeName(apps2 + QStringLiteral("/locked"));
    if (::chmod(lockedDir.constData(), 0000) != 0) {
        skip(QStringLiteral("chmod() unavailable; unreadable directory case not exercised"));
    } else if (::geteuid() == 0) {
        skip(QStringLiteral("euid 0 bypasses mode bits; unreadable directory denial not exercised"));
        ::chmod(lockedDir.constData(), 0755);
    } else {
        const DesktopEntryRead locked =
            readDesktopEntry(QStringLiteral("locked/evil.desktop"), {apps2});
        checkEqual(locked.kind, DesktopEntryReadKind::NotFound,
                   QStringLiteral("unreadable directory does not resolve"));
        check(locked.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("Permission denied")),
              QStringLiteral("diagnostic records the permission denial"));
        ::chmod(lockedDir.constData(), 0755);
    }

    // 7m. a NUL-containing root is skipped; the next root still resolves.
    const QString nulRoot = apps + QChar(0) + QStringLiteral("/x");
    const DesktopEntryRead nulRootRead =
        readDesktopEntry(QStringLiteral("sub/evil.desktop"), {nulRoot, apps2});
    checkEqual(nulRootRead.kind, DesktopEntryReadKind::Found,
               QStringLiteral("NUL root skipped, second root used"));
    check(nulRootRead.diagnostics.join(QLatin1Char('\n')).contains(QStringLiteral("NUL")),
          QStringLiteral("diagnostic records the skipped NUL root"));

    // 7n. root spelling variants still resolve (trailing slash normalized).
    const DesktopEntryRead trailing =
        readDesktopEntry(QStringLiteral("real/inner.desktop"), {apps + QStringLiteral("/")});
    checkEqual(trailing.kind, DesktopEntryReadKind::Found,
               QStringLiteral("trailing-slash root still resolves"));

    // 7o. fixture metadata is unchanged by every read above.
    struct stat afterStat {};
    check(::stat(outsideEntry.constData(), &afterStat) == 0,
          QStringLiteral("outside entry stat after reads"));
    check(beforeStat.st_dev == afterStat.st_dev && beforeStat.st_ino == afterStat.st_ino
              && beforeStat.st_mode == afterStat.st_mode
              && beforeStat.st_size == afterStat.st_size
              && beforeStat.st_mtime == afterStat.st_mtime
              && beforeStat.st_ctime == afterStat.st_ctime,
          QStringLiteral("fixture file metadata (dev/ino/mode/size/mtime/ctime) unchanged"));
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);

    testMimeTypeValidation();
    out() << "group 1 (MIME type validation) done\n";
    testDesktopFileIdValidation();
    out() << "group 2 (desktop file id validation) done\n";
    testToolProbing();
    out() << "group 3 (tool probing) done\n";
    testDesktopEntryReading();
    out() << "group 4 (desktop entry reading) done\n";
    testResolution();
    out() << "group 5 (default-handler resolution) done\n";
    testResultContract();
    out() << "group 6 (result contract) done\n";
    testRootContainment();
    out() << "group 7 (desktop-entry root containment) done\n";

    out() << "\nmime-open-with: " << (g_failures == 0 ? "PASS" : "FAIL")
          << " (" << g_failures << " failures, " << g_skips << " skips)\n";
    return g_failures == 0 ? 0 : 1;
}
