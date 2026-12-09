// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/settings_archive.h"

#include "settings/raw_json_values.h"
#include "settings/preference_adapters.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <sys/stat.h>

namespace files::settings {
namespace {

const QString manifestName = QStringLiteral("manifest.json");
const QStringList legacyNames = {
    QStringLiteral("user_settings.json"), QStringLiteral("filetags.json"),
    QStringLiteral("filetags.db"), QStringLiteral("user_settings.db")
};
const QSet<QString> fixedNames = {
    QStringLiteral("user_settings.json"), QStringLiteral("filetags.json"),
    QStringLiteral("filetags.db"), QStringLiteral("user_settings.db"),
    QStringLiteral("pinned_folders.json")
};
const QSet<QString> excludedSettings = {
    QStringLiteral("LastSessionTabList"), QStringLiteral("LastSessionSelectedTabIndex"),
    QStringLiteral("LastCrashedTabList"), QStringLiteral("PathHistoryList"),
    QStringLiteral("PreviousSearchQueriesList"),
    QStringLiteral("PreviousArchiveExtractionLocations")
};

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool safeMemberName(const QString &name, bool allowTheme)
{
    if (name.isEmpty() || name.startsWith(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QChar::Null) || name.contains(QLatin1Char(':')))
        return false;
    const QStringList parts = name.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const QString &part : parts) {
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral(".."))
            return false;
        for (QChar c : part) {
            if (c.unicode() < 0x20 || c.unicode() == 0x7f)
                return false;
        }
    }
    if (name == manifestName || fixedNames.contains(name))
        return true;
    if (!allowTheme || parts.size() != 3 || parts.at(0) != QStringLiteral("themes"))
        return false;
    // Prevent surprising hidden/extension-less or executable-looking assets.
    const QString &themeId = parts.at(1);
    const QString &asset = parts.at(2);
    if (themeId.isEmpty() || asset.isEmpty() || asset.startsWith(QLatin1Char('.')))
        return false;
    static const QStringList extensions = {
        QStringLiteral(".png"), QStringLiteral(".jpg"), QStringLiteral(".jpeg"),
        QStringLiteral(".webp"), QStringLiteral(".svg"), QStringLiteral(".json"),
        QStringLiteral(".qss"), QStringLiteral(".ttf"), QStringLiteral(".otf")
    };
    const QString lower = asset.toLower();
    return std::any_of(extensions.cbegin(), extensions.cend(), [&lower](const QString &extension) {
        return lower.endsWith(extension);
    });
}

bool validUtf8Name(const char *bytes, QString *name)
{
    if (!bytes)
        return false;
    const QByteArray raw(bytes);
    const QString decoded = QString::fromUtf8(raw.constData(), raw.size());
    if (decoded.toUtf8() != raw)
        return false;
    *name = decoded;
    return true;
}

bool jsonObject(const QByteArray &bytes, FlatJsonObject *object, QString *error)
{
    if (QString::fromUtf8(bytes.constData(), bytes.size()).toUtf8() != bytes)
        return fail(error, QStringLiteral("JSON member is not valid UTF-8"));
    FlatJsonError parseError;
    *object = FlatJsonObject::parse(bytes, &parseError);
    if (parseError.isError())
        return fail(error, QStringLiteral("invalid JSON object at byte %1: %2")
                              .arg(parseError.offset).arg(parseError.message));
    return true;
}

QString digest(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString safeLinuxArchivePath(const QString &path)
{
    // A leading double slash may be a Windows UNC path. Do not reinterpret it
    // as a POSIX path; backslashes are similarly retained as dormant data.
    if (!path.startsWith(QLatin1Char('/')) || path.startsWith(QStringLiteral("//"))
        || path.contains(QLatin1Char('\\')))
        return {};
    return normalizedAbsolutePath(path);
}

bool manifestEntries(const JsonToken &token, QVector<ArchiveMember> *members,
                     const QHash<QString, ArchiveMember> &archiveMembers,
                     QString *error)
{
    bool arrayOk = false;
    const QVector<JsonToken> entries = raw_json::arrayElements(token, &arrayOk);
    if (!arrayOk)
        return fail(error, QStringLiteral("manifest members must be an array"));
    QSet<QString> seen;
    if (entries.isEmpty() || entries.size() != archiveMembers.size() - 1)
        return fail(error, QStringLiteral("manifest member count does not match archive or is empty"));
    for (const JsonToken &entryToken : entries) {
        FlatJsonObject entry;
        bool objectOk = false;
        entry = raw_json::objectValue(entryToken, &objectOk);
        if (!objectOk)
            return fail(error, QStringLiteral("manifest member descriptor is not an object"));
        const JsonToken *nameToken = entry.find(QStringLiteral("name"));
        const JsonToken *lengthToken = entry.find(QStringLiteral("length"));
        const JsonToken *hashToken = entry.find(QStringLiteral("sha256"));
        bool nameOk = false, lengthOk = false, hashOk = false;
        const QString name = nameToken ? nameToken->toString(&nameOk) : QString();
        const qint64 length = lengthToken ? lengthToken->toInt(&lengthOk) : -1;
        const QString hash = hashToken ? hashToken->toString(&hashOk) : QString();
        if (!nameOk || !lengthOk || length < 0 || !hashOk || hash.size() != 64
            || !safeMemberName(name, true) || name == manifestName || seen.contains(name))
            return fail(error, QStringLiteral("invalid or duplicate manifest member descriptor"));
        seen.insert(name);
        const auto found = archiveMembers.constFind(name);
        if (found == archiveMembers.cend())
            return fail(error, QStringLiteral("manifest names a missing member: %1").arg(name));
        if (length != found->bytes.size())
            return fail(error, QStringLiteral("manifest length mismatch for %1").arg(name));
        if (hash.compare(digest(found->bytes), Qt::CaseInsensitive) != 0)
            return fail(error, QStringLiteral("manifest SHA-256 mismatch for %1").arg(name));
        members->append(found.value());
    }
    return true;
}

bool readArchiveBuffer(const QByteArray &zipBytes, const ArchiveLimits &limits,
                       QHash<QString, ArchiveMember> *found, QString *error)
{
    if (zipBytes.size() < 4 || zipBytes.size() > limits.maxArchiveBytes
        || zipBytes.left(4) != QByteArray::fromHex("504b0304"))
        return fail(error, QStringLiteral("archive is empty, has an executable preamble, or exceeds configured limit"));
    struct ReaderDeleter {
        void operator()(archive *value) const { if (value) archive_read_free(value); }
    };
    std::unique_ptr<archive, ReaderDeleter> reader(archive_read_new());
    if (!reader)
        return fail(error, QStringLiteral("could not allocate ZIP reader"));
    archive_read_support_format_zip(reader.get());
    archive_read_support_filter_none(reader.get());
    if (archive_read_open_memory(reader.get(), zipBytes.constData(),
                                 static_cast<size_t>(zipBytes.size())) != ARCHIVE_OK)
        return fail(error, QStringLiteral("invalid or unsupported ZIP archive"));

    qint64 total = 0;
    int count = 0;
    archive_entry *entry = nullptr;
    int status = ARCHIVE_OK;
    while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        if (++count > limits.maxMembers)
            return fail(error, QStringLiteral("archive contains too many members"));
        if (archive_format(reader.get()) != ARCHIVE_FORMAT_ZIP)
            return fail(error, QStringLiteral("archive format is not ZIP"));
        QString name;
        if (!validUtf8Name(archive_entry_pathname(entry), &name)
            || !safeMemberName(name, true))
            return fail(error, QStringLiteral("unsafe or unsupported archive member name"));
        if (found->contains(name))
            return fail(error, QStringLiteral("duplicate archive member: %1").arg(name));
        if (archive_entry_filetype(entry) != AE_IFREG || archive_entry_symlink(entry)
            || archive_entry_hardlink(entry) || archive_entry_sparse_count(entry) > 0)
            return fail(error, QStringLiteral("non-regular, linked, or sparse member rejected: %1").arg(name));
        const mode_t mode = archive_entry_perm(entry);
        if ((mode & 0111) != 0)
            return fail(error, QStringLiteral("executable archive member rejected: %1").arg(name));
        if (archive_entry_is_encrypted(entry) != 0)
            return fail(error, QStringLiteral("encrypted or encryption-metadata-unknown member rejected: %1").arg(name));
        const la_int64_t declared = archive_entry_size(entry);
        const qint64 maxForMember = name.startsWith(QStringLiteral("themes/"))
            ? limits.maxThemeAssetBytes : limits.maxMemberBytes;
        if (declared < 0 || declared > maxForMember || declared > limits.maxMemberBytes)
            return fail(error, QStringLiteral("archive member exceeds size limit: %1").arg(name));

        QByteArray data;
        data.reserve(static_cast<int>(declared));
        char block[16 * 1024];
        for (;;) {
            const la_ssize_t bytes = archive_read_data(reader.get(), block, sizeof(block));
            if (bytes == 0)
                break;
            if (bytes < 0)
                return fail(error, QStringLiteral("could not decompress archive member: %1").arg(name));
            if (data.size() + bytes > maxForMember || data.size() + bytes > limits.maxMemberBytes)
                return fail(error, QStringLiteral("expanded archive member exceeds size limit: %1").arg(name));
            data.append(block, static_cast<int>(bytes));
        }
        if (data.size() != declared)
            return fail(error, QStringLiteral("archive member length mismatch: %1").arg(name));
        total += data.size();
        if (total > limits.maxTotalMemberBytes)
            return fail(error, QStringLiteral("expanded archive exceeds total size limit"));
        found->insert(name, ArchiveMember{name, data});
    }
    if (status != ARCHIVE_EOF)
        return fail(error, QStringLiteral("ZIP central directory or member data is malformed"));
    return true;
}

bool writeZip(const QVector<ArchiveMember> &members, QByteArray *out, QString *error)
{
    struct WriterDeleter {
        void operator()(archive *value) const { if (value) archive_write_free(value); }
    };
    std::unique_ptr<archive, WriterDeleter> writer(archive_write_new());
    if (!writer)
        return fail(error, QStringLiteral("could not allocate ZIP writer"));
    archive_write_set_format_zip(writer.get());
    archive_write_zip_set_compression_store(writer.get());
    QByteArray buffer(20 * 1024 * 1024, '\0');
    size_t used = 0;
    if (archive_write_open_memory(writer.get(), buffer.data(), static_cast<size_t>(buffer.size()), &used)
        != ARCHIVE_OK)
        return fail(error, QStringLiteral("could not open in-memory ZIP output"));
    for (const ArchiveMember &member : members) {
        archive_entry *entry = archive_entry_new();
        if (!entry)
            return fail(error, QStringLiteral("could not allocate ZIP member"));
        const QByteArray name = member.name.toUtf8();
        archive_entry_set_pathname_utf8(entry, name.constData());
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0600);
        archive_entry_set_size(entry, member.bytes.size());
        if (archive_write_header(writer.get(), entry) != ARCHIVE_OK) {
            archive_entry_free(entry);
            return fail(error, QStringLiteral("could not write ZIP member header"));
        }
        const la_ssize_t written = archive_write_data(writer.get(), member.bytes.constData(),
                                                       static_cast<size_t>(member.bytes.size()));
        archive_entry_free(entry);
        if (written != member.bytes.size())
            return fail(error, QStringLiteral("could not write complete ZIP member"));
    }
    if (archive_write_close(writer.get()) != ARCHIVE_OK)
        return fail(error, QStringLiteral("could not finalize ZIP archive"));
    if (used > static_cast<size_t>(buffer.size()))
        return fail(error, QStringLiteral("ZIP output exceeded its fixed buffer"));
    *out = buffer.left(static_cast<int>(used));
    return true;
}

} // namespace

ArchiveReadResult readSettingsArchive(const QByteArray &zipBytes, const ArchiveLimits &limits)
{
    ArchiveReadResult result;
    QHash<QString, ArchiveMember> found;
    if (!readArchiveBuffer(zipBytes, limits, &found, &result.error))
        return result;
    const bool hasManifest = found.contains(manifestName);
    if (!hasManifest) {
        if (found.isEmpty()) {
            result.error = QStringLiteral("empty legacy settings archive rejected");
            return result;
        }
        for (auto it = found.cbegin(); it != found.cend(); ++it) {
            if (!legacyNames.contains(it.key())) {
                result.error = QStringLiteral("legacy ZIP contains a member outside the strict Windows allowlist");
                return result;
            }
        }
        result.legacyWithoutManifest = true;
        for (const QString &name : legacyNames) {
            if (found.contains(name))
                result.members.append(found.value(name));
        }
        result.ok = true;
        result.zipBytes = zipBytes;
        return result;
    }

    FlatJsonObject manifest;
    if (!jsonObject(found.value(manifestName).bytes, &manifest, &result.error))
        return result;
    const JsonToken *format = manifest.find(QStringLiteral("format"));
    const JsonToken *version = manifest.find(QStringLiteral("version"));
    const JsonToken *appVersion = manifest.find(QStringLiteral("appVersion"));
    const JsonToken *membersToken = manifest.find(QStringLiteral("members"));
    bool formatOk = false, versionOk = false, appOk = false;
    if (!format || format->toString(&formatOk) != QStringLiteral("files-settings-archive")
        || !formatOk || !version || version->toInt(&versionOk) != 1 || !versionOk
        || !appVersion || appVersion->toString(&appOk).isEmpty() || !appOk || !membersToken) {
        result.error = QStringLiteral("unsupported or malformed archive manifest");
        return result;
    }
    QVector<ArchiveMember> ordered;
    if (!manifestEntries(*membersToken, &ordered, found, &result.error))
        return result;
    result.members = ordered;
    result.ok = true;
    result.zipBytes = zipBytes;
    return result;
}

ArchiveReadResult writeSettingsArchive(const QVector<ArchiveMember> &members,
                                      const ArchiveExportOptions &options)
{
    ArchiveReadResult result;
    if (options.appVersion.trimmed().isEmpty()) {
        result.error = QStringLiteral("app version is required in the archive manifest");
        return result;
    }
    QHash<QString, ArchiveMember> unique;
    qint64 total = 0;
    for (const ArchiveMember &member : members) {
        if (!safeMemberName(member.name, false) || member.name == manifestName
            || (!legacyNames.contains(member.name)
                && (member.name != QStringLiteral("pinned_folders.json")
                    || !options.includePinnedFolders))) {
            result.error = QStringLiteral("export member is not in the settings allowlist");
            return result;
        }
        if (unique.contains(member.name)) {
            result.error = QStringLiteral("duplicate export member: %1").arg(member.name);
            return result;
        }
        if (member.bytes.size() > options.limits.maxMemberBytes) {
            result.error = QStringLiteral("export member exceeds size limit: %1").arg(member.name);
            return result;
        }
        ArchiveMember exportMember = member;
        if (member.name == QStringLiteral("user_settings.json")) {
            FlatJsonObject settings;
            if (!jsonObject(member.bytes, &settings, &result.error))
                return result;
            for (const QString &key : excludedSettings)
                settings.remove(key);
            exportMember.bytes = settings.serialize();
        }
        const auto jsonToken = (member.name.endsWith(QStringLiteral(".json"))
                                || member.name.endsWith(QStringLiteral(".db")))
            ? JsonToken::parse(exportMember.bytes) : std::optional<JsonToken>();
        if ((member.name.endsWith(QStringLiteral(".json"))
             || member.name.endsWith(QStringLiteral(".db"))) && !jsonToken) {
            result.error = QStringLiteral("export JSON member is malformed: %1").arg(member.name);
            return result;
        }
        if ((member.name == QStringLiteral("user_settings.json")
             || member.name == QStringLiteral("filetags.json")
             || member.name == QStringLiteral("pinned_folders.json"))
            && jsonToken->kind != JsonKind::Object) {
            result.error = QStringLiteral("export settings member must be a JSON object: %1").arg(member.name);
            return result;
        }
        if ((member.name == QStringLiteral("filetags.db")
             || member.name == QStringLiteral("user_settings.db"))
            && jsonToken->kind != JsonKind::Array) {
            result.error = QStringLiteral("legacy .db compatibility members must be JSON arrays");
            return result;
        }
        unique.insert(exportMember.name, exportMember);
    }
    if (options.includePinnedFolders) {
        if (unique.contains(QStringLiteral("pinned_folders.json"))) {
            result.error = QStringLiteral("pinned_folders.json was supplied twice");
            return result;
        }
        const auto token = JsonToken::parse(options.pinnedFoldersJson);
        if (!token || token->kind != JsonKind::Object
            || options.pinnedFoldersJson.size() > options.limits.maxMemberBytes) {
            result.error = QStringLiteral("selected pinned folders data is not a bounded JSON object");
            return result;
        }
        unique.insert(QStringLiteral("pinned_folders.json"),
                      {QStringLiteral("pinned_folders.json"), options.pinnedFoldersJson});
    }
    for (const ThemeAsset &asset : options.selectedThemeAssets) {
        if (!safeMemberName(asset.archiveName, true)
            || !asset.archiveName.startsWith(QStringLiteral("themes/"))
            || asset.bytes.size() > options.limits.maxThemeAssetBytes
            || unique.contains(asset.archiveName)) {
            result.error = QStringLiteral("invalid, duplicate, or oversized selected theme asset");
            return result;
        }
        unique.insert(asset.archiveName, {asset.archiveName, asset.bytes});
    }
    if (unique.size() + 1 > options.limits.maxMembers) {
        result.error = QStringLiteral("export contains too many members");
        return result;
    }
    QVector<ArchiveMember> payload;
    payload.reserve(unique.size());
    for (auto it = unique.cbegin(); it != unique.cend(); ++it) {
        total += it->bytes.size();
        payload.append(it.value());
    }
    if (total > options.limits.maxTotalMemberBytes) {
        result.error = QStringLiteral("export exceeds total uncompressed size limit");
        return result;
    }
    std::sort(payload.begin(), payload.end(), [](const ArchiveMember &a, const ArchiveMember &b) {
        return a.name < b.name;
    });

    QJsonArray descriptors;
    for (const ArchiveMember &member : payload) {
        QJsonObject descriptor;
        descriptor.insert(QStringLiteral("name"), member.name);
        descriptor.insert(QStringLiteral("length"), member.bytes.size());
        descriptor.insert(QStringLiteral("sha256"), digest(member.bytes));
        descriptors.append(descriptor);
    }
    QJsonObject manifest;
    manifest.insert(QStringLiteral("format"), QStringLiteral("files-settings-archive"));
    manifest.insert(QStringLiteral("version"), 1);
    manifest.insert(QStringLiteral("appVersion"), options.appVersion);
    manifest.insert(QStringLiteral("members"), descriptors);
    payload.append({manifestName, QJsonDocument(manifest).toJson(QJsonDocument::Compact)});

    QByteArray zip;
    if (!writeZip(payload, &zip, &result.error))
        return result;
    if (zip.size() > options.limits.maxArchiveBytes) {
        result.error = QStringLiteral("export archive exceeds compressed-size limit");
        return result;
    }
    result = readSettingsArchive(zip, options.limits);
    if (result.ok)
        result.zipBytes = zip;
    return result;
}

ImportPlan makeImportPlan(const ArchiveReadResult &archive)
{
    ImportPlan plan;
    if (!archive.ok) {
        plan.error = archive.error.isEmpty() ? QStringLiteral("archive was not validated") : archive.error;
        return plan;
    }
    QHash<QString, QByteArray> payload;
    for (const ArchiveMember &member : archive.members)
        payload.insert(member.name, member.bytes);
    if (payload.contains(QStringLiteral("user_settings.json"))) {
        if (!jsonObject(payload.value(QStringLiteral("user_settings.json")), &plan.userSettings,
                        &plan.error))
            return plan;
        plan.rawObjectDocuments.insert(QStringLiteral("user_settings.json"), plan.userSettings);
        plan.userSettings.remove(QStringLiteral("$schemaVersion"));
        const auto boolValue = [&plan](const QString &key, bool *value) {
            const JsonToken *token = plan.userSettings.find(key);
            if (!token)
                return false;
            bool ok = false;
            const bool parsed = token->toBool(&ok);
            if (!ok) {
                plan.diagnostics.append(QStringLiteral("%1 has the wrong legacy type and was retained dormant").arg(key));
                return false;
            }
            *value = parsed;
            return true;
        };
        const auto intValue = [&plan](const QString &key, qint64 *value) {
            const JsonToken *token = plan.userSettings.find(key);
            if (!token)
                return false;
            bool ok = false;
            const qint64 parsed = token->toInt(&ok);
            if (!ok) {
                plan.diagnostics.append(QStringLiteral("%1 has the wrong legacy type and was retained dormant").arg(key));
                return false;
            }
            *value = parsed;
            return true;
        };
        bool oneClick = false;
        if (boolValue(QStringLiteral("OpenItemsWithOneClick"), &oneClick)) {
            if (!plan.userSettings.contains(QStringLiteral("OpenFilesWithSingleClick")))
                plan.userSettings.set(QStringLiteral("OpenFilesWithSingleClick"),
                                      JsonToken::fromInt(oneClick ? 3 : 0));
            plan.userSettings.remove(QStringLiteral("OpenItemsWithOneClick"));
        }
        qint64 foldersMode = 0;
        if (intValue(QStringLiteral("OpenFoldersWithOneClick"), &foldersMode)) {
            qint64 foldersValue = 0;
            qint64 columnsValue = 0;
            bool recognized = true;
            if (foldersMode == 0) { foldersValue = 0; columnsValue = 3; }
            else if (foldersMode == 1) { foldersValue = 3; columnsValue = 3; }
            else if (foldersMode == 2) { foldersValue = 0; columnsValue = 0; }
            else recognized = false;
            if (recognized) {
                if (!plan.userSettings.contains(QStringLiteral("OpenFoldersWithSingleClick")))
                    plan.userSettings.set(QStringLiteral("OpenFoldersWithSingleClick"),
                                          JsonToken::fromInt(foldersValue));
                if (!plan.userSettings.contains(QStringLiteral("OpenFoldersInColumnsViewWithSingleClick")))
                    plan.userSettings.set(QStringLiteral("OpenFoldersInColumnsViewWithSingleClick"),
                                          JsonToken::fromInt(columnsValue));
                plan.userSettings.remove(QStringLiteral("OpenFoldersWithOneClick"));
            } else {
                plan.diagnostics.append(QStringLiteral("unsupported OpenFoldersWithOneClick value retained dormant"));
            }
        }
    }

    if (payload.contains(QStringLiteral("filetags.json"))) {
        FlatJsonObject definitions;
        if (!jsonObject(payload.value(QStringLiteral("filetags.json")), &definitions, &plan.error))
            return plan;
        plan.rawObjectDocuments.insert(QStringLiteral("filetags.json"), definitions);
        const JsonToken *records = definitions.find(QStringLiteral("FileTagList"));
        if (!records || records->kind != JsonKind::Array) {
            plan.error = QStringLiteral("filetags.json must contain a FileTagList array");
            return plan;
        }
        bool ok = false;
        plan.tagDefinitions = raw_json::arrayElements(*records, &ok);
        if (!ok) {
            plan.error = QStringLiteral("filetags.json FileTagList is malformed");
            return plan;
        }
        QSet<QString> uids;
        for (const JsonToken &definitionToken : plan.tagDefinitions) {
            if (definitionToken.kind != JsonKind::Object) {
                plan.error = QStringLiteral("FileTagList contains a non-object tag definition");
                return plan;
            }
            FlatJsonObject definition = raw_json::objectValue(definitionToken, &ok);
            if (!ok) {
                plan.error = QStringLiteral("FileTagList contains an invalid tag object");
                return plan;
            }
            for (const QString &key : {QStringLiteral("Uid"), QStringLiteral("TagName"),
                                       QStringLiteral("ColorString")}) {
                const JsonToken *field = definition.find(key);
                if (!field)
                    continue;
                bool stringOk = false;
                const QString value = field->toString(&stringOk);
                if (!stringOk) {
                    plan.error = QStringLiteral("FileTagList.%1 must be a string when present").arg(key);
                    return plan;
                }
                if (key == QStringLiteral("Uid") && !value.isEmpty()) {
                    if (uids.contains(value)) {
                        plan.error = QStringLiteral("FileTagList contains duplicate tag UIDs");
                        return plan;
                    }
                    uids.insert(value);
                }
            }
        }
    }
    if (payload.contains(QStringLiteral("filetags.db"))) {
        const QByteArray tagBytes = payload.value(QStringLiteral("filetags.db"));
        const auto token = QString::fromUtf8(tagBytes.constData(), tagBytes.size()).toUtf8() == tagBytes
            ? JsonToken::parse(tagBytes) : std::optional<JsonToken>();
        if (!token || token->kind != JsonKind::Array) {
            plan.error = QStringLiteral("filetags.db must be a UTF-8 JSON TaggedFile array, not SQLite");
            return plan;
        }
        bool ok = false;
        plan.taggedFileRows = raw_json::arrayElements(*token, &ok);
        if (!ok) {
            plan.error = QStringLiteral("filetags.db TaggedFile array is malformed");
            return plan;
        }
        plan.rawObjectDocuments.insert(QStringLiteral("filetags.db"), FlatJsonObject{});
        for (const JsonToken &row : plan.taggedFileRows) {
            if (row.kind != JsonKind::Object) {
                plan.error = QStringLiteral("filetags.db contains a non-object TaggedFile row");
                return plan;
            }
            FlatJsonObject fields;
            bool rowOk = false;
            fields = raw_json::objectValue(row, &rowOk);
            const JsonToken *pathToken = fields.find(QStringLiteral("FilePath"));
            const JsonToken *tagsToken = fields.find(QStringLiteral("Tags"));
            bool pathOk = false;
            const QString path = pathToken ? pathToken->toString(&pathOk) : QString();
            if (!pathOk) {
                plan.error = QStringLiteral("TaggedFile.FilePath must be a string");
                return plan;
            }
            if (!tagsToken || tagsToken->kind != JsonKind::Array) {
                plan.error = QStringLiteral("TaggedFile.Tags must be an array");
                return plan;
            }
            bool tagsOk = false;
            const QStringList tags = raw_json::stringArray(*tagsToken, &tagsOk);
            if (!tagsOk) {
                plan.error = QStringLiteral("TaggedFile.Tags must contain only string UIDs");
                return plan;
            }
            if (fields.contains(QStringLiteral("Frn")))
                plan.diagnostics.append(QStringLiteral("Windows FRN retained as dormant import metadata; never used as Linux identity"));
            const QString normalized = safeLinuxArchivePath(path);
            if (normalized.isEmpty()) {
                plan.diagnostics.append(QStringLiteral("unresolved Windows/non-absolute path retained dormant in tagged-file row"));
                continue;
            }

            fields.remove(QStringLiteral("FilePath"));
            fields.remove(QStringLiteral("Frn"));
            fields.remove(QStringLiteral("Tags"));
            fields.set(QStringLiteral("path"), JsonToken::fromString(normalized));
            fields.set(QStringLiteral("tagUids"), raw_json::makeStringArrayToken(tags));
            plan.importableTagAssociations.append(raw_json::makeObjectToken(fields));
        }
    }
    if (payload.contains(QStringLiteral("user_settings.db"))) {
        const QByteArray layoutBytes = payload.value(QStringLiteral("user_settings.db"));
        const auto token = QString::fromUtf8(layoutBytes.constData(), layoutBytes.size()).toUtf8() == layoutBytes
            ? JsonToken::parse(layoutBytes) : std::optional<JsonToken>();
        if (!token || token->kind != JsonKind::Array) {
            plan.error = QStringLiteral("user_settings.db must be a UTF-8 JSON layout array, not SQLite");
            return plan;
        }
        bool ok = false;
        plan.layoutRows = raw_json::arrayElements(*token, &ok);
        if (!ok) {
            plan.error = QStringLiteral("user_settings.db layout array is malformed");
            return plan;
        }
        plan.rawObjectDocuments.insert(QStringLiteral("user_settings.db"), FlatJsonObject{});
        for (const JsonToken &row : plan.layoutRows) {
            if (row.kind != JsonKind::Object) {
                plan.error = QStringLiteral("user_settings.db contains a non-object layout record");
                return plan;
            }
            FlatJsonObject fields = raw_json::objectValue(row, &ok);
            const JsonToken *pathToken = fields.find(QStringLiteral("FilePath"));
            const JsonToken *preferencesToken = fields.find(QStringLiteral("LayoutPreferencesManager"));
            bool pathOk = false;
            const QString path = pathToken ? pathToken->toString(&pathOk) : QString();
            if (!pathOk || safeLinuxArchivePath(path).isEmpty() || !preferencesToken
                || preferencesToken->kind != JsonKind::Object) {
                plan.diagnostics.append(QStringLiteral("layout record retained dormant; Windows path/FRN or missing preference object has no safe Linux mapping"));
                continue;
            }
            bool preferencesOk = false;
            LayoutPreferencesItem preferences = LayoutPreferencesItem::fromJson(
                *preferencesToken, LayoutPreferencesDefaults{}, &preferencesOk);
            if (!preferencesOk) {
                plan.error = QStringLiteral("layout record preference payload is malformed");
                return plan;
            }
            const QString normalized = normalizedAbsolutePath(path);
            if (normalized.isEmpty()) {
                plan.diagnostics.append(QStringLiteral("invalid layout path retained dormant"));
                continue;
            }
            // Keep unknown record fields and raw enum/value tokens, but never
            // import a Windows FRN as a Linux device/inode identity.
            const JsonToken *frnToken = fields.find(QStringLiteral("Frn"));
            const std::optional<JsonToken> dormantFrn = frnToken
                ? std::optional<JsonToken>(*frnToken) : std::nullopt;
            fields.remove(QStringLiteral("FilePath"));
            fields.remove(QStringLiteral("Frn"));
            fields.remove(QStringLiteral("LayoutPreferencesManager"));
            if (dormantFrn)
                fields.set(QStringLiteral("legacyWindowsFrn"), *dormantFrn);
            fields.set(QStringLiteral("lastKnownPath"), JsonToken::fromString(normalized));
            fields.set(QStringLiteral("preferences"), preferences.toJson());
            plan.importableLayoutEntries.append(raw_json::makeObjectToken(fields));
            if (fields.contains(QStringLiteral("Frn")))
                plan.diagnostics.append(QStringLiteral("Windows FRN retained dormant and not used as Linux identity"));
        }
    }
    if (payload.contains(QStringLiteral("pinned_folders.json"))) {
        const auto token = JsonToken::parse(payload.value(QStringLiteral("pinned_folders.json")));
        if (!token || token->kind != JsonKind::Object) {
            plan.error = QStringLiteral("pinned_folders.json must be a JSON object");
            return plan;
        }
        plan.pinnedFolders = *token;
        FlatJsonObject pinned;
        if (!jsonObject(payload.value(QStringLiteral("pinned_folders.json")), &pinned, &plan.error))
            return plan;
        if (const JsonToken *entries = pinned.find(QStringLiteral("entries"))) {
            bool entriesOk = false;
            const QVector<JsonToken> rows = raw_json::arrayElements(*entries, &entriesOk);
            if (!entriesOk) {
                plan.error = QStringLiteral("pinned_folders entries must be an array");
                return plan;
            }
            for (const JsonToken &row : rows) {
                QString path;
                if (row.kind == JsonKind::String) {
                    bool pathOk = false;
                    path = row.toString(&pathOk);
                    if (!pathOk) {
                        plan.error = QStringLiteral("pinned_folders contains an invalid path string");
                        return plan;
                    }
                } else if (row.kind == JsonKind::Object) {
                    const FlatJsonObject record = raw_json::objectValue(row, &entriesOk);
                    const JsonToken *pathToken = record.find(QStringLiteral("path"));
                    bool pathOk = false;
                    path = pathToken ? pathToken->toString(&pathOk) : QString();
                    if (!pathOk) {
                        plan.error = QStringLiteral("pinned_folders object entry requires a string path");
                        return plan;
                    }
                } else {
                    plan.error = QStringLiteral("pinned_folders entries must be strings or objects");
                    return plan;
                }
                if (safeLinuxArchivePath(path).isEmpty()) {
                    plan.error = QStringLiteral("pinned_folders paths must be absolute Linux paths");
                    return plan;
                }
            }
        }
        plan.rawObjectDocuments.insert(QStringLiteral("pinned_folders.json"), pinned);
    }
    for (const ArchiveMember &member : archive.members) {
        if (member.name.startsWith(QStringLiteral("themes/")))
            plan.themeAssets.append(member);
    }
    plan.ok = true;
    return plan;
}

} // namespace files::settings
