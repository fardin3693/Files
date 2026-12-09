// Copyright (c) Files Community. Licensed under the MIT License.
// Module 6, slice 1 — headless MIME/open-with capability detection.
// See mime_open_with.h for the trust boundary and scope.

#include "mime_open_with.h"

#include <QByteArray>
#include <QHash>
#include <QSet>

#include <cerrno>
#include <cstring>
#include <stdlib.h>
#include <unistd.h>

#include <fcntl.h>
#include <sys/stat.h>

namespace files::integrations {
namespace {

// ---------------------------------------------------------------------------
// Small shared helpers
// ---------------------------------------------------------------------------

bool isTchar(unsigned char c)
{
    static const char kSpecials[] = "!#$%&'*+-.^_`|~";
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= 'a' && c <= 'z') return true;
    if (c >= '0' && c <= '9') return true;
    return std::strchr(kSpecials, int(c)) != nullptr;
}

bool isAsciiSpace(unsigned char c)
{
    return c == ' ' || c == '\t';
}

QByteArray stripAsciiSpaces(const QByteArray &value)
{
    qsizetype begin = 0;
    qsizetype end = value.size();
    while (begin < end && isAsciiSpace(static_cast<unsigned char>(value[begin]))) ++begin;
    while (end > begin && isAsciiSpace(static_cast<unsigned char>(value[end - 1]))) --end;
    return value.mid(begin, end - begin);
}

// Splits raw bytes into lines, stripping a leading UTF-8 BOM and trailing CR.
QList<QByteArray> splitLines(const QByteArray &content)
{
    QByteArray text = content;
    if (text.startsWith("\xEF\xBB\xBF"))
        text.remove(0, 3);
    QList<QByteArray> lines = text.split('\n');
    for (QByteArray &line : lines)
        if (line.endsWith('\r'))
            line.chop(1);
    return lines;
}

// Desktop-entry value unescaping. Unknown escape sequences are kept verbatim
// and reported; nothing about this is executed anywhere.
QString unescapeDesktopValue(const QByteArray &raw, QStringList *diagnostics)
{
    QByteArray out;
    out.reserve(raw.size());
    for (qsizetype i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c != '\\' || i + 1 >= raw.size()) {
            out.append(c);
            continue;
        }
        const char next = raw[++i];
        switch (next) {
        case 's': out.append(' '); break;
        case 'n': out.append('\n'); break;
        case 't': out.append('\t'); break;
        case 'r': out.append('\r'); break;
        case '\\': out.append('\\'); break;
        default:
            if (diagnostics)
                diagnostics->append(QStringLiteral("unrecognized escape '\\%1' kept verbatim").arg(QChar::fromLatin1(next)));
            out.append('\\');
            out.append(next);
            break;
        }
    }
    QString decoded = QString::fromUtf8(out);
    if (decoded.size() > kMaxStoredFieldBytes) {
        decoded.truncate(kMaxStoredFieldBytes);
        if (diagnostics)
            diagnostics->append(QStringLiteral("truncated over-long value to %1 bytes").arg(kMaxStoredFieldBytes));
    }
    return decoded;
}

// Reads a file no larger than `capBytes` + 1 under O_NOFOLLOW and re-checks
// the type/size with fstat, so a regular file that was swapped for something
// else between lstat and open is rejected.
enum class CappedReadResult { Ok, OpenError, NotRegular, TooLarge, IoError };

CappedReadResult readFileCapped(const QByteArray &path, qint64 capBytes, QByteArray *out, QString *errorOut)
{
    int fd = ::open(path.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) {
        if (errorOut) *errorOut = QString::fromLocal8Bit(::strerror(errno));
        return CappedReadResult::OpenError;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        if (errorOut) *errorOut = QString::fromLocal8Bit(::strerror(errno));
        ::close(fd);
        return CappedReadResult::IoError;
    }
    if (!S_ISREG(st.st_mode)) {
        ::close(fd);
        if (errorOut) *errorOut = QStringLiteral("not a regular file");
        return CappedReadResult::NotRegular;
    }
    if (st.st_size > capBytes) {
        ::close(fd);
        if (errorOut) *errorOut = QStringLiteral("exceeds the %1 byte limit").arg(capBytes);
        return CappedReadResult::TooLarge;
    }

    QByteArray content;
    char buffer[8192];
    qint64 total = 0;
    for (;;) {
        ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errorOut) *errorOut = QString::fromLocal8Bit(::strerror(errno));
            ::close(fd);
            return CappedReadResult::IoError;
        }
        if (n == 0)
            break;
        total += n;
        if (total > capBytes) {
            ::close(fd);
            if (errorOut) *errorOut = QStringLiteral("exceeds the %1 byte limit").arg(capBytes);
            return CappedReadResult::TooLarge;
        }
        content.append(buffer, int(n));
    }
    ::close(fd);
    if (out) *out = content;
    return CappedReadResult::Ok;
}

} // namespace

// ---------------------------------------------------------------------------
// MIME type validation
// ---------------------------------------------------------------------------

MimeTypeError validateMimeType(const QString &mimeType, QString *normalized, QString *diagnostic)
{
    auto fail = [&diagnostic](MimeTypeError error, const QString &reason) {
        if (diagnostic)
            *diagnostic = reason;
        return error;
    };

    const QByteArray bytes = mimeType.toUtf8();
    if (bytes.isEmpty())
        return fail(MimeTypeError::Empty, QStringLiteral("empty MIME type"));
    if (bytes.size() > kMaxMimeTypeBytes)
        return fail(MimeTypeError::TooLong, QStringLiteral("MIME type exceeds %1 bytes").arg(kMaxMimeTypeBytes));

    const int firstSlash = bytes.indexOf('/');
    if (firstSlash < 0)
        return fail(MimeTypeError::MissingSeparator, QStringLiteral("missing '/' separator"));
    if (bytes.indexOf('/', firstSlash + 1) >= 0)
        return fail(MimeTypeError::TooManySeparators, QStringLiteral("more than one '/' separator"));

    const QByteArray type = bytes.left(firstSlash);
    const QByteArray subtype = bytes.mid(firstSlash + 1);
    if (type.isEmpty())
        return fail(MimeTypeError::EmptyType, QStringLiteral("empty type component"));
    if (subtype.isEmpty())
        return fail(MimeTypeError::EmptySubtype, QStringLiteral("empty subtype component"));

    for (const QByteArray &component : {type, subtype}) {
        for (const char c : component) {
            const unsigned char byteValue = static_cast<unsigned char>(c);
            if (!isTchar(byteValue))
                return fail(MimeTypeError::InvalidCharacter,
                            QStringLiteral("invalid character '%1' (byte 0x%2)")
                                .arg(QChar::fromLatin1(c))
                                .arg(byteValue, 2, 16, QLatin1Char('0')));
        }
    }

    if (normalized)
        *normalized = QString::fromLatin1(bytes.toLower());
    if (diagnostic)
        diagnostic->clear();
    return MimeTypeError::None;
}

// ---------------------------------------------------------------------------
// Desktop file ID validation
// ---------------------------------------------------------------------------

DesktopIdError validateDesktopFileId(const QString &desktopFileId, QString *diagnostic)
{
    auto fail = [&diagnostic](DesktopIdError error, const QString &reason) {
        if (diagnostic)
            *diagnostic = reason;
        return error;
    };

    const QByteArray bytes = desktopFileId.toUtf8();
    if (bytes.isEmpty())
        return fail(DesktopIdError::Empty, QStringLiteral("empty desktop file id"));
    if (bytes.startsWith('/'))
        return fail(DesktopIdError::AbsolutePath, QStringLiteral("absolute path in desktop file id"));
    if (bytes.size() > kMaxDesktopFileIdBytes)
        return fail(DesktopIdError::TooLong, QStringLiteral("desktop file id exceeds %1 bytes").arg(kMaxDesktopFileIdBytes));

    const QList<QByteArray> components = bytes.split('/');
    for (const QByteArray &component : components) {
        if (component.isEmpty())
            return fail(DesktopIdError::EmptyComponent, QStringLiteral("empty path component"));
        if (component.size() > kMaxDesktopFileIdComponentBytes)
            return fail(DesktopIdError::TooLong, QStringLiteral("component exceeds %1 bytes").arg(kMaxDesktopFileIdComponentBytes));
        if (component == "." || component == "..")
            return fail(DesktopIdError::TraversalComponent, QStringLiteral("'.' or '..' component"));
        for (const char c : component) {
            const unsigned char byteValue = static_cast<unsigned char>(c);
            const bool alnum = (byteValue >= 'A' && byteValue <= 'Z') || (byteValue >= 'a' && byteValue <= 'z') || (byteValue >= '0' && byteValue <= '9');
            const bool allowedPunct = byteValue == '.' || byteValue == '_' || byteValue == '-';
            if (!alnum && !allowedPunct)
                return fail(DesktopIdError::InvalidCharacter,
                            QStringLiteral("invalid character '%1' (byte 0x%2)")
                                .arg(QChar::fromLatin1(c))
                                .arg(byteValue, 2, 16, QLatin1Char('0')));
        }
    }

    const QByteArray fileName = components.last();
    if (!fileName.endsWith(".desktop") || fileName.size() <= qsizetype(sizeof(".desktop") - 1))
        return fail(DesktopIdError::NotDesktopFile, QStringLiteral("id must name a '.desktop' file"));

    if (diagnostic)
        diagnostic->clear();
    return DesktopIdError::None;
}

// ---------------------------------------------------------------------------
// Desktop tool probing
// ---------------------------------------------------------------------------

DesktopToolReport probeDesktopTools(const QStringList &executableSearchPaths)
{
    DesktopToolReport report;

    for (const QString &root : executableSearchPaths) {
        if (root.isEmpty() || !root.startsWith(QLatin1Char('/'))) {
            report.diagnostics.append(QStringLiteral("skipping non-absolute search root '%1'").arg(root));
            continue;
        }
        // Normalize away trailing separators for a stable joined path.
        QString normalized = root;
        while (normalized.size() > 1 && normalized.endsWith(QLatin1Char('/')))
            normalized.chop(1);
        report.searchedRoots.append(normalized);

        struct stat rootStat {};
        if (::stat(normalized.toUtf8().constData(), &rootStat) != 0 || !S_ISDIR(rootStat.st_mode)) {
            report.diagnostics.append(QStringLiteral("search root '%1' is missing or not a directory").arg(normalized));
            continue;
        }

        for (qsizetype i = 0; i < 2; ++i) {
            ToolProbe &probe = (i == 0) ? report.xdgMime : report.gio;
            if (probe.found)
                continue; // earlier root wins (PATH precedence)

            const QString candidate = normalized + QLatin1Char('/') + probe.toolName;
            const QByteArray candidateBytes = candidate.toUtf8();

            struct stat st {};
            if (::stat(candidateBytes.constData(), &st) == 0) {
                if (!S_ISREG(st.st_mode)) {
                    report.diagnostics.append(QStringLiteral("'%1' is not a regular file").arg(candidate));
                    continue;
                }
                const bool anyExecBit = (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0;
                if (!anyExecBit) {
                    report.diagnostics.append(QStringLiteral("'%1' exists but no execute bit is set").arg(candidate));
                    continue;
                }
                if (::access(candidateBytes.constData(), X_OK) != 0) {
                    report.diagnostics.append(QStringLiteral("'%1' is not executable for this process").arg(candidate));
                    continue;
                }
                probe.found = true;
                probe.resolvedPath = candidate;
                continue;
            }

            const int statErrno = errno;
            struct stat lst {};
            if (::lstat(candidateBytes.constData(), &lst) == 0) {
                if (S_ISLNK(lst.st_mode))
                    report.diagnostics.append(QStringLiteral("'%1' is a dangling symlink").arg(candidate));
                else
                    report.diagnostics.append(QStringLiteral("'%1' exists but cannot be inspected").arg(candidate));
                continue;
            }
            if (statErrno != ENOENT && statErrno != ENOTDIR)
                report.diagnostics.append(QStringLiteral("cannot inspect '%1': %2")
                                              .arg(candidate, QString::fromLocal8Bit(::strerror(statErrno))));
        }
    }

    if (!report.anyAvailable())
        report.installHint = QStringLiteral(
            "Neither xdg-mime nor gio was found in the injected search paths. "
            "On Omarchy, xdg-mime ships with xdg-utils and gio with glib2; install one of them "
            "with the system package manager. This module never installs packages.");
    return report;
}

// ---------------------------------------------------------------------------
// Desktop entry parsing
// ---------------------------------------------------------------------------

namespace {

struct DesktopEntryFields {
    bool hasDesktopEntryGroup = false;
    QString type;
    QString name;
    QString exec;
    QString tryExec;
    QString icon;
    bool hidden = false;
    bool noDisplay = false;
    bool nameSeen = false;
    QStringList diagnostics;
};

DesktopEntryFields parseDesktopEntry(const QByteArray &content)
{
    DesktopEntryFields fields;
    QString currentGroup;

    const QList<QByteArray> lines = splitLines(content);
    for (int lineNumber = 0; lineNumber < lines.size(); ++lineNumber) {
        QByteArray line = stripAsciiSpaces(lines[lineNumber]);
        if (line.isEmpty())
            continue;
        if (line.startsWith('#'))
            continue;
        const QString where = QStringLiteral("line %1").arg(lineNumber + 1);

        if (line.startsWith('[')) {
            if (!line.endsWith(']') || line.size() < 3) {
                fields.diagnostics.append(QStringLiteral("%1: malformed group header").arg(where));
                currentGroup.clear();
                continue;
            }
            currentGroup = QString::fromUtf8(line.mid(1, line.size() - 2)).trimmed();
            if (currentGroup == QLatin1String("Desktop Entry"))
                fields.hasDesktopEntryGroup = true;
            continue;
        }

        const qsizetype equals = line.indexOf('=');
        if (equals < 0) {
            fields.diagnostics.append(QStringLiteral("%1: malformed line (no '=' found)").arg(where));
            continue;
        }
        const QByteArray keyBytes = stripAsciiSpaces(line.left(equals));
        const QByteArray valueBytes = stripAsciiSpaces(line.mid(equals + 1));
        const QString key = QString::fromUtf8(keyBytes);
        if (key.isEmpty()) {
            fields.diagnostics.append(QStringLiteral("%1: empty key").arg(where));
            continue;
        }

        if (currentGroup != QLatin1String("Desktop Entry"))
            continue; // [Desktop Action ...] and unknown groups are out of scope

        // Duplicate detection: first value wins (the spec leaves this
        // undefined); silently taking the last value is how association
        // hijacks happen.
        static const QSet<QString> knownKeys = {
            QStringLiteral("Type"), QStringLiteral("Name"), QStringLiteral("Exec"),
            QStringLiteral("TryExec"), QStringLiteral("Icon"),
            QStringLiteral("Hidden"), QStringLiteral("NoDisplay"),
        };
        if (!knownKeys.contains(key))
            continue;

        auto unescape = [&fields](const QByteArray &value) {
            return unescapeDesktopValue(value, &fields.diagnostics);
        };
        auto parseBool = [&fields, &where](const QByteArray &value) {
            const QByteArray lowered = value.toLower();
            if (lowered == "true")
                return true;
            if (lowered == "false")
                return false;
            fields.diagnostics.append(QStringLiteral("%1: invalid boolean value '%2' (treated as false)")
                                          .arg(where, QString::fromUtf8(value)));
            return false;
        };

        if (key == QLatin1String("Type")) {
            if (!fields.type.isNull()) {
                fields.diagnostics.append(QStringLiteral("%1: duplicate key 'Type' (first value kept)").arg(where));
                continue;
            }
            fields.type = unescape(valueBytes);
        } else if (key == QLatin1String("Name")) {
            if (fields.nameSeen) {
                fields.diagnostics.append(QStringLiteral("%1: duplicate key 'Name' (first value kept)").arg(where));
                continue;
            }
            fields.nameSeen = true;
            fields.name = unescape(valueBytes);
        } else if (key == QLatin1String("Exec")) {
            if (!fields.exec.isNull()) {
                fields.diagnostics.append(QStringLiteral("%1: duplicate key 'Exec' (first value kept)").arg(where));
                continue;
            }
            fields.exec = unescape(valueBytes);
        } else if (key == QLatin1String("TryExec")) {
            if (!fields.tryExec.isNull()) {
                fields.diagnostics.append(QStringLiteral("%1: duplicate key 'TryExec' (first value kept)").arg(where));
                continue;
            }
            fields.tryExec = unescape(valueBytes);
        } else if (key == QLatin1String("Icon")) {
            if (!fields.icon.isNull()) {
                fields.diagnostics.append(QStringLiteral("%1: duplicate key 'Icon' (first value kept)").arg(where));
                continue;
            }
            fields.icon = unescape(valueBytes);
        } else if (key == QLatin1String("Hidden")) {
            fields.hidden = parseBool(valueBytes);
        } else if (key == QLatin1String("NoDisplay")) {
            fields.noDisplay = parseBool(valueBytes);
        }
    }

    return fields;
}

} // namespace

DesktopEntryRead readDesktopEntry(const QString &desktopFileId,
                                  const QStringList &desktopEntryRoots,
                                  const QString &sourceAssociationFile)
{
    QString idDiagnostic;
    if (validateDesktopFileId(desktopFileId, &idDiagnostic) != DesktopIdError::None)
        return {DesktopEntryReadKind::Malformed, {}, QStringLiteral("invalid desktop file id: %1").arg(idDiagnostic)};

    DesktopEntryRead sawEscape;
    sawEscape.kind = DesktopEntryReadKind::NotFound;
    bool sawEscapeRoot = false;

    for (const QString &rootInput : desktopEntryRoots) {
        if (rootInput.isEmpty() || !rootInput.startsWith(QLatin1Char('/')))
            continue;
        QString root = rootInput;
        while (root.size() > 1 && root.endsWith(QLatin1Char('/')))
            root.chop(1);
        const QString candidate = root + QLatin1Char('/') + desktopFileId;
        const QByteArray candidateBytes = candidate.toUtf8();

        struct stat plainStat {};
        if (::lstat(candidateBytes.constData(), &plainStat) != 0)
            // Missing or unreadable candidates are "not in this root"; the
            // caller reports the aggregate not-found case.
            continue;

        QByteArray pathToRead = candidateBytes;
        struct stat st = plainStat;

        if (S_ISLNK(plainStat.st_mode)) {
            char *resolved = ::realpath(candidateBytes.constData(), nullptr);
            if (resolved == nullptr)
                continue; // dangling symlink: not installed
            char *rootResolved = ::realpath(root.toUtf8().constData(), nullptr);
            if (rootResolved == nullptr) {
                ::free(resolved);
                continue; // root vanished mid-scan; nothing to contain against
            }
            const QByteArray filePath = QByteArray(resolved);
            QByteArray rootPath = QByteArray(rootResolved);
            rootPath.append('/');
            const bool inside = filePath.startsWith(rootPath);
            ::free(resolved);
            ::free(rootResolved);
            if (!inside) {
                sawEscapeRoot = true;
                sawEscape.diagnostic = QStringLiteral("'%1' resolves outside root '%2' (rejected)")
                                           .arg(candidate, root);
                continue;
            }
            if (::stat(filePath.constData(), &st) != 0 || !S_ISREG(st.st_mode))
                continue;
            pathToRead = filePath;
        } else if (!S_ISREG(plainStat.st_mode)) {
            continue; // directories and fifos named like desktop files are not handlers
        }

        if (st.st_size > kMaxDesktopEntryBytes)
            continue; // oversized: not a desktop entry

        QByteArray content;
        QString readError;
        if (readFileCapped(pathToRead, kMaxDesktopEntryBytes, &content, &readError) != CappedReadResult::Ok)
            continue;

        const DesktopEntryFields fields = parseDesktopEntry(content);

        if (!fields.hasDesktopEntryGroup)
            return {DesktopEntryReadKind::Malformed, {}, QStringLiteral("'%1' has no [Desktop Entry] group").arg(candidate)};
        if (fields.type.isNull())
            return {DesktopEntryReadKind::Malformed, {}, QStringLiteral("'%1': missing Type key").arg(candidate)};
        if (fields.type != QLatin1String("Application"))
            return {DesktopEntryReadKind::Malformed, {},
                    QStringLiteral("'%1': Type '%2' is not Application").arg(candidate, fields.type)};
        if (fields.hidden)
            return {DesktopEntryReadKind::Hidden, {}, QStringLiteral("'%1': Hidden=true (treated as uninstalled)").arg(candidate)};
        if (!fields.nameSeen)
            return {DesktopEntryReadKind::Malformed, {}, QStringLiteral("'%1': missing Name key").arg(candidate)};
        if (fields.name.trimmed().isEmpty())
            return {DesktopEntryReadKind::Malformed, {}, QStringLiteral("'%1': empty Name key").arg(candidate)};

        DesktopEntryInfo info;
        info.desktopFileId = desktopFileId;
        info.path = QString::fromUtf8(pathToRead);
        info.name = fields.name;
        info.exec = fields.exec;
        info.tryExec = fields.tryExec;
        info.icon = fields.icon;
        info.noDisplay = fields.noDisplay;
        info.sourceAssociationFile = sourceAssociationFile;

        QStringList diagnostics;
        for (const QString &note : fields.diagnostics)
            diagnostics.append(QStringLiteral("%1: %2").arg(candidate, note));
        return {DesktopEntryReadKind::Found, info, QString(), diagnostics};
    }

    if (sawEscapeRoot)
        return {DesktopEntryReadKind::EscapedRoot, {}, sawEscape.diagnostic};
    return {DesktopEntryReadKind::NotFound, {},
            QStringLiteral("desktop entry '%1' not found in the injected roots").arg(desktopFileId)};
}

// ---------------------------------------------------------------------------
// mimeapps.list parsing
// ---------------------------------------------------------------------------

namespace {

struct AssociationTables {
    // normalized (lowercased) MIME type -> desktop file ids, in list order
    QHash<QString, QStringList> defaults;
    QHash<QString, QString> defaultsSource;   // file that defined the default
    QHash<QString, QStringList> added;
    QHash<QString, QString> addedSource;
    QHash<QString, QStringList> removed;      // per-MIME-type filter for Added
    int filesRead = 0;
    int filesFailed = 0;
    QStringList diagnostics;
};

// Splits an association value into validated desktop file ids. Empty tokens
// (double semicolons, trailing semicolons) are dropped silently; invalid
// tokens are dropped with diagnostics. The candidate count is capped.
QStringList parseAssociationValue(const QByteArray &value,
                                  const QString &where,
                                  QStringList *diagnostics)
{
    QStringList ids;
    const QList<QByteArray> tokens = value.split(';');
    for (const QByteArray &rawToken : tokens) {
        if (ids.size() >= kMaxAssociationCandidates) {
            diagnostics->append(QStringLiteral("%1: more than %2 association candidates; extra entries ignored")
                                    .arg(where).arg(kMaxAssociationCandidates));
            break;
        }
        const QByteArray token = stripAsciiSpaces(rawToken);
        if (token.isEmpty())
            continue; // trailing/double ';' is idiomatic
        const QString id = QString::fromUtf8(token);
        QString idDiagnostic;
        if (validateDesktopFileId(id, &idDiagnostic) != DesktopIdError::None) {
            diagnostics->append(QStringLiteral("%1: ignoring invalid desktop file id '%2' (%3)")
                                    .arg(where, id, idDiagnostic));
            continue;
        }
        ids.append(id);
    }
    return ids;
}

AssociationTables parseAssociationTables(const QStringList &files)
{
    AssociationTables tables;
    for (const QString &file : files) {
        const QString where = QStringLiteral("%1").arg(file);
        const QByteArray fileBytes = file.toUtf8();

        // Size-cap before reading: refuse to slurp an unbounded file.
        struct stat st {};
        if (::stat(fileBytes.constData(), &st) != 0) {
            tables.filesFailed++;
            tables.diagnostics.append(QStringLiteral("%1: cannot open (%2)").arg(where, QString::fromLocal8Bit(::strerror(errno))));
            continue;
        }
        if (!S_ISREG(st.st_mode)) {
            tables.filesFailed++;
            tables.diagnostics.append(QStringLiteral("%1: not a regular file").arg(where));
            continue;
        }
        if (st.st_size > kMaxMimeAppsFileBytes) {
            tables.filesFailed++;
            tables.diagnostics.append(QStringLiteral("%1: exceeds the %2 byte limit (%3 bytes); skipped")
                                          .arg(where).arg(kMaxMimeAppsFileBytes).arg(st.st_size));
            continue;
        }

        QByteArray content;
        QString readError;
        if (readFileCapped(fileBytes, kMaxMimeAppsFileBytes, &content, &readError) != CappedReadResult::Ok) {
            tables.filesFailed++;
            tables.diagnostics.append(QStringLiteral("%1: cannot read (%2)").arg(where, readError));
            continue;
        }

        enum class Group { Ignored, Default, Added, Removed };
        Group currentGroup = Group::Ignored;
        QSet<QString> fileSeenKeys; // per-file duplicate key detection

        const QList<QByteArray> lines = splitLines(content);
        for (int lineNumber = 0; lineNumber < lines.size(); ++lineNumber) {
            const QByteArray rawLine = stripAsciiSpaces(lines[lineNumber]);
            if (rawLine.isEmpty() || rawLine.startsWith('#'))
                continue;
            const QString lineWhere = QStringLiteral("%1:%2").arg(where).arg(lineNumber + 1);

            if (rawLine.startsWith('[')) {
                if (!rawLine.endsWith(']') || rawLine.size() < 3) {
                    tables.diagnostics.append(QStringLiteral("%1: malformed group header").arg(lineWhere));
                    currentGroup = Group::Ignored;
                    continue;
                }
                const QString group = QString::fromUtf8(rawLine.mid(1, rawLine.size() - 2)).trimmed();
                if (group == QLatin1String("Default Applications"))
                    currentGroup = Group::Default;
                else if (group == QLatin1String("Added Associations"))
                    currentGroup = Group::Added;
                else if (group == QLatin1String("Removed Associations"))
                    currentGroup = Group::Removed;
                else
                    currentGroup = Group::Ignored; // unknown groups are out of scope
                continue;
            }

            const qsizetype equals = rawLine.indexOf('=');
            if (equals < 0) {
                tables.diagnostics.append(QStringLiteral("%1: malformed line (no '=' found)").arg(lineWhere));
                continue;
            }
            const QByteArray keyBytes = stripAsciiSpaces(rawLine.left(equals));
            const QByteArray valueBytes = stripAsciiSpaces(rawLine.mid(equals + 1));
            if (keyBytes.isEmpty()) {
                tables.diagnostics.append(QStringLiteral("%1: empty MIME type key").arg(lineWhere));
                continue;
            }
            // Normalize the key to lowercase for comparison (MIME types are
            // case-insensitive), then validate it.
            const QString rawKey = QString::fromUtf8(keyBytes);
            const QString mimeType = rawKey.toLower();
            QString keyDiagnostic;
            if (validateMimeType(mimeType, nullptr, &keyDiagnostic) != MimeTypeError::None) {
                tables.diagnostics.append(QStringLiteral("%1: invalid MIME type key '%2'; line ignored (%3)")
                                              .arg(lineWhere, rawKey, keyDiagnostic));
                continue;
            }
            if (currentGroup == Group::Ignored)
                continue;

            const QString uniqueKey = QStringLiteral("%1:%2").arg(int(currentGroup)).arg(mimeType);
            if (fileSeenKeys.contains(uniqueKey)) {
                tables.diagnostics.append(QStringLiteral("%1: duplicate association for '%2'; first value kept")
                                              .arg(lineWhere, mimeType));
                continue;
            }
            fileSeenKeys.insert(uniqueKey);

            const QStringList ids = parseAssociationValue(valueBytes, lineWhere, &tables.diagnostics);
            if (valueBytes.isEmpty())
                tables.diagnostics.append(QStringLiteral("%1: empty association value for '%2' (treated as explicitly empty)")
                                              .arg(lineWhere, mimeType));

            switch (currentGroup) {
            case Group::Default:
                if (!tables.defaults.contains(mimeType)) {
                    tables.defaults.insert(mimeType, ids);
                    tables.defaultsSource.insert(mimeType, file);
                } else {
                    tables.diagnostics.append(QStringLiteral("%1: default for '%2' already provided by '%3'; later file ignored (precedence)")
                                                  .arg(lineWhere, mimeType, tables.defaultsSource.value(mimeType)));
                }
                break;
            case Group::Added:
                if (!tables.added.contains(mimeType)) {
                    tables.added.insert(mimeType, ids);
                    tables.addedSource.insert(mimeType, file);
                } else {
                    tables.diagnostics.append(QStringLiteral("%1: added association for '%2' already provided by '%3'; later file ignored (precedence)")
                                                  .arg(lineWhere, mimeType, tables.addedSource.value(mimeType)));
                }
                break;
            case Group::Removed:
                tables.removed[mimeType].append(ids);
                break;
            case Group::Ignored:
                break;
            }
        }
        tables.filesRead++;
    }
    return tables;
}

QString missingHandlerHint(const QString &mimeType)
{
    return QStringLiteral(
        "No application that can open '%1' was found in the injected configuration. "
        "Install one with the system package manager, then set the default with: "
        "xdg-mime default <desktop-file-id> '%1'. This module never installs packages.")
        .arg(mimeType);
}

} // namespace

MimeOpenWithResult resolveDefaultHandler(const QString &mimeType,
                                         const MimeAssociationRoots &roots)
{
    MimeOpenWithResult result;

    QString normalized;
    QString mimeDiagnostic;
    if (validateMimeType(mimeType, &normalized, &mimeDiagnostic) != MimeTypeError::None) {
        result.kind = MimeResolutionKind::InvalidMimeType;
        result.diagnostics.append(mimeDiagnostic);
        return result;
    }
    result.mimeType = normalized;

    QStringList preDiagnostics;
    if (roots.mimeAppsListFiles.isEmpty())
        preDiagnostics.append(QStringLiteral("no association files were injected"));

    AssociationTables tables = parseAssociationTables(roots.mimeAppsListFiles);
    result.diagnostics = preDiagnostics;
    result.diagnostics.append(tables.diagnostics);
    result.associationFilesRead = tables.filesRead;

    if (tables.filesRead == 0) {
        result.kind = MimeResolutionKind::NoAssociationFiles;
        result.installHint = QStringLiteral(
            "No readable mimeapps.list was available. Check that the injected "
            "configuration directories exist; this module never falls back to the host system's configuration.");
        return result;
    }

    const bool mentionedInDefaults = tables.defaults.contains(normalized);
    const bool mentionedInAdded = tables.added.contains(normalized);
    if (!mentionedInDefaults && !mentionedInAdded) {
        result.kind = MimeResolutionKind::UnknownMimeType;
        result.diagnostics.append(QStringLiteral("no association for '%1' in the injected configuration").arg(normalized));
        result.installHint = missingHandlerHint(normalized);
        return result;
    }

    auto tryCandidates = [&result, &roots](const QStringList &candidates,
                                           const QString &sourceFile,
                                           bool isAddedFallback) -> bool {
        for (const QString &candidate : candidates) {
            const DesktopEntryRead read = readDesktopEntry(candidate, roots.desktopEntryRoots, sourceFile);
            result.diagnostics.append(read.diagnostics);
            if (read.kind == DesktopEntryReadKind::Found) {
                result.kind = MimeResolutionKind::Resolved;
                result.handler = read.info;
                result.usedAddedAssociations = isAddedFallback;
                result.installHint.clear();
                return true;
            }
            result.diagnostics.append(read.diagnostic);
        }
        return false;
    };

    // 1) [Default Applications] — the explicit default wins when usable.
    if (mentionedInDefaults) {
        const QStringList defaultCandidates = tables.defaults.value(normalized);
        if (defaultCandidates.isEmpty())
            result.diagnostics.append(QStringLiteral("'%1' has an empty default association list; trying added associations")
                                          .arg(normalized));
        else if (tryCandidates(defaultCandidates, tables.defaultsSource.value(normalized), /*isAddedFallback=*/false))
            return result;
        else
            result.diagnostics.append(QStringLiteral("no default handler for '%1' could be resolved; trying added associations")
                                          .arg(normalized));
    }

    // 2) [Added Associations], with [Removed Associations] filtered out.
    if (mentionedInAdded) {
        QStringList addedCandidates = tables.added.value(normalized);
        const QStringList removedIds = tables.removed.value(normalized);
        if (!removedIds.isEmpty()) {
            QStringList filtered;
            for (const QString &id : addedCandidates) {
                if (removedIds.contains(id))
                    result.diagnostics.append(QStringLiteral("filtered removed application '%1' for '%2'").arg(id, normalized));
                else
                    filtered.append(id);
            }
            addedCandidates = filtered;
        }
        if (tryCandidates(addedCandidates, tables.addedSource.value(normalized), /*isAddedFallback=*/true))
            return result;
    }

    // 3) Associations exist but nothing usable: missing handler.
    result.kind = MimeResolutionKind::MissingHandler;
    result.installHint = missingHandlerHint(normalized);
    return result;
}

} // namespace files::integrations
