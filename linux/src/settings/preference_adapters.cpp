// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/preference_adapters.h"

#include "settings/raw_json_values.h"

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QSet>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace files::settings {
namespace {

const QString entriesKey = QStringLiteral("entries");

bool readBoolField(const FlatJsonObject &object, const QString &key, bool fallback)
{
    const JsonToken *token = object.find(key);
    if (!token)
        return fallback;
    bool ok = false;
    const bool value = token->toBool(&ok);
    return ok ? value : fallback;
}

qint64 readIntField(const FlatJsonObject &object, const QString &key, qint64 fallback)
{
    const JsonToken *token = object.find(key);
    if (!token)
        return fallback;
    bool ok = false;
    const qint64 value = token->toInt(&ok);
    return ok ? value : fallback;
}

QString readStringField(const FlatJsonObject &object, const QString &key,
                        const QString &fallback = QString())
{
    const JsonToken *token = object.find(key);
    if (!token)
        return fallback;
    bool ok = false;
    const QString value = token->toString(&ok);
    return ok ? value : fallback;
}

bool parseArrayField(const SettingsStore &store, const QString &key,
                     QVector<JsonToken> *values, QString *error)
{
    const std::optional<JsonToken> token = store.rawValue(key);
    if (!token.has_value()) {
        values->clear();
        return true;
    }
    bool ok = false;
    *values = raw_json::arrayElements(*token, &ok);
    if (!ok) {
        if (error)
            *error = QStringLiteral("%1 is not a valid JSON array; refusing to replace it").arg(key);
        return false;
    }
    return true;
}

bool parseObjectToken(const JsonToken &token, FlatJsonObject *object)
{
    bool ok = false;
    *object = raw_json::objectValue(token, &ok);
    return ok;
}

QString numberString(double value)
{
    if (!std::isfinite(value))
        return QStringLiteral("0");
    return QLocale::c().toString(value, 'g', QLocale::FloatingPointShortest);
}

QString columnEntry(const QString &id, double width, bool visible)
{
    return id + QLatin1Char('|') + numberString(width) + QLatin1Char('|')
           + (visible ? QStringLiteral("1") : QStringLiteral("0"));
}

struct BuiltInColumnDefault {
    const char *id;
    const char *widthKey;
    double width;
    const char *visibleKey;
    bool visible;
};

const BuiltInColumnDefault builtInColumns[] = {
    { "System.ItemNameDisplay", "NameColumnWidth", 240.0, nullptr, true },
    { "Files.Git.Status", "GitStatusColumnWidth", 80.0, "ShowGitStatusColumn", false },
    { "Files.Git.LastCommitDate", "GitLastCommitDateColumnWidth", 140.0, "ShowGitLastCommitDateColumn", false },
    { "Files.Git.LastCommitMessage", "GitLastCommitMessageColumnWidth", 140.0, "ShowGitLastCommitMessageColumn", false },
    { "Files.Git.CommitAuthor", "GitCommitAuthorColumnWidth", 140.0, "ShowGitCommitAuthorColumn", false },
    { "Files.Git.LastCommitSha", "GitLastCommitShaColumnWidth", 80.0, "ShowGitLastCommitShaColumn", false },
    { "Files.Tags", "TagColumnWidth", 140.0, "ShowFileTagColumn", true },
    { "System.ItemPathDisplay", "PathColumnWidth", 200.0, "ShowPathColumn", true },
    { "System.Recycle.DeletedFrom", "OriginalPathColumnWidth", 200.0, "ShowOriginalPathColumn", true },
    { "System.Recycle.DateDeleted", "DateDeletedColumnWidth", 200.0, "ShowDateDeletedColumn", true },
    { "System.DateModified", "DateModifiedColumnWidth", 200.0, "ShowDateColumn", true },
    { "System.DateCreated", "DateCreatedColumnWidth", 200.0, "ShowDateCreatedColumn", false },
    { "System.ItemTypeText", "TypeColumnWidth", 140.0, "ShowTypeColumn", true },
    { "System.Size", "SizeColumnWidth", 100.0, "ShowSizeColumn", true },
    { "System.StorageProviderUIStatus", "SyncStatusColumnWidth", 50.0, "ShowSyncStatusColumn", true }
};

QStringList readStringArraySetting(const SettingsStore &store, const QString &key)
{
    const std::optional<JsonToken> token = store.rawValue(key);
    if (!token.has_value() || token->kind == JsonKind::Null)
        return {};
    bool ok = false;
    const QStringList values = raw_json::stringArray(*token, &ok);
    return ok ? values : QStringList();
}

FlatJsonObject objectFromRecord(const JsonToken &token)
{
    FlatJsonObject object;
    parseObjectToken(token, &object);
    return object;
}

bool objectFieldString(const FlatJsonObject &object, const QString &key, QString *value)
{
    const JsonToken *token = object.find(key);
    if (!token)
        return false;
    bool ok = false;
    *value = token->toString(&ok);
    return ok;
}

bool objectIdentity(const FlatJsonObject &object, FolderIdentity *identity)
{
    const JsonToken *device = object.find(QStringLiteral("device"));
    const JsonToken *inode = object.find(QStringLiteral("inode"));
    if (!device || !inode)
        return false;
    bool deviceOk = false;
    bool inodeOk = false;
    const quint64 deviceValue = device->toUInt(&deviceOk);
    const quint64 inodeValue = inode->toUInt(&inodeOk);
    if (!deviceOk || !inodeOk)
        return false;
    identity->device = deviceValue;
    identity->inode = inodeValue;
    identity->valid = true;
    return true;
}

void setIdentity(FlatJsonObject *object, const FolderIdentity &identity)
{
    if (!identity.valid) {
        object->remove(QStringLiteral("device"));
        object->remove(QStringLiteral("inode"));
        return;
    }
    object->set(QStringLiteral("device"), JsonToken::fromUInt(identity.device));
    object->set(QStringLiteral("inode"), JsonToken::fromUInt(identity.inode));
}

bool sameIdentity(const FlatJsonObject &object, const FolderIdentity &identity)
{
    if (!identity.valid)
        return false;
    FolderIdentity candidate;
    return objectIdentity(object, &candidate) && candidate.device == identity.device
           && candidate.inode == identity.inode;
}

QString recordPath(const FlatJsonObject &object, const QString &key)
{
    QString raw;
    if (!objectFieldString(object, key, &raw))
        return QString();
    return normalizedAbsolutePath(raw);
}

bool parseRecordObject(const JsonToken &token, FlatJsonObject *object)
{
    return token.kind == JsonKind::Object && parseObjectToken(token, object);
}

int findRecordByPath(const QVector<JsonToken> &records, const QString &path,
                     const QString &pathKey, int skip = -1)
{
    for (int i = 0; i < records.size(); ++i) {
        if (i == skip)
            continue;
        FlatJsonObject object;
        if (parseRecordObject(records.at(i), &object) && recordPath(object, pathKey) == path)
            return i;
    }
    return -1;
}

int findRecordByIdentity(const QVector<JsonToken> &records, const FolderIdentity &identity,
                         int skip = -1)
{
    if (!identity.valid)
        return -1;
    for (int i = 0; i < records.size(); ++i) {
        if (i == skip)
            continue;
        FlatJsonObject object;
        if (parseRecordObject(records.at(i), &object) && sameIdentity(object, identity))
            return i;
    }
    return -1;
}

int findFallbackAssociation(const QVector<JsonToken> &records, const QString &path,
                            const FolderIdentity &identity)
{
    // Prefer a verified dev/inode match so associations follow a same-filesystem
    // rename. An exact-path record is a fallback only when one side has no
    // usable identity; a mismatched stored inode may have been reused for a new
    // file and must not transfer its tags.
    if (identity.valid) {
        const int identityMatch = findRecordByIdentity(records, identity);
        if (identityMatch >= 0)
            return identityMatch;
        for (int i = 0; i < records.size(); ++i) {
            FlatJsonObject object;
            if (!parseRecordObject(records.at(i), &object)
                || recordPath(object, QStringLiteral("path")) != path)
                continue;
            FolderIdentity storedIdentity;
            if (!objectIdentity(object, &storedIdentity))
                return i;
        }
        return -1;
    }
    return findRecordByPath(records, path, QStringLiteral("path"));
}

QVector<int> matchingRecords(const QVector<JsonToken> &records, const QString &path,
                             const FolderIdentity &identity, const QString &pathKey)
{
    QVector<int> matches;
    for (int i = 0; i < records.size(); ++i) {
        FlatJsonObject object;
        if (!parseRecordObject(records.at(i), &object))
            continue;
        const bool pathMatch = recordPath(object, pathKey) == path;
        const bool idMatch = identity.valid && sameIdentity(object, identity);
        if (pathMatch || idMatch)
            matches.append(i);
    }
    return matches;
}

QVector<JsonToken> removeIndices(const QVector<JsonToken> &records, const QVector<int> &indices)
{
    QVector<JsonToken> result;
    result.reserve(records.size() - indices.size());
    int match = 0;
    for (int i = 0; i < records.size(); ++i) {
        if (match < indices.size() && indices.at(match) == i) {
            ++match;
            continue;
        }
        result.append(records.at(i));
    }
    return result;
}

PreferenceWriteResult writeResult(const FlushResult &persistence, const QString &message = QString())
{
    PreferenceWriteResult result;
    result.persistence = persistence;
    result.ok = message.isEmpty() && persistence.ok;
    result.message = message.isEmpty()
        ? (persistence.error.isError() ? persistence.error.message : QString())
        : message;
    return result;
}

PreferenceWriteResult invalidWrite(const QString &message)
{
    PreferenceWriteResult result;
    result.message = message;
    return result;
}

bool isRecoverableXattrFailure(int error)
{
    return error == ENODATA || error == ENOTSUP || error == EOPNOTSUPP
           || error == EACCES || error == EPERM || error == E2BIG
           || error == ELOOP || error == ENOTDIR;
}

int openParentDirectoryNoFollow(const QString &path, QByteArray *leafName, int *error)
{
    const QStringList components = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null) || components.isEmpty()) {
        *error = EINVAL;
        return -1;
    }
    int directoryFd = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directoryFd < 0) {
        *error = errno;
        return -1;
    }
    for (int i = 0; i + 1 < components.size(); ++i) {
        const QByteArray nativeComponent = QFile::encodeName(components.at(i));
        const int nextFd = ::openat(directoryFd, nativeComponent.constData(),
                                    O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (nextFd < 0) {
            *error = errno;
            ::close(directoryFd);
            return -1;
        }
        ::close(directoryFd);
        directoryFd = nextFd;
    }
    *leafName = QFile::encodeName(components.constLast());
    *error = 0;
    return directoryFd;
}

int statEntryNoFollow(const QString &path, struct stat *status)
{
    QByteArray leafName;
    int error = 0;
    const int parentFd = openParentDirectoryNoFollow(path, &leafName, &error);
    if (parentFd < 0)
        return error;
    const int result = ::fstatat(parentFd, leafName.constData(), status, AT_SYMLINK_NOFOLLOW);
    error = result == 0 ? 0 : errno;
    ::close(parentFd);
    return error;
}

struct PathIdentity {
    FolderIdentity identity;
    bool exists = false;
    bool isSymlink = false;
    int error = 0;
};

PathIdentity pathIdentityNoFollow(const QString &path)
{
    PathIdentity result;
    struct stat status {};
    result.error = statEntryNoFollow(path, &status);
    if (result.error != 0)
        return result;
    result.exists = true;
    result.isSymlink = S_ISLNK(status.st_mode);
    result.identity.device = static_cast<quint64>(status.st_dev);
    result.identity.inode = static_cast<quint64>(status.st_ino);
    result.identity.valid = true;
    return result;
}

FolderIdentity verifiedDirectoryIdentity(const QString &path, const FolderIdentity &hint)
{
    // A cached identity is only a lookup hint. Re-stat the current path without
    // following symlinks so a stale/reused inode can never attach another
    // directory's preferences. Returning `hint` only when equal makes the
    // validation explicit while keeping the caller-supplied value unchanged.
    const FolderIdentity current = directoryIdentityNoFollow(path);
    if (!current.valid)
        return {};
    if (hint.valid && hint.device == current.device && hint.inode == current.inode)
        return hint;
    return current;
}

int openEntryNoFollow(const QString &path, struct stat *status, int *error)
{
    QByteArray leafName;
    const int parentFd = openParentDirectoryNoFollow(path, &leafName, error);
    if (parentFd < 0)
        return -1;
    const int entryFd = ::openat(parentFd, leafName.constData(),
                                 O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    *error = entryFd < 0 ? errno : 0;
    ::close(parentFd);
    if (entryFd < 0)
        return -1;
    if (::fstat(entryFd, status) != 0) {
        *error = errno;
        ::close(entryFd);
        return -1;
    }
    if (!S_ISREG(status->st_mode) && !S_ISDIR(status->st_mode)) {
        *error = EOPNOTSUPP;
        ::close(entryFd);
        return -1;
    }
    *error = 0;
    return entryFd;
}

int readXattrNoFollow(const QString &path, QByteArray *value)
{
    struct stat status {};
    int error = 0;
    const int fd = openEntryNoFollow(path, &status, &error);
    if (fd < 0)
        return error;
    const char *attribute = kFileTagsXattrName;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const ssize_t size = ::fgetxattr(fd, attribute, nullptr, 0);
        if (size < 0) {
            const int error = errno;
            ::close(fd);
            return error;
        }
        if (size > 64 * 1024) {
            ::close(fd);
            return E2BIG;
        }
        QByteArray buffer(static_cast<int>(size), Qt::Uninitialized);
        const ssize_t bytesRead = ::fgetxattr(fd, attribute, buffer.data(),
                                              static_cast<size_t>(buffer.size()));
        if (bytesRead < 0) {
            if (errno == ERANGE)
                continue;
            const int error = errno;
            ::close(fd);
            return error;
        }
        buffer.resize(static_cast<int>(bytesRead));
        *value = buffer;
        ::close(fd);
        return 0;
    }
    ::close(fd);
    return ERANGE;
}

int writeXattrNoFollow(const QString &path, const QByteArray &value)
{
    struct stat status {};
    int error = 0;
    const int fd = openEntryNoFollow(path, &status, &error);
    if (fd < 0)
        return error;
    const int result = ::fsetxattr(fd, kFileTagsXattrName, value.constData(),
                                   static_cast<size_t>(value.size()), 0);
    error = result == 0 ? 0 : errno;
    ::close(fd);
    return error;
}

int removeXattrNoFollow(const QString &path)
{
    struct stat status {};
    int error = 0;
    const int fd = openEntryNoFollow(path, &status, &error);
    if (fd < 0)
        return error;
    const int result = ::fremovexattr(fd, kFileTagsXattrName);
    error = result == 0 ? 0 : errno;
    ::close(fd);
    return error;
}

QStringList deduplicatedTagUids(const QStringList &uids)
{
    QStringList result;
    QSet<QString> seen;
    for (const QString &uid : uids) {
        if (!uid.isEmpty() && !seen.contains(uid)) {
            seen.insert(uid);
            result.append(uid);
        }
    }
    return result;
}

const QVector<QPair<QString, bool>> &contextMenuDefaults()
{
    static const QVector<QPair<QString, bool>> values = {
        { QStringLiteral("ShowPinToSideBar"), true },
        { QStringLiteral("ShowPinToStart"), true },
        { QStringLiteral("ShowEditTagsMenu"), true },
        { QStringLiteral("ShowCompressionOptions"), true },
        { QStringLiteral("ShowFlattenOptions"), false },
        { QStringLiteral("ShowSendToMenu"), true },
        { QStringLiteral("ShowOpenInNewTab"), true },
        { QStringLiteral("ShowOpenInNewWindow"), true },
        { QStringLiteral("ShowOpenInNewPane"), true },
        { QStringLiteral("ShowOpenTerminal"), true },
        { QStringLiteral("ShowCopyPath"), true },
        { QStringLiteral("ShowCreateFolderWithSelection"), true },
        { QStringLiteral("ShowCreateAlternateDataStream"), false },
        { QStringLiteral("ShowCreateShortcut"), true }
    };
    return values;
}

qint64 settingInt(const SettingsStore &store, const QString &key, qint64 fallback)
{
    return store.getInt(key, fallback).value;
}

bool settingBool(const SettingsStore &store, const QString &key, bool fallback)
{
    return store.getBool(key, fallback).value;
}

QString settingString(const SettingsStore &store, const QString &key, const QString &fallback = QString())
{
    return store.getString(key, fallback).value;
}

bool parseToolbarEntries(const JsonToken &array, ToolbarItemsRead *result)
{
    bool ok = false;
    const QVector<JsonToken> values = raw_json::arrayElements(array, &ok);
    if (!ok)
        return false;
    for (const JsonToken &value : values) {
        if (value.kind != JsonKind::Object) {
            result->opaqueRecords.append(value);
            continue;
        }
        bool objectOk = false;
        FlatJsonObject fields = raw_json::objectValue(value, &objectOk);
        if (!objectOk) {
            result->opaqueRecords.append(value);
            continue;
        }
        ToolbarItemSettingsEntry entry;
        entry.serializedFields = fields;
        const JsonToken *commandCode = fields.find(QStringLiteral("CommandCode"));
        if (commandCode && commandCode->kind == JsonKind::String) {
            bool stringOk = false;
            entry.commandCode = commandCode->toString(&stringOk);
            if (!stringOk)
                entry.commandCode.reset();
        }
        const JsonToken *commandGroup = fields.find(QStringLiteral("CommandGroup"));
        if (commandGroup && commandGroup->kind == JsonKind::String) {
            bool stringOk = false;
            entry.commandGroup = commandGroup->toString(&stringOk);
            if (!stringOk)
                entry.commandGroup.reset();
        }
        entry.showIcon = readBoolField(fields, QStringLiteral("ShowIcon"), true);
        entry.showLabel = readBoolField(fields, QStringLiteral("ShowLabel"), false);
        result->records.append(entry);
    }
    return true;
}

JsonToken toolbarEntryToken(const ToolbarItemSettingsEntry &entry)
{
    FlatJsonObject fields = entry.serializedFields;
    if (entry.commandCode.has_value())
        fields.set(QStringLiteral("CommandCode"), JsonToken::fromString(*entry.commandCode));
    else
        fields.remove(QStringLiteral("CommandCode"));
    if (entry.commandGroup.has_value())
        fields.set(QStringLiteral("CommandGroup"), JsonToken::fromString(*entry.commandGroup));
    else
        fields.remove(QStringLiteral("CommandGroup"));
    fields.set(QStringLiteral("ShowIcon"), JsonToken::fromBool(entry.showIcon));
    fields.set(QStringLiteral("ShowLabel"), JsonToken::fromBool(entry.showLabel));
    return raw_json::makeObjectToken(fields);
}

} // namespace

QString normalizedAbsolutePath(const QString &path)
{
    if (path.isEmpty() || !path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null))
        return QString();
    const QString normalized = QDir::cleanPath(path);
    return normalized.startsWith(QLatin1Char('/')) ? normalized : QString();
}

FolderIdentity directoryIdentityNoFollow(const QString &absolutePath)
{
    FolderIdentity identity;
    const QString path = normalizedAbsolutePath(absolutePath);
    if (path.isEmpty())
        return identity;
    struct stat status {};
    if (statEntryNoFollow(path, &status) != 0 || !S_ISDIR(status.st_mode)
        || S_ISLNK(status.st_mode))
        return identity;
    identity.device = static_cast<quint64>(status.st_dev);
    identity.inode = static_cast<quint64>(status.st_ino);
    identity.valid = true;
    return identity;
}

LayoutPreferencesDefaults layoutDefaultsFromSettings(const SettingsStore &globalSettings)
{
    LayoutPreferencesDefaults defaults;
    defaults.layoutMode = settingInt(globalSettings, QStringLiteral("DefaultLayoutMode"), 5);
    defaults.sortOption = settingInt(globalSettings, QStringLiteral("DefaultSortOption"), 0);
    defaults.sortPropertyId = settingString(globalSettings, QStringLiteral("DefaultSortColumnId"));
    defaults.sortDirection = settingInt(globalSettings, QStringLiteral("DefaultDirectorySortDirection"), 0);
    defaults.sortDirectoriesAlongsideFiles = settingBool(globalSettings, QStringLiteral("DefaultSortDirectoriesAlongsideFiles"), false);
    defaults.sortFilesFirst = settingBool(globalSettings, QStringLiteral("DefaultSortFilesFirst"), false);
    defaults.groupOption = settingInt(globalSettings, QStringLiteral("DefaultGroupOption"), 0);
    defaults.groupPropertyId = settingString(globalSettings, QStringLiteral("DefaultGroupColumnId"));
    defaults.groupDirection = settingInt(globalSettings, QStringLiteral("DefaultDirectoryGroupDirection"), 0);
    defaults.groupByDateUnit = settingInt(globalSettings, QStringLiteral("DefaultGroupByDateUnit"), 0);

    for (const BuiltInColumnDefault &column : builtInColumns) {
        double width = column.width;
        if (column.widthKey)
            width = globalSettings.getDouble(QString::fromLatin1(column.widthKey), width).value;
        bool visible = column.visible;
        if (column.visibleKey)
            visible = settingBool(globalSettings, QString::fromLatin1(column.visibleKey), visible);
        defaults.columns.append(columnEntry(QString::fromLatin1(column.id), width, visible));
    }

    const QStringList propertyDefaults = readStringArraySetting(globalSettings, QStringLiteral("DefaultPropertyColumns"));
    for (const QString &entry : propertyDefaults) {
        const int separator = entry.lastIndexOf(QLatin1Char('|'));
        QString id = entry;
        double width = 150.0;
        if (separator > 0) {
            bool widthOk = false;
            const double parsed = QLocale::c().toDouble(entry.mid(separator + 1), &widthOk);
            if (widthOk) {
                id = entry.left(separator);
                width = parsed;
            }
        }
        if (id.isEmpty() || id == QStringLiteral("Icon"))
            continue;
        const QString prefix = id + QLatin1Char('|');
        const bool alreadyPresent = std::any_of(defaults.columns.cbegin(), defaults.columns.cend(),
                                                  [&](const QString &column) { return column.startsWith(prefix); });
        if (!alreadyPresent)
            defaults.columns.append(columnEntry(id, width, true));
    }
    defaults.columnOrder = readStringArraySetting(globalSettings, QStringLiteral("ColumnOrder"));
    return defaults;
}

LayoutPreferencesItem::LayoutPreferencesItem(LayoutPreferencesDefaults defaults)
    : m_defaults(std::move(defaults))
{
}

LayoutPreferencesItem LayoutPreferencesItem::fromJson(const JsonToken &token,
                                                       const LayoutPreferencesDefaults &defaults,
                                                       bool *ok)
{
    LayoutPreferencesItem result(defaults);
    result.m_fields = raw_json::objectValue(token, ok);
    return result;
}

JsonToken LayoutPreferencesItem::toJson() const
{
    FlatJsonObject fields = m_fields;
    if (m_fields.contains(QStringLiteral("ColumnsViewModel")) || m_columnsDirty)
        fields.set(QStringLiteral("ColumnsViewModel"), raw_json::makeObjectToken(columnsViewModelForWrite()));
    return raw_json::makeObjectToken(fields);
}

bool LayoutPreferencesItem::sortDirectoriesAlongsideFiles() const
{
    return readBoolField(m_fields, QStringLiteral("SortDirectoriesAlongsideFiles"), m_defaults.sortDirectoriesAlongsideFiles);
}

bool LayoutPreferencesItem::sortFilesFirst() const
{
    return readBoolField(m_fields, QStringLiteral("SortFilesFirst"), m_defaults.sortFilesFirst);
}

bool LayoutPreferencesItem::isAdaptiveLayoutOverridden() const
{
    return readBoolField(m_fields, QStringLiteral("IsAdaptiveLayoutOverridden"),
                         m_defaults.layoutMode != static_cast<qint64>(FolderLayoutMode::Adaptive));
}

qint64 LayoutPreferencesItem::layoutMode() const
{
    const qint64 defaultMode = m_defaults.layoutMode == static_cast<qint64>(FolderLayoutMode::Adaptive)
                                   ? static_cast<qint64>(FolderLayoutMode::DetailsView)
                                   : m_defaults.layoutMode;
    return readIntField(m_fields, QStringLiteral("LayoutMode"), defaultMode);
}

qint64 LayoutPreferencesItem::directorySortOption() const
{
    return readIntField(m_fields, QStringLiteral("DirectorySortOption"), m_defaults.sortOption);
}

QString LayoutPreferencesItem::directorySortPropertyId() const
{
    return readStringField(m_fields, QStringLiteral("DirectorySortPropertyId"), m_defaults.sortPropertyId);
}

qint64 LayoutPreferencesItem::directorySortDirection() const
{
    return readIntField(m_fields, QStringLiteral("DirectorySortDirection"), m_defaults.sortDirection);
}

qint64 LayoutPreferencesItem::directoryGroupDirection() const
{
    return readIntField(m_fields, QStringLiteral("DirectoryGroupDirection"), m_defaults.groupDirection);
}

qint64 LayoutPreferencesItem::directoryGroupOption() const
{
    return readIntField(m_fields, QStringLiteral("DirectoryGroupOption"), m_defaults.groupOption);
}

QString LayoutPreferencesItem::directoryGroupPropertyId() const
{
    return readStringField(m_fields, QStringLiteral("DirectoryGroupPropertyId"), m_defaults.groupPropertyId);
}

qint64 LayoutPreferencesItem::directoryGroupByDateUnit() const
{
    return readIntField(m_fields, QStringLiteral("DirectoryGroupByDateUnit"), m_defaults.groupByDateUnit);
}

void LayoutPreferencesItem::setSortDirectoriesAlongsideFiles(bool value)
{
    m_fields.set(QStringLiteral("SortDirectoriesAlongsideFiles"), JsonToken::fromBool(value));
}

void LayoutPreferencesItem::setSortFilesFirst(bool value)
{
    m_fields.set(QStringLiteral("SortFilesFirst"), JsonToken::fromBool(value));
}

void LayoutPreferencesItem::setIsAdaptiveLayoutOverridden(bool value)
{
    m_fields.set(QStringLiteral("IsAdaptiveLayoutOverridden"), JsonToken::fromBool(value));
}

void LayoutPreferencesItem::setLayoutMode(qint64 value)
{
    m_fields.set(QStringLiteral("LayoutMode"), JsonToken::fromInt(value));
}

void LayoutPreferencesItem::setDirectorySortOption(qint64 value)
{
    m_fields.set(QStringLiteral("DirectorySortOption"), JsonToken::fromInt(value));
}

void LayoutPreferencesItem::setDirectorySortPropertyId(const QString &value)
{
    m_fields.set(QStringLiteral("DirectorySortPropertyId"), JsonToken::fromString(value));
}

void LayoutPreferencesItem::setDirectorySortDirection(qint64 value)
{
    m_fields.set(QStringLiteral("DirectorySortDirection"), JsonToken::fromInt(value));
}

void LayoutPreferencesItem::setDirectoryGroupDirection(qint64 value)
{
    m_fields.set(QStringLiteral("DirectoryGroupDirection"), JsonToken::fromInt(value));
}

void LayoutPreferencesItem::setDirectoryGroupOption(qint64 value)
{
    m_fields.set(QStringLiteral("DirectoryGroupOption"), JsonToken::fromInt(value));
}

void LayoutPreferencesItem::setDirectoryGroupPropertyId(const QString &value)
{
    m_fields.set(QStringLiteral("DirectoryGroupPropertyId"), JsonToken::fromString(value));
}

void LayoutPreferencesItem::setDirectoryGroupByDateUnit(qint64 value)
{
    m_fields.set(QStringLiteral("DirectoryGroupByDateUnit"), JsonToken::fromInt(value));
}

QStringList LayoutPreferencesItem::columns() const
{
    const JsonToken *viewModelToken = m_fields.find(QStringLiteral("ColumnsViewModel"));
    if (!viewModelToken)
        return m_defaults.columns;
    bool objectOk = false;
    const FlatJsonObject viewModel = raw_json::objectValue(*viewModelToken, &objectOk);
    if (!objectOk)
        return m_defaults.columns;

    const JsonToken *columnsToken = viewModel.find(QStringLiteral("Columns"));
    if (columnsToken) {
        bool arrayOk = false;
        const QStringList values = raw_json::stringArray(*columnsToken, &arrayOk);
        if (arrayOk)
            return values;
        return m_defaults.columns;
    }

    // Legacy LayoutPreferencesItem records contained one object per column.
    // Build the current persisted array lazily; it is written only when the
    // caller explicitly saves the preference item.
    QStringList values = m_defaults.columns;
    const struct LegacyColumn {
        const char *field;
        const char *id;
    } legacyColumns[] = {
        { "NameColumn", "System.ItemNameDisplay" },
        { "GitStatusColumn", "Files.Git.Status" },
        { "GitLastCommitDateColumn", "Files.Git.LastCommitDate" },
        { "GitLastCommitMessageColumn", "Files.Git.LastCommitMessage" },
        { "GitCommitAuthorColumn", "Files.Git.CommitAuthor" },
        { "GitLastCommitShaColumn", "Files.Git.LastCommitSha" },
        { "TagColumn", "Files.Tags" },
        { "PathColumn", "System.ItemPathDisplay" },
        { "OriginalPathColumn", "System.Recycle.DeletedFrom" },
        { "DateDeletedColumn", "System.Recycle.DateDeleted" },
        { "DateModifiedColumn", "System.DateModified" },
        { "DateCreatedColumn", "System.DateCreated" },
        { "ItemTypeColumn", "System.ItemTypeText" },
        { "SizeColumn", "System.Size" },
        { "StatusColumn", "System.StorageProviderUIStatus" }
    };
    for (const LegacyColumn &legacy : legacyColumns) {
        const JsonToken *legacyToken = viewModel.find(QString::fromLatin1(legacy.field));
        if (!legacyToken || legacyToken->kind != JsonKind::Object)
            continue;
        bool legacyOk = false;
        const FlatJsonObject legacyItem = raw_json::objectValue(*legacyToken, &legacyOk);
        if (!legacyOk)
            continue;
        const QString id = QString::fromLatin1(legacy.id);
        int columnIndex = -1;
        for (int i = 0; i < values.size(); ++i) {
            if (values.at(i).startsWith(id + QLatin1Char('|'))) {
                columnIndex = i;
                break;
            }
        }
        if (columnIndex < 0)
            continue;
        const QStringList parts = values.at(columnIndex).split(QLatin1Char('|'));
        double width = parts.size() > 1 ? QLocale::c().toDouble(parts.at(1)) : 0.0;
        const bool visibleByDefault = parts.size() < 3 || parts.at(2) != QStringLiteral("0");
        bool widthOk = false;
        if (const JsonToken *widthToken = legacyItem.find(QStringLiteral("UserLengthPixels"))) {
            bool numberOk = false;
            const double storedWidth = widthToken->toDouble(&numberOk);
            if (numberOk && storedWidth >= 0.0) {
                width = storedWidth;
                widthOk = true;
            }
        }
        if (!widthOk) {
            const JsonToken *userLength = legacyItem.find(QStringLiteral("UserLength"));
            if (userLength && userLength->kind == JsonKind::Object) {
                bool lengthOk = false;
                const FlatJsonObject lengthFields = raw_json::objectValue(*userLength, &lengthOk);
                if (lengthOk) {
                    const JsonToken *valueToken = lengthFields.find(QStringLiteral("Value"));
                    if (valueToken) {
                        bool numberOk = false;
                        const double value = valueToken->toDouble(&numberOk);
                        if (numberOk && value >= 0.0) {
                            width = value;
                            widthOk = true;
                        }
                    }
                }
            }
        }
        bool collapsed = !visibleByDefault;
        const JsonToken *collapsedToken = legacyItem.find(QStringLiteral("UserCollapsed"));
        if (collapsedToken) {
            bool collapsedOk = false;
            const bool storedCollapsed = collapsedToken->toBool(&collapsedOk);
            if (collapsedOk)
                collapsed = storedCollapsed;
        }
        if (id == QStringLiteral("System.ItemNameDisplay"))
            collapsed = false;
        values[columnIndex] = columnEntry(id, width, !collapsed);
    }
    return values;
}

QStringList LayoutPreferencesItem::columnOrder() const
{
    const JsonToken *viewModelToken = m_fields.find(QStringLiteral("ColumnsViewModel"));
    if (!viewModelToken)
        return m_defaults.columnOrder;
    bool objectOk = false;
    const FlatJsonObject viewModel = raw_json::objectValue(*viewModelToken, &objectOk);
    if (!objectOk)
        return m_defaults.columnOrder;
    const JsonToken *orderToken = viewModel.find(QStringLiteral("ColumnOrder"));
    if (!orderToken)
        return m_defaults.columnOrder;
    bool arrayOk = false;
    const QStringList values = raw_json::stringArray(*orderToken, &arrayOk);
    return arrayOk ? values : m_defaults.columnOrder;
}

FlatJsonObject LayoutPreferencesItem::columnsViewModelForWrite() const
{
    FlatJsonObject viewModel;
    const JsonToken *viewModelToken = m_fields.find(QStringLiteral("ColumnsViewModel"));
    if (viewModelToken) {
        bool objectOk = false;
        viewModel = raw_json::objectValue(*viewModelToken, &objectOk);
        Q_UNUSED(objectOk);
    }
    // Re-parse success is tracked locally; a malformed existing nested object
    // is replaced only because the caller requested an explicit write.
    bool currentColumnsOk = false;
    if (const JsonToken *token = viewModel.find(QStringLiteral("Columns"))) {
        bool arrayOk = false;
        raw_json::stringArray(*token, &arrayOk);
        currentColumnsOk = arrayOk;
    }
    if (!currentColumnsOk)
        viewModel.set(QStringLiteral("Columns"), raw_json::makeStringArrayToken(columns()));

    bool currentOrderOk = false;
    if (const JsonToken *token = viewModel.find(QStringLiteral("ColumnOrder"))) {
        bool arrayOk = false;
        raw_json::stringArray(*token, &arrayOk);
        currentOrderOk = arrayOk;
    }
    if (!currentOrderOk)
        viewModel.set(QStringLiteral("ColumnOrder"), raw_json::makeStringArrayToken(columnOrder()));

    const QStringList legacyNames = {
        QStringLiteral("IconColumn"), QStringLiteral("NameColumn"),
        QStringLiteral("GitStatusColumn"), QStringLiteral("GitLastCommitDateColumn"),
        QStringLiteral("GitLastCommitMessageColumn"), QStringLiteral("GitCommitAuthorColumn"),
        QStringLiteral("GitLastCommitShaColumn"), QStringLiteral("TagColumn"),
        QStringLiteral("PathColumn"), QStringLiteral("OriginalPathColumn"),
        QStringLiteral("DateDeletedColumn"), QStringLiteral("DateModifiedColumn"),
        QStringLiteral("DateCreatedColumn"), QStringLiteral("ItemTypeColumn"),
        QStringLiteral("SizeColumn"), QStringLiteral("StatusColumn")
    };
    for (const QString &name : legacyNames)
        viewModel.remove(name);
    return viewModel;
}

void LayoutPreferencesItem::setColumns(const QStringList &values)
{
    FlatJsonObject viewModel = columnsViewModelForWrite();
    viewModel.set(QStringLiteral("Columns"), raw_json::makeStringArrayToken(values));
    m_fields.set(QStringLiteral("ColumnsViewModel"), raw_json::makeObjectToken(viewModel));
    m_columnsDirty = true;
}

void LayoutPreferencesItem::setColumnOrder(const QStringList &values)
{
    FlatJsonObject viewModel = columnsViewModelForWrite();
    viewModel.set(QStringLiteral("ColumnOrder"), raw_json::makeStringArrayToken(values));
    m_fields.set(QStringLiteral("ColumnsViewModel"), raw_json::makeObjectToken(viewModel));
    m_columnsDirty = true;
}

LayoutPreferencesStore::LayoutPreferencesStore(const SettingsRoots &roots,
                                               const SettingsStore &globalSettings,
                                               SettingsStoreOptions options)
    : m_store(roots, QStringLiteral("layout_preferences.json"), std::move(options))
    , m_defaults(layoutDefaultsFromSettings(globalSettings))
    , m_syncAcrossDirectories(settingBool(globalSettings,
                                          QStringLiteral("SyncFolderPreferencesAcrossDirectories"),
                                          false))
{
}

SettingsDiagnostic LayoutPreferencesStore::load()
{
    return m_store.load();
}

LayoutLookupResult LayoutPreferencesStore::preferencesForPath(const QString &path,
                                                               const FolderIdentity &identity)
{
    LayoutLookupResult result{ LayoutPreferencesItem(m_defaults), false, false, QString() };
    const QString normalizedPath = normalizedAbsolutePath(path);
    if (normalizedPath.isEmpty() || m_syncAcrossDirectories)
        return result;
    const FolderIdentity verifiedIdentity = verifiedDirectoryIdentity(normalizedPath, identity);
    m_store.load();

    QVector<JsonToken> records;
    if (!parseArrayField(m_store, entriesKey, &records, nullptr))
        return result;
    int match = findRecordByPath(records, normalizedPath, QStringLiteral("lastKnownPath"));
    if (match < 0 && verifiedIdentity.valid) {
        match = findRecordByIdentity(records, verifiedIdentity);
        result.matchedByIdentity = match >= 0;
    }
    if (match < 0)
        return result;

    FlatJsonObject entry;
    if (!parseRecordObject(records.at(match), &entry))
        return result;
    const JsonToken *preferenceToken = entry.find(QStringLiteral("preferences"));
    if (!preferenceToken)
        return result;
    bool itemOk = false;
    result.preferences = LayoutPreferencesItem::fromJson(*preferenceToken, m_defaults, &itemOk);
    if (!itemOk)
        result.preferences = LayoutPreferencesItem(m_defaults);
    result.found = itemOk;
    result.lastKnownPath = recordPath(entry, QStringLiteral("lastKnownPath"));
    return result;
}

PreferenceWriteResult LayoutPreferencesStore::save(const QString &path,
                                                    const FolderIdentity &identity,
                                                    const LayoutPreferencesItem &preferences)
{
    const QString normalizedPath = normalizedAbsolutePath(path);
    if (normalizedPath.isEmpty())
        return invalidWrite(QStringLiteral("layout preference path must be an absolute Linux path"));
    if (m_syncAcrossDirectories)
        return invalidWrite(QStringLiteral("per-folder writes are disabled while SyncFolderPreferencesAcrossDirectories is true; update the global layout settings instead"));
    const FolderIdentity resolvedIdentity = verifiedDirectoryIdentity(normalizedPath, identity);
    bool malformedEntries = false;
    const FlushResult persistence = m_store.update([&](SettingsStore &store) {
        QVector<JsonToken> records;
        QString error;
        if (!parseArrayField(store, entriesKey, &records, &error)) {
            malformedEntries = true;
            return;
        }

        int match = findRecordByPath(records, normalizedPath, QStringLiteral("lastKnownPath"));
        if (match < 0)
            match = findRecordByIdentity(records, resolvedIdentity);

        FlatJsonObject entry;
        if (match >= 0)
            entry = objectFromRecord(records.at(match));
        entry.set(QStringLiteral("lastKnownPath"), JsonToken::fromString(normalizedPath));
        setIdentity(&entry, resolvedIdentity);
        entry.set(QStringLiteral("preferences"), preferences.toJson());

        QVector<int> duplicates;
        for (int i = 0; i < records.size(); ++i) {
            if (i == match)
                continue;
            FlatJsonObject candidate;
            if (parseRecordObject(records.at(i), &candidate)
                && (recordPath(candidate, QStringLiteral("lastKnownPath")) == normalizedPath
                    || sameIdentity(candidate, resolvedIdentity)))
                duplicates.append(i);
        }
        QVector<JsonToken> compacted = removeIndices(records, duplicates);
        if (match >= 0) {
            int compactedMatch = match;
            for (int duplicate : duplicates) {
                if (duplicate < match)
                    --compactedMatch;
            }
            compacted[compactedMatch] = raw_json::makeObjectToken(entry);
        } else {
            compacted.append(raw_json::makeObjectToken(entry));
        }
        store.setRaw(entriesKey, raw_json::makeArrayToken(compacted));
    });
    return malformedEntries
        ? writeResult(persistence, QStringLiteral("layout_preferences.json entries is not an array; original data was left untouched"))
        : writeResult(persistence);
}

FileTagDefinitionsStore::FileTagDefinitionsStore(const SettingsRoots &roots,
                                                 SettingsStoreOptions options)
    : m_store(roots, QStringLiteral("filetags.json"), std::move(options))
{
}

SettingsDiagnostic FileTagDefinitionsStore::load()
{
    return m_store.load();
}

QVector<FileTagDefinition> FileTagDefinitionsStore::builtInDefaults()
{
    return {
        { QStringLiteral("f7e0e137-2eb5-4fa4-a50d-ddd65df17c34"), QStringLiteral("Home"), QStringLiteral("#0072BD"), {} },
        { QStringLiteral("c84a8131-c4de-47d9-9440-26e859d14b3d"), QStringLiteral("Work"), QStringLiteral("#D95319"), {} },
        { QStringLiteral("d4b8d4bd-ceaf-4e58-ac61-a185fcf96c5d"), QStringLiteral("Photos"), QStringLiteral("#EDB120"), {} },
        { QStringLiteral("79376daf-c44a-4fe4-aa3b-8b30baea453e"), QStringLiteral("Important"), QStringLiteral("#77AC30"), {} }
    };
}

QVector<FileTagDefinition> FileTagDefinitionsStore::definitions(QString *error)
{
    m_store.load();
    const std::optional<JsonToken> token = m_store.rawValue(QStringLiteral("FileTagList"));
    if (!token.has_value() || token->kind == JsonKind::Null)
        return builtInDefaults();
    bool arrayOk = false;
    const QVector<JsonToken> elements = raw_json::arrayElements(*token, &arrayOk);
    if (!arrayOk) {
        if (error)
            *error = QStringLiteral("FileTagList is not a valid array; stored bytes were retained");
        return builtInDefaults();
    }
    QVector<FileTagDefinition> result;
    for (const JsonToken &element : elements) {
        bool objectOk = false;
        FlatJsonObject fields = raw_json::objectValue(element, &objectOk);
        if (!objectOk) {
            if (error)
                *error = QStringLiteral("a FileTagList entry is not an object; stored bytes were retained");
            return builtInDefaults();
        }
        FileTagDefinition definition;
        definition.uid = readStringField(fields, QStringLiteral("Uid"));
        definition.name = readStringField(fields, QStringLiteral("TagName"));
        definition.colorString = readStringField(fields, QStringLiteral("ColorString"));
        definition.serializedFields = std::move(fields);
        result.append(std::move(definition));
    }
    return result;
}

PreferenceWriteResult FileTagDefinitionsStore::saveDefinitions(const QVector<FileTagDefinition> &definitions)
{
    QSet<QString> seen;
    QVector<JsonToken> records;
    records.reserve(definitions.size());
    for (const FileTagDefinition &definition : definitions) {
        if (definition.uid.isEmpty() || seen.contains(definition.uid))
            return invalidWrite(QStringLiteral("tag UIDs must be non-empty and unique"));
        seen.insert(definition.uid);
        FlatJsonObject fields = definition.serializedFields;
        fields.set(QStringLiteral("Uid"), JsonToken::fromString(definition.uid));
        fields.set(QStringLiteral("TagName"), JsonToken::fromString(definition.name));
        fields.set(QStringLiteral("ColorString"), JsonToken::fromString(definition.colorString));
        records.append(raw_json::makeObjectToken(fields));
    }
    const FlushResult persistence = m_store.update([&](SettingsStore &store) {
        store.setRaw(QStringLiteral("FileTagList"), raw_json::makeArrayToken(records));
    });
    return writeResult(persistence);
}

FavoritesStore::FavoritesStore(const SettingsRoots &roots, SettingsStoreOptions options)
    : m_store(roots, QStringLiteral("pinned_folders.json"), SettingsStoreArea::Data, std::move(options))
{
}

SettingsDiagnostic FavoritesStore::load()
{
    return m_store.load();
}

QStringList FavoritesStore::paths()
{
    m_store.load();
    QVector<JsonToken> records;
    if (!parseArrayField(m_store, entriesKey, &records, nullptr))
        return {};
    QStringList result;
    QSet<QString> seen;
    for (const JsonToken &record : records) {
        QString path;
        if (record.kind == JsonKind::String) {
            bool ok = false;
            path = normalizedAbsolutePath(record.toString(&ok));
            if (!ok)
                path.clear();
        } else {
            FlatJsonObject object;
            if (parseRecordObject(record, &object))
                path = recordPath(object, QStringLiteral("path"));
        }
        if (!path.isEmpty() && !seen.contains(path)) {
            seen.insert(path);
            result.append(path);
        }
    }
    return result;
}

PreferenceWriteResult FavoritesStore::add(const QString &absolutePath)
{
    const QString path = normalizedAbsolutePath(absolutePath);
    if (path.isEmpty())
        return invalidWrite(QStringLiteral("favorite path must be absolute"));
    bool invalidEntries = false;
    const FlushResult persistence = m_store.update([&](SettingsStore &store) {
        QVector<JsonToken> records;
        QString error;
        if (!parseArrayField(store, entriesKey, &records, &error)) {
            invalidEntries = true;
            return;
        }
        QVector<JsonToken> normalized;
        normalized.reserve(records.size() + 1);
        QSet<QString> seen;
        bool found = false;
        for (const JsonToken &record : records) {
            QString existingPath;
            if (record.kind == JsonKind::String) {
                bool stringOk = false;
                const QString rawPath = record.toString(&stringOk);
                if (stringOk)
                    existingPath = normalizedAbsolutePath(rawPath);
            } else {
                FlatJsonObject object;
                if (parseRecordObject(record, &object))
                    existingPath = recordPath(object, QStringLiteral("path"));
            }
            if (existingPath.isEmpty()) {
                normalized.append(record);
                continue;
            }
            if (seen.contains(existingPath))
                continue;
            seen.insert(existingPath);
            if (existingPath == path)
                found = true;
            normalized.append(record);
        }
        if (!found) {
            FlatJsonObject entry;
            entry.set(QStringLiteral("path"), JsonToken::fromString(path));
            normalized.append(raw_json::makeObjectToken(entry));
        }
        if (normalized != records)
            store.setRaw(entriesKey, raw_json::makeArrayToken(normalized));
    });
    return invalidEntries
        ? writeResult(persistence, QStringLiteral("pinned_folders.json entries is not an array; original data was left untouched"))
        : writeResult(persistence);
}

PreferenceWriteResult FavoritesStore::remove(const QString &absolutePath)
{
    const QString path = normalizedAbsolutePath(absolutePath);
    if (path.isEmpty())
        return invalidWrite(QStringLiteral("favorite path must be absolute"));
    bool invalidEntries = false;
    const FlushResult persistence = m_store.update([&](SettingsStore &store) {
        QVector<JsonToken> records;
        QString error;
        if (!parseArrayField(store, entriesKey, &records, &error)) {
            invalidEntries = true;
            return;
        }
        QVector<JsonToken> retained;
        retained.reserve(records.size());
        for (const JsonToken &record : records) {
            FlatJsonObject object;
            if (parseRecordObject(record, &object) && recordPath(object, QStringLiteral("path")) == path)
                continue;
            if (record.kind == JsonKind::String) {
                bool ok = false;
                if (normalizedAbsolutePath(record.toString(&ok)) == path && ok)
                    continue;
            }
            retained.append(record);
        }
        if (retained != records)
            store.setRaw(entriesKey, raw_json::makeArrayToken(retained));
    });
    return invalidEntries
        ? writeResult(persistence, QStringLiteral("pinned_folders.json entries is not an array; original data was left untouched"))
        : writeResult(persistence);
}

PreferenceWriteResult FavoritesStore::move(const QString &absolutePath, int newIndex)
{
    const QString path = normalizedAbsolutePath(absolutePath);
    if (path.isEmpty())
        return invalidWrite(QStringLiteral("favorite path must be absolute"));
    bool invalidEntries = false;
    bool missingPath = false;
    bool invalidIndex = false;
    const FlushResult persistence = m_store.update([&](SettingsStore &store) {
        QVector<JsonToken> records;
        QString error;
        if (!parseArrayField(store, entriesKey, &records, &error)) {
            invalidEntries = true;
            return;
        }
        QVector<JsonToken> updatedRecords;
        QVector<int> favoritePositions;
        QVector<JsonToken> favorites;
        QStringList favoritePaths;
        QSet<QString> seen;
        for (const JsonToken &record : records) {
            QString recordPathValue;
            if (record.kind == JsonKind::String) {
                bool stringOk = false;
                const QString rawPath = record.toString(&stringOk);
                if (stringOk)
                    recordPathValue = normalizedAbsolutePath(rawPath);
            } else {
                FlatJsonObject object;
                if (parseRecordObject(record, &object))
                    recordPathValue = recordPath(object, QStringLiteral("path"));
            }
            if (recordPathValue.isEmpty()) {
                updatedRecords.append(record); // preserve unknown/future record in place
                continue;
            }
            if (seen.contains(recordPathValue))
                continue;
            seen.insert(recordPathValue);
            favoritePositions.append(updatedRecords.size());
            favorites.append(record);
            favoritePaths.append(recordPathValue);
            updatedRecords.append(record);
        }
        const int current = favoritePaths.indexOf(path);
        if (current < 0) {
            missingPath = true;
            return;
        }
        if (newIndex < 0 || newIndex >= favorites.size()) {
            invalidIndex = true;
            return;
        }
        if (current != newIndex) {
            const JsonToken record = favorites.takeAt(current);
            favoritePaths.removeAt(current);
            favorites.insert(newIndex, record);
            favoritePaths.insert(newIndex, path);
        }
        for (int i = 0; i < favoritePositions.size(); ++i)
            updatedRecords[favoritePositions.at(i)] = favorites.at(i);
        if (updatedRecords != records)
            store.setRaw(entriesKey, raw_json::makeArrayToken(updatedRecords));
    });
    if (invalidEntries)
        return writeResult(persistence, QStringLiteral("pinned_folders.json entries is not an array; original data was left untouched"));
    if (missingPath)
        return writeResult(persistence, QStringLiteral("favorite path was not found"));
    if (invalidIndex)
        return writeResult(persistence, QStringLiteral("favorite target index is out of range"));
    return writeResult(persistence);
}

ActionBindings ActionSettingsAdapter::actions(const SettingsStore &store)
{
    ActionBindings result;
    const std::optional<JsonToken> token = store.rawValue(QStringLiteral("ActionsV2"));
    if (!token.has_value() || token->kind == JsonKind::Null)
        return result;
    bool arrayOk = false;
    const QVector<JsonToken> records = raw_json::arrayElements(*token, &arrayOk);
    if (!arrayOk) {
        result.diagnostic = QStringLiteral("ActionsV2 is not an array; the stored token was retained");
        return result;
    }
    if (records.isEmpty())
        return result;
    result.useDefaults = false;
    for (const JsonToken &record : records) {
        if (record.kind != JsonKind::Object) {
            result.opaqueRecords.append(record);
            continue;
        }
        bool objectOk = false;
        FlatJsonObject fields = raw_json::objectValue(record, &objectOk);
        if (!objectOk) {
            result.opaqueRecords.append(record);
            continue;
        }
        ActionWithParameterItem item;
        item.commandCode = readStringField(fields, QStringLiteral("CommandCode"));
        item.keyBinding = readStringField(fields, QStringLiteral("KeyBinding"));
        item.commandParameter = readStringField(fields, QStringLiteral("CommandParameter"));
        item.serializedFields = std::move(fields);
        result.records.append(std::move(item));
    }
    return result;
}

PreferenceWriteResult ActionSettingsAdapter::setActions(SettingsStore &store,
                                                        const ActionBindings &actionsValue)
{
    QVector<JsonToken> records;
    if (!actionsValue.useDefaults) {
        records.reserve(actionsValue.records.size() + actionsValue.opaqueRecords.size());
        for (const ActionWithParameterItem &item : actionsValue.records) {
            FlatJsonObject fields = item.serializedFields;
            fields.set(QStringLiteral("CommandCode"), JsonToken::fromString(item.commandCode));
            fields.set(QStringLiteral("KeyBinding"), JsonToken::fromString(item.keyBinding));
            fields.set(QStringLiteral("CommandParameter"), JsonToken::fromString(item.commandParameter));
            records.append(raw_json::makeObjectToken(fields));
        }
        for (const JsonToken &record : actionsValue.opaqueRecords)
            records.append(record);
    }
    const JsonToken token = raw_json::makeArrayToken(records);
    return writeResult(store.update([&](SettingsStore &fresh) {
        fresh.setRaw(QStringLiteral("ActionsV2"), token);
    }));
}

ToolbarItemsRead ActionSettingsAdapter::toolbarItems(const SettingsStore &store,
                                                     const QString &context)
{
    ToolbarItemsRead result;
    const std::optional<JsonToken> token = store.rawValue(QStringLiteral("CustomToolbarItems"));
    if (!token.has_value() || token->kind == JsonKind::Null)
        return result;
    FlatJsonObject contexts;
    if (!parseObjectToken(*token, &contexts)) {
        result.diagnostic = QStringLiteral("CustomToolbarItems is not an object; stored data was retained");
        return result;
    }
    const JsonToken *contextToken = contexts.find(context);
    if (!contextToken)
        return result;
    if (contextToken->kind == JsonKind::Null)
        return result;
    result.found = true;
    if (!parseToolbarEntries(*contextToken, &result))
        result.diagnostic = QStringLiteral("toolbar context is not an array; stored data was retained");
    return result;
}

PreferenceWriteResult ActionSettingsAdapter::setToolbarItems(SettingsStore &store,
                                                             const QString &context,
                                                             const ToolbarItemsRead &items)
{
    if (context.isEmpty())
        return invalidWrite(QStringLiteral("toolbar context key must not be empty"));
    QVector<JsonToken> records;
    records.reserve(items.records.size() + items.opaqueRecords.size());
    for (const ToolbarItemSettingsEntry &entry : items.records)
        records.append(toolbarEntryToken(entry));
    for (const JsonToken &record : items.opaqueRecords)
        records.append(record);
    const JsonToken array = raw_json::makeArrayToken(records);
    bool invalidObject = false;
    const FlushResult persistence = store.update([&](SettingsStore &fresh) {
        FlatJsonObject contexts;
        const std::optional<JsonToken> token = fresh.rawValue(QStringLiteral("CustomToolbarItems"));
        if (token.has_value() && token->kind != JsonKind::Null && !parseObjectToken(*token, &contexts)) {
            invalidObject = true;
            return;
        }
        if (items.found) {
            contexts.set(context, array);
        } else {
            contexts.remove(context);
            if (contexts.isEmpty()) {
                fresh.remove(QStringLiteral("CustomToolbarItems"));
                return;
            }
        }
        fresh.setRaw(QStringLiteral("CustomToolbarItems"), raw_json::makeObjectToken(contexts));
    });
    return invalidObject
        ? writeResult(persistence, QStringLiteral("CustomToolbarItems is not an object; original data was left untouched"))
        : writeResult(persistence);
}

QStringList ActionSettingsAdapter::lastKnownToolbarDefaults(const SettingsStore &store,
                                                            const QString &context,
                                                            bool *ok)
{
    if (ok)
        *ok = true;
    const std::optional<JsonToken> token = store.rawValue(QStringLiteral("LastKnownToolbarDefaults"));
    if (!token.has_value() || token->kind == JsonKind::Null)
        return {};
    FlatJsonObject contexts;
    if (!parseObjectToken(*token, &contexts)) {
        if (ok)
            *ok = false;
        return {};
    }
    const JsonToken *contextToken = contexts.find(context);
    if (!contextToken)
        return {};
    bool arrayOk = false;
    const QStringList result = raw_json::stringArray(*contextToken, &arrayOk);
    if (ok)
        *ok = arrayOk;
    return arrayOk ? result : QStringList();
}

PreferenceWriteResult ActionSettingsAdapter::setLastKnownToolbarDefaults(SettingsStore &store,
                                                                         const QString &context,
                                                                         const QStringList &commandCodes)
{
    if (context.isEmpty())
        return invalidWrite(QStringLiteral("toolbar context key must not be empty"));
    const JsonToken array = raw_json::makeStringArrayToken(commandCodes);
    bool invalidObject = false;
    const FlushResult persistence = store.update([&](SettingsStore &fresh) {
        FlatJsonObject contexts;
        const std::optional<JsonToken> token = fresh.rawValue(QStringLiteral("LastKnownToolbarDefaults"));
        if (token.has_value() && token->kind != JsonKind::Null && !parseObjectToken(*token, &contexts)) {
            invalidObject = true;
            return;
        }
        contexts.set(context, array);
        fresh.setRaw(QStringLiteral("LastKnownToolbarDefaults"), raw_json::makeObjectToken(contexts));
    });
    return invalidObject
        ? writeResult(persistence, QStringLiteral("LastKnownToolbarDefaults is not an object; original data was left untouched"))
        : writeResult(persistence);
}

QStringList ContextMenuSettingsAdapter::keys()
{
    QStringList result;
    for (const auto &item : contextMenuDefaults())
        result.append(item.first);
    return result;
}

bool ContextMenuSettingsAdapter::isKnownKey(const QString &key)
{
    return std::any_of(contextMenuDefaults().cbegin(), contextMenuDefaults().cend(),
                       [&](const auto &item) { return item.first == key; });
}

SettingsRead<bool> ContextMenuSettingsAdapter::read(const SettingsStore &store, const QString &key)
{
    for (const auto &item : contextMenuDefaults()) {
        if (item.first == key)
            return store.getBool(key, item.second);
    }
    SettingsRead<bool> result;
    result.status = ReadStatus::TypeMismatch;
    result.value = false;
    result.message = QStringLiteral("unknown context-menu setting key");
    return result;
}

PreferenceWriteResult ContextMenuSettingsAdapter::write(SettingsStore &store,
                                                         const QString &key,
                                                         bool value)
{
    if (!isKnownKey(key))
        return invalidWrite(QStringLiteral("unknown context-menu setting key"));
    return writeResult(store.update([&](SettingsStore &fresh) { fresh.setBool(key, value); }));
}

SortOptionsSnapshot resolveSortOptions(const SettingsStore &globalSettings,
                                       const LayoutPreferencesItem *folderPreferences)
{
    SortOptionsSnapshot result;
    const qint64 sortOption = folderPreferences
        ? folderPreferences->directorySortOption()
        : settingInt(globalSettings, QStringLiteral("DefaultSortOption"), 0);
    const qint64 direction = folderPreferences
        ? folderPreferences->directorySortDirection()
        : settingInt(globalSettings, QStringLiteral("DefaultDirectorySortDirection"), 0);
    const qint64 groupOption = folderPreferences
        ? folderPreferences->directoryGroupOption()
        : settingInt(globalSettings, QStringLiteral("DefaultGroupOption"), 0);
    const qint64 groupDirection = folderPreferences
        ? folderPreferences->directoryGroupDirection()
        : settingInt(globalSettings, QStringLiteral("DefaultDirectoryGroupDirection"), 0);
    const qint64 groupByDateUnit = folderPreferences
        ? folderPreferences->directoryGroupByDateUnit()
        : settingInt(globalSettings, QStringLiteral("DefaultGroupByDateUnit"), 0);

    result.sortOption = static_cast<SortOption>(sortOption);
    result.direction = static_cast<SortDirection>(direction);
    result.sortDirectoriesAlongsideFiles = folderPreferences
        ? folderPreferences->sortDirectoriesAlongsideFiles()
        : settingBool(globalSettings, QStringLiteral("DefaultSortDirectoriesAlongsideFiles"), false);
    result.sortFilesFirst = folderPreferences
        ? folderPreferences->sortFilesFirst()
        : settingBool(globalSettings, QStringLiteral("DefaultSortFilesFirst"), false);
    result.groupOption = static_cast<GroupOption>(groupOption);
    result.sortPropertyId = folderPreferences
        ? folderPreferences->directorySortPropertyId()
        : settingString(globalSettings, QStringLiteral("DefaultSortColumnId"));
    result.groupPropertyId = folderPreferences
        ? folderPreferences->directoryGroupPropertyId()
        : settingString(globalSettings, QStringLiteral("DefaultGroupColumnId"));
    result.groupDirection = static_cast<SortDirection>(groupDirection);
    result.groupByDateUnit = static_cast<GroupByDateUnit>(groupByDateUnit);
    result.hiddenItems.showDotFiles = settingBool(globalSettings, QStringLiteral("ShowDotFiles"), true);
    result.hiddenItems.showHiddenItems = settingBool(globalSettings, QStringLiteral("ShowHiddenItems"), false);
    return result;
}

FileTagAssociationStore::FileTagAssociationStore(const SettingsRoots &roots,
                                                 XattrHooks hooks,
                                                 SettingsStoreOptions options)
    : m_fallback(roots, QStringLiteral("file_tags.json"), SettingsStoreArea::Data, std::move(options))
    , m_hooks(std::move(hooks))
{
}

TagAssociationReadResult FileTagAssociationStore::readFallback(const QString &path,
                                                               const FolderIdentity &identity)
{
    TagAssociationReadResult result;
    result.backend = TagAssociationBackend::DataFallback;
    const SettingsDiagnostic loaded = m_fallback.load();
    if (loaded.isError() && m_fallback.isReadOnly()) {
        result.ok = false;
        result.message = loaded.message;
        result.errnoValue = loaded.errnoValue;
        return result;
    }
    QVector<JsonToken> records;
    QString error;
    if (!parseArrayField(m_fallback, entriesKey, &records, &error)) {
        result.ok = false;
        result.message = error;
        return result;
    }
    const int match = findFallbackAssociation(records, path, identity);
    if (match < 0) {
        result.ok = true;
        return result;
    }
    FlatJsonObject entry;
    if (!parseRecordObject(records.at(match), &entry)) {
        result.ok = false;
        result.message = QStringLiteral("tag association entry is not an object");
        return result;
    }
    const JsonToken *uids = entry.find(QStringLiteral("tagUids"));
    if (!uids) {
        result.ok = true;
        return result;
    }
    bool arrayOk = false;
    result.tagUids = raw_json::stringArray(*uids, &arrayOk);
    result.ok = arrayOk;
    if (!arrayOk)
        result.message = QStringLiteral("tag association tagUids is not a string array; stored data was retained");
    return result;
}

TagAssociationReadResult FileTagAssociationStore::tagsForPath(const QString &absolutePath)
{
    TagAssociationReadResult result;
    const QString path = normalizedAbsolutePath(absolutePath);
    if (path.isEmpty()) {
        result.message = QStringLiteral("tag path must be absolute");
        result.errnoValue = EINVAL;
        return result;
    }
    const PathIdentity stat = pathIdentityNoFollow(path);
    if (stat.exists && !stat.isSymlink) {
        QByteArray value;
        const int error = m_hooks.read ? m_hooks.read(path, &value) : readXattrNoFollow(path, &value);
        if (error == 0) {
            const std::optional<JsonToken> token = JsonToken::parse(value);
            if (!token || token->kind != JsonKind::Array) {
                result.message = QStringLiteral("user.files.tags xattr is not a valid JSON array");
                result.errnoValue = EINVAL;
                return result;
            }
            bool arrayOk = false;
            result.tagUids = raw_json::stringArray(*token, &arrayOk);
            result.ok = arrayOk;
            result.backend = TagAssociationBackend::Xattr;
            if (!arrayOk)
                result.message = QStringLiteral("user.files.tags xattr must contain string UIDs");
            return result;
        }
        if (!isRecoverableXattrFailure(error)) {
            result.errnoValue = error;
            result.message = QString::fromLocal8Bit(std::strerror(error));
            return result;
        }
    }
    return readFallback(path, stat.identity);
}

PreferenceWriteResult FileTagAssociationStore::updateFallback(const QString &path,
                                                              const FolderIdentity &identity,
                                                              const QStringList &tagUids,
                                                              bool removeRecord)
{
    bool invalidEntries = false;
    const FlushResult persistence = m_fallback.update([&](SettingsStore &store) {
        QVector<JsonToken> records;
        QString error;
        if (!parseArrayField(store, entriesKey, &records, &error)) {
            invalidEntries = true;
            return;
        }
        const QVector<int> matches = matchingRecords(records, path, identity, QStringLiteral("path"));
        if (removeRecord) {
            if (!matches.isEmpty())
                store.setRaw(entriesKey, raw_json::makeArrayToken(removeIndices(records, matches)));
            return;
        }

        FlatJsonObject entry;
        if (!matches.isEmpty())
            entry = objectFromRecord(records.at(matches.first()));
        entry.set(QStringLiteral("path"), JsonToken::fromString(path));
        setIdentity(&entry, identity);
        entry.set(QStringLiteral("tagUids"), raw_json::makeStringArrayToken(tagUids));
        QVector<JsonToken> updated = removeIndices(records, matches);
        if (matches.isEmpty())
            updated.append(raw_json::makeObjectToken(entry));
        else {
            const int firstIndex = matches.first();
            int writeIndex = firstIndex;
            for (int match : matches) {
                if (match < firstIndex)
                    --writeIndex;
            }
            updated.insert(writeIndex, raw_json::makeObjectToken(entry));
        }
        store.setRaw(entriesKey, raw_json::makeArrayToken(updated));
    });
    return invalidEntries
        ? writeResult(persistence, QStringLiteral("file_tags.json entries is not an array; original data was left untouched"))
        : writeResult(persistence);
}

TagAssociationWriteResult FileTagAssociationStore::setTags(const QString &absolutePath,
                                                           const QStringList &tagUids)
{
    TagAssociationWriteResult result;
    const QString path = normalizedAbsolutePath(absolutePath);
    if (path.isEmpty()) {
        result.errnoValue = EINVAL;
        result.message = QStringLiteral("tag path must be absolute");
        return result;
    }
    const PathIdentity stat = pathIdentityNoFollow(path);
    if (!stat.exists) {
        result.errnoValue = stat.error == 0 ? ENOENT : stat.error;
        result.message = QStringLiteral("tag target does not exist without following symlinks");
        return result;
    }
    const QStringList uniqueUids = deduplicatedTagUids(tagUids);
    const JsonToken xattrToken = raw_json::makeStringArrayToken(uniqueUids);
    const QByteArray xattrValue = xattrToken.raw;
    bool useFallback = stat.isSymlink;

    if (!useFallback) {
        int error = 0;
        if (uniqueUids.isEmpty()) {
            error = m_hooks.remove ? m_hooks.remove(path) : removeXattrNoFollow(path);
            if (error == ENODATA)
                error = 0;
        } else {
            error = m_hooks.write ? m_hooks.write(path, xattrValue) : writeXattrNoFollow(path, xattrValue);
        }
        if (error == 0) {
            result.backend = TagAssociationBackend::Xattr;
            result.ok = true;
            result.fallbackPersistence = updateFallback(path, stat.identity, {}, true);
            if (!result.fallbackPersistence.ok) {
                result.ok = false;
                result.partial = true;
                result.message = QStringLiteral("xattr was updated, but the stale data fallback could not be removed: ")
                                 + result.fallbackPersistence.message;
            }
            return result;
        }
        if (!isRecoverableXattrFailure(error)) {
            result.errnoValue = error;
            result.message = QString::fromLocal8Bit(std::strerror(error));
            return result;
        }
        useFallback = true;
    }

    const PreferenceWriteResult persisted = uniqueUids.isEmpty()
        ? updateFallback(path, stat.identity, {}, true)
        : updateFallback(path, stat.identity, uniqueUids, false);
    result.fallbackPersistence = persisted;
    result.backend = TagAssociationBackend::DataFallback;
    result.ok = persisted.ok;
    result.message = persisted.message;
    return result;
}

} // namespace files::settings
