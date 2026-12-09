// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/settings_archive_import.h"

#include "settings/preference_adapters.h"
#include "settings/raw_json_values.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace files::settings {
namespace {

constexpr qint64 kJournalLimit = 24 * 1024 * 1024;
const QString kEntries = QStringLiteral("entries");
const QString kLegacyWindowsRows = QStringLiteral("legacyWindowsRows");

struct StoreTarget {
    QString id;
    QString fileName;
    SettingsStoreArea area = SettingsStoreArea::Config;
};

QString configDirectory(const SettingsRoots &roots)
{
    return roots.appConfigDir();
}

QString dataDirectory(const SettingsRoots &roots)
{
    return roots.appDataDir();
}

QString areaDirectory(const SettingsRoots &roots, SettingsStoreArea area)
{
    return area == SettingsStoreArea::Config ? configDirectory(roots) : dataDirectory(roots);
}

int openDirectoryNoFollow(const QString &path, int *error)
{
    if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null)) {
        *error = EINVAL;
        return -1;
    }
    int fd = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        *error = errno;
        return -1;
    }
    const QStringList components = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &component : components) {
        const QByteArray part = QFile::encodeName(component);
        const int next = ::openat(fd, part.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0) {
            *error = errno;
            ::close(fd);
            return -1;
        }
        ::close(fd);
        fd = next;
    }
    *error = 0;
    return fd;
}

int ensureDirectoryTreeNoFollow(const QString &path)
{
    if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null))
        return EINVAL;
    int fd = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return errno;
    const QStringList components = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &component : components) {
        const QByteArray part = QFile::encodeName(component);
        int next = ::openat(fd, part.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0 && errno == ENOENT) {
            if (::mkdirat(fd, part.constData(), 0700) != 0 && errno != EEXIST) {
                const int saved = errno;
                ::close(fd);
                return saved;
            }
            next = ::openat(fd, part.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        }
        if (next < 0) {
            const int saved = errno;
            ::close(fd);
            return saved;
        }
        ::close(fd);
        fd = next;
    }
    ::close(fd);
    return 0;
}

QString errnoMessage(const QString &operation, int error)
{
    return QStringLiteral("%1: %2").arg(operation, QString::fromLocal8Bit(std::strerror(error)));
}

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool writeAll(int fd, const QByteArray &bytes, int *error)
{
    qint64 offset = 0;
    while (offset < bytes.size()) {
        const ssize_t written = ::write(fd, bytes.constData() + offset,
                                        static_cast<size_t>(bytes.size() - offset));
        if (written < 0) {
            if (errno == EINTR)
                continue;
            *error = errno;
            return false;
        }
        if (written == 0) {
            *error = EIO;
            return false;
        }
        offset += written;
    }
    return true;
}

bool readFileAt(int directoryFd, const QString &name, QByteArray *bytes,
                bool *exists, QString *error)
{
    const QByteArray native = QFile::encodeName(name);
    const int fd = ::openat(directoryFd, native.constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno == ENOENT) {
            *exists = false;
            bytes->clear();
            return true;
        }
        return fail(error, errnoMessage(QStringLiteral("open %1").arg(name), errno));
    }
    struct stat info{};
    if (::fstat(fd, &info) != 0) {
        const int saved = errno;
        ::close(fd);
        return fail(error, errnoMessage(QStringLiteral("stat %1").arg(name), saved));
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0 || info.st_size > kJournalLimit) {
        ::close(fd);
        return fail(error, QStringLiteral("%1 is not a bounded regular file").arg(name));
    }
    QByteArray content;
    content.reserve(static_cast<int>(info.st_size));
    char buffer[16384];
    for (;;) {
        const ssize_t count = ::read(fd, buffer, sizeof(buffer));
        if (count == 0)
            break;
        if (count < 0) {
            if (errno == EINTR)
                continue;
            const int saved = errno;
            ::close(fd);
            return fail(error, errnoMessage(QStringLiteral("read %1").arg(name), saved));
        }
        if (content.size() + count > kJournalLimit) {
            ::close(fd);
            return fail(error, QStringLiteral("%1 exceeds bounded read size").arg(name));
        }
        content.append(buffer, static_cast<int>(count));
    }
    ::close(fd);
    *bytes = content;
    *exists = true;
    return true;
}

bool writeFileAt(int directoryFd, const QString &name, const QByteArray &bytes,
                 QString *error)
{
    const QByteArray native = QFile::encodeName(name);
    const int fd = ::openat(directoryFd, native.constData(),
                            O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return fail(error, errnoMessage(QStringLiteral("create %1").arg(name), errno));
    int writeError = 0;
    const bool wrote = writeAll(fd, bytes, &writeError);
    if (!wrote || ::fsync(fd) != 0) {
        const int saved = wrote ? errno : writeError;
        ::close(fd);
        ::unlinkat(directoryFd, native.constData(), 0);
        return fail(error, errnoMessage(QStringLiteral("write %1").arg(name), saved));
    }
    if (::close(fd) != 0) {
        const int saved = errno;
        ::unlinkat(directoryFd, native.constData(), 0);
        return fail(error, errnoMessage(QStringLiteral("close %1").arg(name), saved));
    }
    if (::fsync(directoryFd) != 0)
        return fail(error, errnoMessage(QStringLiteral("fsync directory for %1").arg(name), errno));
    return true;
}

bool removeFileAt(int directoryFd, const QString &name, QString *error)
{
    const QByteArray native = QFile::encodeName(name);
    if (::unlinkat(directoryFd, native.constData(), 0) != 0 && errno != ENOENT)
        return fail(error, errnoMessage(QStringLiteral("remove %1").arg(name), errno));
    if (::fsync(directoryFd) != 0)
        return fail(error, errnoMessage(QStringLiteral("fsync transaction directory"), errno));
    return true;
}

QVector<StoreTarget> targetsFor(const ImportPlan &plan)
{
    QVector<StoreTarget> targets;
    if (plan.rawObjectDocuments.contains(QStringLiteral("user_settings.json")))
        targets.append({QStringLiteral("settings"), QStringLiteral("user_settings.json"), SettingsStoreArea::Config});
    if (plan.rawObjectDocuments.contains(QStringLiteral("filetags.json")))
        targets.append({QStringLiteral("definitions"), QStringLiteral("filetags.json"), SettingsStoreArea::Config});
    // Marker keys are inserted by makeImportPlan even for empty array members.
    const bool hasLayouts = plan.rawObjectDocuments.contains(QStringLiteral("user_settings.db"));
    const bool hasTags = plan.rawObjectDocuments.contains(QStringLiteral("filetags.db"));
    const bool hasPins = plan.rawObjectDocuments.contains(QStringLiteral("pinned_folders.json"));
    if (hasLayouts)
        targets.append({QStringLiteral("layouts"), QStringLiteral("layout_preferences.json"), SettingsStoreArea::Config});
    if (hasTags)
        targets.append({QStringLiteral("associations"), QStringLiteral("file_tags.json"), SettingsStoreArea::Data});
    if (hasPins)
        targets.append({QStringLiteral("pins"), QStringLiteral("pinned_folders.json"), SettingsStoreArea::Data});
    return targets;
}

bool decodeArray(const SettingsStore &store, const QString &key, QVector<JsonToken> *rows,
                 QString *error)
{
    const std::optional<JsonToken> token = store.rawValue(key);
    if (!token) {
        rows->clear();
        return true;
    }
    bool ok = false;
    *rows = raw_json::arrayElements(*token, &ok);
    if (!ok || token->kind != JsonKind::Array)
        return fail(error, QStringLiteral("existing %1 is not a valid JSON array; refusing import").arg(key));
    return true;
}

QString rowKey(const FlatJsonObject &object, const QString &key)
{
    const JsonToken *token = object.find(key);
    if (!token)
        return {};
    bool ok = false;
    const QString value = token->toString(&ok);
    return ok ? value : QString();
}

QVector<JsonToken> mergeObjectRows(const QVector<JsonToken> &existing,
                                   const QVector<JsonToken> &incoming,
                                   const QString &keyName)
{
    QVector<JsonToken> merged = existing;
    for (const JsonToken &incomingToken : incoming) {
        FlatJsonObject incomingObject = raw_json::objectValue(incomingToken, nullptr);
        const QString key = rowKey(incomingObject, keyName);
        int match = -1;
        if (key.isEmpty() && merged.contains(incomingToken))
            continue;
        if (!key.isEmpty()) {
            for (int i = 0; i < merged.size(); ++i) {
                if (merged.at(i).kind != JsonKind::Object)
                    continue;
                FlatJsonObject candidate = raw_json::objectValue(merged.at(i), nullptr);
                if (rowKey(candidate, keyName) == key) {
                    match = i;
                    break;
                }
            }
        }
        if (match < 0) {
            merged.append(incomingToken);
        } else {
            FlatJsonObject combined = raw_json::objectValue(merged.at(match), nullptr);
            for (const JsonMember &member : incomingObject.members())
                combined.set(member.key, member.value);
            merged[match] = raw_json::makeObjectToken(combined);
        }
    }
    return merged;
}

QVector<JsonToken> mergeOpaqueRows(const QVector<JsonToken> &existing,
                                   const QVector<JsonToken> &incoming)
{
    QVector<JsonToken> merged = existing;
    for (const JsonToken &row : incoming) {
        if (!merged.contains(row))
            merged.append(row);
    }
    return merged;
}

bool mergePinnedRows(const QVector<JsonToken> &existing, const QVector<JsonToken> &incoming,
                     QVector<JsonToken> *result, QString *error)
{
    *result = existing;
    for (const JsonToken &incomingRow : incoming) {
        QString incomingPath;
        FlatJsonObject incomingObject;
        if (incomingRow.kind == JsonKind::String) {
            bool ok = false;
            incomingPath = incomingRow.toString(&ok);
            if (!ok || normalizedAbsolutePath(incomingPath).isEmpty())
                return fail(error, QStringLiteral("pinned_folders entries must contain absolute Linux paths"));
        } else if (incomingRow.kind == JsonKind::Object) {
            incomingObject = raw_json::objectValue(incomingRow, nullptr);
            incomingPath = rowKey(incomingObject, QStringLiteral("path"));
            if (normalizedAbsolutePath(incomingPath).isEmpty())
                return fail(error, QStringLiteral("pinned_folders object path must be absolute"));
        } else {
            return fail(error, QStringLiteral("pinned_folders entries must be strings or objects"));
        }
        const QString normalized = normalizedAbsolutePath(incomingPath);
        int match = -1;
        for (int i = 0; i < result->size(); ++i) {
            QString candidatePath;
            if (result->at(i).kind == JsonKind::String) {
                bool ok = false;
                candidatePath = result->at(i).toString(&ok);
                if (!ok) continue;
            } else if (result->at(i).kind == JsonKind::Object) {
                candidatePath = rowKey(raw_json::objectValue(result->at(i), nullptr), QStringLiteral("path"));
            }
            if (normalizedAbsolutePath(candidatePath) == normalized) {
                match = i;
                break;
            }
        }
        if (match < 0) {
            if (incomingRow.kind == JsonKind::Object) {
                incomingObject.set(QStringLiteral("path"), JsonToken::fromString(normalized));
                result->append(raw_json::makeObjectToken(incomingObject));
            } else {
                result->append(JsonToken::fromString(normalized));
            }
        } else if (incomingRow.kind == JsonKind::Object) {
            FlatJsonObject combined = result->at(match).kind == JsonKind::Object
                ? raw_json::objectValue(result->at(match), nullptr) : FlatJsonObject();
            for (const JsonMember &member : incomingObject.members())
                combined.set(member.key, member.value);
            combined.set(QStringLiteral("path"), JsonToken::fromString(normalized));
            (*result)[match] = raw_json::makeObjectToken(combined);
        }
    }
    return true;
}

bool validateTargetShape(const SettingsStore &store, const StoreTarget &target, QString *error)
{
    QStringList arrayKeys;
    if (target.id == QStringLiteral("definitions"))
        arrayKeys = {QStringLiteral("FileTagList")};
    else if (target.id == QStringLiteral("layouts") || target.id == QStringLiteral("associations"))
        arrayKeys = {kEntries, kLegacyWindowsRows};
    else if (target.id == QStringLiteral("pins"))
        arrayKeys = {kEntries};
    for (const QString &key : arrayKeys) {
        QVector<JsonToken> rows;
        if (!decodeArray(store, key, &rows, error))
            return false;
    }
    return true;
}

bool mergeForTarget(SettingsStore &store, const StoreTarget &target,
                    const ImportPlan &plan, QString *error)
{
    if (target.id == QStringLiteral("settings")) {
        const FlushResult flushed = store.update([&](SettingsStore &current) {
            for (const JsonMember &member : plan.userSettings.members())
                current.setRaw(member.key, member.value);
        });
        if (!flushed.ok)
            return fail(error, flushed.error.message);
        return true;
    }

    if (target.id == QStringLiteral("definitions")) {
        const FlatJsonObject &incomingObject = plan.rawObjectDocuments.value(QStringLiteral("filetags.json"));
        QVector<JsonToken> incomingDefinitions = plan.tagDefinitions;
        bool malformed = false;
        const FlushResult flushed = store.update([&](SettingsStore &current) {
            for (const JsonMember &member : incomingObject.members()) {
                if (member.key == QStringLiteral("$schemaVersion"))
                    continue;
                if (member.key != QStringLiteral("FileTagList")) {
                    current.setRaw(member.key, member.value);
                    continue;
                }
                QVector<JsonToken> existing;
                if (!decodeArray(current, member.key, &existing, error)) {
                    malformed = true;
                    return;
                }
                current.setRaw(member.key, raw_json::makeArrayToken(
                    mergeObjectRows(existing, incomingDefinitions, QStringLiteral("Uid"))));
            }
        });
        if (malformed)
            return false;
        if (!flushed.ok)
            return fail(error, flushed.error.message);
        return true;
    }

    if (target.id == QStringLiteral("layouts") || target.id == QStringLiteral("associations")) {
        bool malformed = false;
        const QVector<JsonToken> portable = target.id == QStringLiteral("layouts")
            ? plan.importableLayoutEntries : plan.importableTagAssociations;
        const QVector<JsonToken> opaque = plan.layoutRows.isEmpty() && target.id == QStringLiteral("layouts")
            ? QVector<JsonToken>() : (target.id == QStringLiteral("layouts") ? plan.layoutRows : plan.taggedFileRows);
        const FlushResult flushed = store.update([&](SettingsStore &current) {
            if (!portable.isEmpty()) {
                QVector<JsonToken> existing;
                if (!decodeArray(current, kEntries, &existing, error)) {
                    malformed = true;
                    return;
                }
                const QString key = target.id == QStringLiteral("layouts")
                    ? QStringLiteral("lastKnownPath") : QStringLiteral("path");
                current.setRaw(kEntries, raw_json::makeArrayToken(mergeObjectRows(existing, portable, key)));
            }
            if (!opaque.isEmpty()) {
                QVector<JsonToken> existing;
                if (!decodeArray(current, kLegacyWindowsRows, &existing, error)) {
                    malformed = true;
                    return;
                }
                current.setRaw(kLegacyWindowsRows, raw_json::makeArrayToken(mergeOpaqueRows(existing, opaque)));
            }
        });
        if (malformed)
            return false;
        if (!flushed.ok)
            return fail(error, flushed.error.message);
        return true;
    }

    if (target.id == QStringLiteral("pins")) {
        const FlatJsonObject incoming = plan.rawObjectDocuments.value(QStringLiteral("pinned_folders.json"));
        bool malformed = false;
        const FlushResult flushed = store.update([&](SettingsStore &current) {
            for (const JsonMember &member : incoming.members()) {
                if (member.key == QStringLiteral("$schemaVersion"))
                    continue;
                if (member.key != kEntries) {
                    current.setRaw(member.key, member.value);
                    continue;
                }
                QVector<JsonToken> oldRows;
                QVector<JsonToken> newRows;
                bool newRowsOk = false;
                if (!decodeArray(current, kEntries, &oldRows, error)
                    || member.value.kind != JsonKind::Array) {
                    malformed = true;
                    return;
                }
                newRows = raw_json::arrayElements(member.value, &newRowsOk);
                if (!newRowsOk) {
                    malformed = true;
                    return;
                }
                QVector<JsonToken> merged;
                if (!mergePinnedRows(oldRows, newRows, &merged, error)) {
                    malformed = true;
                    return;
                }
                current.setRaw(kEntries, raw_json::makeArrayToken(merged));
            }
        });
        if (malformed)
            return false;
        if (!flushed.ok)
            return fail(error, flushed.error.message);
        return true;
    }

    return fail(error, QStringLiteral("unknown import target"));
}

bool applyTargets(const SettingsRoots &roots, const ImportPlan &plan,
                  const QVector<StoreTarget> &targets, const QString &id,
                  ArchiveImportOptions &options, ArchiveImportResult *result,
                  int alreadyCommitted)
{
    int completed = alreadyCommitted;
    for (const StoreTarget &target : targets) {
        SettingsStore store(roots, target.fileName, target.area, options.storeOptions);
        const SettingsDiagnostic loaded = store.load();
        if (store.isReadOnly())
            return fail(&result->error, loaded.message.isEmpty()
                ? QStringLiteral("%1 store is read-only").arg(target.fileName) : loaded.message);
        QString error;
        if (!mergeForTarget(store, target, plan, &error))
            return fail(&result->error, error.isEmpty()
                ? QStringLiteral("could not merge %1").arg(target.fileName) : error);
        result->committedStores.append(target.fileName);
        ++completed;
        if (options.interrupt && options.interrupt(ArchiveImportStage::AfterStoreWrite, completed)) {
            result->recoveryRequired = true;
            result->transactionId = id;
            return fail(&result->error, QStringLiteral("injected interruption after %1; durable journal requires roll-forward")
                                           .arg(target.fileName));
        }
    }
    return true;
}

bool finishTransaction(int transactionsFd, const QString &id, QString *error)
{
    if (!removeFileAt(transactionsFd, id + QStringLiteral(".txn"), error))
        return false;
    return removeFileAt(transactionsFd, id + QStringLiteral(".zip"), error);
}

bool readJournalArchive(const SettingsRoots &roots, int transactionsFd, const QString &id,
                        QByteArray *zip, QStringList *backupFiles, QString *error)
{
    QByteArray journalBytes;
    bool exists = false;
    if (!readFileAt(transactionsFd, id + QStringLiteral(".txn"), &journalBytes, &exists, error)
        || !exists)
        return fail(error, QStringLiteral("transaction journal %1 is missing").arg(id));
    FlatJsonError parseError;
    const FlatJsonObject journal = FlatJsonObject::parse(journalBytes, &parseError);
    if (parseError.isError())
        return fail(error, QStringLiteral("transaction journal is malformed"));
    bool ok = false;
    const JsonToken *version = journal.find(QStringLiteral("version"));
    const JsonToken *transaction = journal.find(QStringLiteral("transaction"));
    const JsonToken *archiveName = journal.find(QStringLiteral("archive"));
    const QString transactionId = transaction ? transaction->toString(&ok) : QString();
    if (!ok || transactionId != id || !version || version->toInt(&ok) != 1 || !ok
        || !archiveName || archiveName->toString(&ok) != id + QStringLiteral(".zip") || !ok)
        return fail(error, QStringLiteral("transaction journal metadata is invalid"));
    const JsonToken *backupToken = journal.find(QStringLiteral("backupFiles"));
    bool backupsOk = false;
    const QVector<JsonToken> backupNames = backupToken
        ? raw_json::arrayElements(*backupToken, &backupsOk) : QVector<JsonToken>();
    if (!backupsOk || backupNames.isEmpty() || backupNames.size() > 5)
        return fail(error, QStringLiteral("transaction journal backup list is invalid"));
    int backupError = 0;
    const int backupFd = openDirectoryNoFollow(roots.backupsDir(), &backupError);
    if (backupFd < 0)
        return fail(error, errnoMessage(QStringLiteral("open transaction backups"), backupError));
    const QRegularExpression backupPattern(
        QStringLiteral("^%1\\.(user_settings\\.json|filetags\\.json|layout_preferences\\.json|file_tags\\.json|pinned_folders\\.json)\\.(bak|missing)$")
            .arg(QRegularExpression::escape(id)));
    QSet<QString> backupTargets;
    for (const JsonToken &backupNameToken : backupNames) {
        bool nameOk = false;
        const QString backupName = backupNameToken.toString(&nameOk);
        const QRegularExpressionMatch match = backupPattern.match(backupName);
        if (!nameOk || !match.hasMatch() || backupTargets.contains(match.captured(1))) {
            ::close(backupFd);
            return fail(error, QStringLiteral("transaction journal contains an unsafe or duplicate backup name"));
        }
        backupTargets.insert(match.captured(1));
        QByteArray backupBytes;
        bool backupExists = false;
        if (!readFileAt(backupFd, backupName, &backupBytes, &backupExists, error) || !backupExists) {
            ::close(backupFd);
            return fail(error, QStringLiteral("transaction pre-import backup is missing"));
        }
        if (match.captured(2) == QStringLiteral("missing") && !backupBytes.isEmpty()) {
            ::close(backupFd);
            return fail(error, QStringLiteral("missing-store marker is not empty"));
        }
        backupFiles->append(backupName);
    }
    ::close(backupFd);
    if (!readFileAt(transactionsFd, id + QStringLiteral(".zip"), zip, &exists, error) || !exists)
        return fail(error, QStringLiteral("staged archive for transaction %1 is missing").arg(id));
    return true;
}

QString makeId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

QStringList transactionNames(int transactionsFd)
{
    QStringList names;
    const int scanFd = ::dup(transactionsFd);
    if (scanFd < 0)
        return names;
    DIR *directory = ::fdopendir(scanFd);
    if (!directory) {
        ::close(scanFd);
        return names;
    }
    const QRegularExpression validId(QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\.txn$"));
    while (dirent *entry = ::readdir(directory)) {
        const QString name = QString::fromLatin1(entry->d_name);
        if (validId.match(name).hasMatch())
            names.append(name.left(name.size() - 4));
    }
    ::closedir(directory);
    std::sort(names.begin(), names.end());
    return names;
}

bool createBackups(const SettingsRoots &roots, const QVector<StoreTarget> &targets,
                   const QString &id, ArchiveImportResult *result)
{
    const QString backupDirectory = configDirectory(roots) + QStringLiteral("/backups");
    int directoryError = ensureDirectoryTreeNoFollow(backupDirectory);
    if (directoryError != 0)
        return fail(&result->error, errnoMessage(QStringLiteral("create pre-import backup directory"), directoryError));
    int backupFd = openDirectoryNoFollow(backupDirectory, &directoryError);
    if (backupFd < 0)
        return fail(&result->error, errnoMessage(QStringLiteral("open pre-import backup directory"), directoryError));
    for (const StoreTarget &target : targets) {
        int storeDirectoryFd = openDirectoryNoFollow(areaDirectory(roots, target.area), &directoryError);
        if (storeDirectoryFd < 0) {
            ::close(backupFd);
            return fail(&result->error, errnoMessage(QStringLiteral("open target store directory"), directoryError));
        }
        QByteArray existing;
        bool exists = false;
        QString error;
        const bool readOk = readFileAt(storeDirectoryFd, target.fileName, &existing, &exists, &error);
        ::close(storeDirectoryFd);
        if (!readOk) {
            ::close(backupFd);
            return fail(&result->error, error);
        }
        const QString backupName = id + QLatin1Char('.') + target.fileName
            + (exists ? QStringLiteral(".bak") : QStringLiteral(".missing"));
        if (!writeFileAt(backupFd, backupName, existing, &error)) {
            ::close(backupFd);
            return fail(&result->error, error);
        }
        result->backupPaths.append(backupDirectory + QLatin1Char('/') + backupName);
    }
    ::close(backupFd);
    return true;
}

bool writeJournalAndArchive(const SettingsRoots &roots, const QVector<StoreTarget> &targets,
                            const QString &id, const ArchiveReadResult &archive,
                            ArchiveImportOptions &options, ArchiveImportResult *result,
                            int *transactionsFdOut)
{
    const QString directory = configDirectory(roots) + QStringLiteral("/transactions");
    const int mkdirError = ensureDirectoryTreeNoFollow(directory);
    if (mkdirError != 0)
        return fail(&result->error, errnoMessage(QStringLiteral("create transaction directory"), mkdirError));
    int directoryError = 0;
    const int fd = openDirectoryNoFollow(directory, &directoryError);
    if (fd < 0)
        return fail(&result->error, errnoMessage(QStringLiteral("open transaction directory"), directoryError));
    QString error;
    if (archive.zipBytes.isEmpty() || archive.zipBytes.size() > kJournalLimit
        || !writeFileAt(fd, id + QStringLiteral(".zip"), archive.zipBytes, &error)) {
        ::close(fd);
        return fail(&result->error, error.isEmpty() ? QStringLiteral("validated archive bytes are unavailable") : error);
    }
    QJsonArray order;
    for (const StoreTarget &target : targets)
        order.append(target.id);
    QJsonObject journal;
    journal.insert(QStringLiteral("version"), 1);
    journal.insert(QStringLiteral("transaction"), id);
    journal.insert(QStringLiteral("archive"), id + QStringLiteral(".zip"));
    journal.insert(QStringLiteral("storeOrder"), order);
    QJsonArray backupFiles;
    for (const QString &path : result->backupPaths)
        backupFiles.append(QFileInfo(path).fileName());
    journal.insert(QStringLiteral("backupFiles"), backupFiles);
    const QByteArray journalBytes = QJsonDocument(journal).toJson(QJsonDocument::Compact);
    if (!writeFileAt(fd, id + QStringLiteral(".txn"), journalBytes, &error)) {
        ::close(fd);
        return fail(&result->error, error);
    }
    *transactionsFdOut = fd;
    result->transactionId = id;
    if (options.interrupt && options.interrupt(ArchiveImportStage::AfterJournal, 0)) {
        result->recoveryRequired = true;
        return fail(&result->error, QStringLiteral("injected interruption after durable journal creation"));
    }
    return true;
}

ArchiveImportResult rollForward(const SettingsRoots &roots, const QString &id,
                                ArchiveImportOptions &options, int transactionsFd,
                                bool fromRecovery)
{
    ArchiveImportResult result;
    result.transactionId = id;
    QByteArray bytes;
    QStringList backupFiles;
    if (!readJournalArchive(roots, transactionsFd, id, &bytes, &backupFiles, &result.error)) {
        result.recoveryRequired = true;
        return result;
    }
    const ArchiveReadResult archive = readSettingsArchive(bytes);
    if (!archive.ok) {
        result.error = QStringLiteral("staged archive failed revalidation: %1").arg(archive.error);
        result.recoveryRequired = true;
        return result;
    }
    const ImportPlan plan = makeImportPlan(archive);
    if (!plan.ok) {
        result.error = QStringLiteral("staged archive JSON validation failed: %1").arg(plan.error);
        result.recoveryRequired = true;
        return result;
    }
    result.diagnostics = plan.diagnostics;
    if (!plan.themeAssets.isEmpty()) {
        result.error = QStringLiteral("journaled theme assets are not installable by the JSON importer");
        result.recoveryRequired = true;
        return result;
    }
    const QVector<StoreTarget> targets = targetsFor(plan);
    if (targets.size() != backupFiles.size()) {
        result.error = QStringLiteral("journal backups do not cover the full validated import target set");
        result.recoveryRequired = true;
        return result;
    }
    for (const StoreTarget &target : targets) {
        const QString prefix = id + QLatin1Char('.') + target.fileName + QLatin1Char('.');
        const int matches = static_cast<int>(std::count_if(backupFiles.cbegin(), backupFiles.cend(),
            [&prefix](const QString &name) { return name.startsWith(prefix); }));
        if (matches != 1) {
            result.error = QStringLiteral("journal is missing exactly one backup for %1").arg(target.fileName);
            result.recoveryRequired = true;
            return result;
        }
    }
    if (!applyTargets(roots, plan, targets, id, options, &result, 0)) {
        result.recoveryRequired = true;
        return result;
    }
    QString cleanupError;
    if (!finishTransaction(transactionsFd, id, &cleanupError)) {
        result.error = cleanupError;
        result.recoveryRequired = true;
        return result;
    }
    result.ok = true;
    result.recoveryRequired = false;
    Q_UNUSED(fromRecovery);
    return result;
}

} // namespace

ArchiveImportResult importSettingsArchive(const SettingsRoots &roots,
                                          const ArchiveReadResult &archive,
                                          ArchiveImportOptions options)
{
    ArchiveImportResult result;
    if (!roots.isValid() || !archive.ok || archive.zipBytes.isEmpty()) {
        result.error = archive.error.isEmpty()
            ? QStringLiteral("invalid roots or archive bytes were not validated by the ZIP reader")
            : archive.error;
        return result;
    }
    const ArchiveReadResult validatedArchive = readSettingsArchive(archive.zipBytes);
    if (!validatedArchive.ok) {
        result.error = QStringLiteral("archive revalidation failed: %1").arg(validatedArchive.error);
        return result;
    }
    const ImportPlan plan = makeImportPlan(validatedArchive);
    if (!plan.ok) {
        result.error = plan.error;
        return result;
    }
    result.diagnostics = plan.diagnostics;
    if (!plan.themeAssets.isEmpty()) {
        result.error = QStringLiteral("selected theme assets are validated but asset installation is not part of the JSON persistence importer");
        return result;
    }
    const QVector<StoreTarget> targets = targetsFor(plan);
    if (targets.isEmpty()) {
        result.error = QStringLiteral("archive contains no importable settings stores");
        return result;
    }
    // Preflight every store before backup/staging. A future schema or failed
    // corrupt-file backup prevents the transaction from starting.
    for (const StoreTarget &target : targets) {
        SettingsStore store(roots, target.fileName, target.area, options.storeOptions);
        const SettingsDiagnostic loaded = store.load();
        if (store.isReadOnly()) {
            result.error = loaded.message.isEmpty()
                ? QStringLiteral("%1 store is read-only").arg(target.fileName) : loaded.message;
            return result;
        }
        if (!validateTargetShape(store, target, &result.error))
            return result;
    }

    for (const StoreTarget &target : targets) {
        const int error = ensureDirectoryTreeNoFollow(areaDirectory(roots, target.area));
        if (error != 0) {
            result.error = errnoMessage(QStringLiteral("prepare store directory %1").arg(target.fileName), error);
            return result;
        }
    }
    const QString transactionsDirectory = configDirectory(roots) + QStringLiteral("/transactions");
    const int transactionDirectoryError = ensureDirectoryTreeNoFollow(transactionsDirectory);
    if (transactionDirectoryError != 0) {
        result.error = errnoMessage(QStringLiteral("prepare transaction directory"), transactionDirectoryError);
        return result;
    }
    QLockFile transactionLock(transactionsDirectory + QStringLiteral("/archive-import.lock"));
    if (!transactionLock.tryLock(5000)) {
        result.error = QStringLiteral("another settings archive transaction is active or the transaction lock timed out");
        return result;
    }
    const QString id = makeId();
    if (!createBackups(roots, targets, id, &result))
        return result;
    if (options.interrupt && options.interrupt(ArchiveImportStage::AfterBackups, 0)) {
        result.error = QStringLiteral("injected interruption after pre-import backups; no store was mutated");
        return result;
    }
    int transactionsFd = -1;
    if (!writeJournalAndArchive(roots, targets, id, archive, options, &result, &transactionsFd)) {
        if (transactionsFd >= 0)
            ::close(transactionsFd);
        return result;
    }
    // writeJournalAndArchive returns false for deliberate interruption only
    // after leaving durable files. Recoverable errors leave them for inspection.
    ArchiveImportResult committed = rollForward(roots, id, options, transactionsFd, false);
    ::close(transactionsFd);
    committed.backupPaths = result.backupPaths;
    if (committed.diagnostics.isEmpty())
        committed.diagnostics = result.diagnostics;
    return committed;
}

QVector<ArchiveImportResult> recoverSettingsArchiveTransactions(
    const SettingsRoots &roots, ArchiveImportOptions options)
{
    QVector<ArchiveImportResult> results;
    if (!roots.isValid()) {
        ArchiveImportResult error;
        error.error = QStringLiteral("invalid settings roots");
        results.append(error);
        return results;
    }
    const QString directory = configDirectory(roots) + QStringLiteral("/transactions");
    int directoryError = 0;
    const int fd = openDirectoryNoFollow(directory, &directoryError);
    if (fd < 0) {
        if (directoryError == ENOENT)
            return results;
        ArchiveImportResult error;
        error.error = errnoMessage(QStringLiteral("open transaction directory"), directoryError);
        results.append(error);
        return results;
    }
    QLockFile transactionLock(directory + QStringLiteral("/archive-import.lock"));
    if (!transactionLock.tryLock(5000)) {
        ArchiveImportResult error;
        error.error = QStringLiteral("another archive transaction is active or the recovery lock timed out");
        results.append(error);
        ::close(fd);
        return results;
    }
    const QStringList transactions = transactionNames(fd);
    for (const QString &id : transactions)
        results.append(rollForward(roots, id, options, fd, true));
    ::close(fd);
    return results;
}

} // namespace files::settings
