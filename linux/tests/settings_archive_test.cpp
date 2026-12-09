// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/settings_archive.h"
#include "settings/settings_archive_import.h"
#include "settings/raw_json_values.h"
#include "settings/settings_roots.h"
#include "settings/settings_store.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <archive.h>
#include <archive_entry.h>

#include <QHash>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <cstdlib>
#include <iostream>
#include <sys/stat.h>

using namespace files::settings;

namespace {

int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << __func__ << ":" << __LINE__ << ": CHECK failed: " #condition "\n"; \
    ++failures; return; } } while (false)

struct ZipItem {
    QByteArray name;
    QByteArray data;
    mode_t type = AE_IFREG;
    mode_t permissions = 0600;
};

QByteArray makeZip(const QVector<ZipItem> &items)
{
    archive *writer = archive_write_new();
    if (!writer)
        return {};
    archive_write_set_format_zip(writer);
    archive_write_zip_set_compression_deflate(writer);
    QByteArray buffer(2 * 1024 * 1024, '\0');
    size_t used = 0;
    if (archive_write_open_memory(writer, buffer.data(), static_cast<size_t>(buffer.size()), &used)
        != ARCHIVE_OK) {
        archive_write_free(writer);
        return {};
    }
    for (const ZipItem &item : items) {
        archive_entry *entry = archive_entry_new();
        archive_entry_set_pathname(entry, item.name.constData());
        archive_entry_set_filetype(entry, item.type);
        archive_entry_set_perm(entry, item.permissions);
        archive_entry_set_size(entry, item.data.size());
        if (archive_write_header(writer, entry) != ARCHIVE_OK) {
            archive_entry_free(entry);
            archive_write_free(writer);
            return {};
        }
        if (!item.data.isEmpty()
            && archive_write_data(writer, item.data.constData(), static_cast<size_t>(item.data.size()))
                != item.data.size()) {
            archive_entry_free(entry);
            archive_write_free(writer);
            return {};
        }
        archive_entry_free(entry);
    }
    if (archive_write_close(writer) != ARCHIVE_OK) {
        archive_write_free(writer);
        return {};
    }
    archive_write_free(writer);
    return buffer.left(static_cast<int>(used));
}

QByteArray manifestFor(const QString &name, const QByteArray &data,
                       qint64 declaredLength = -1, const QString &hash = QString())
{
    QJsonObject descriptor;
    descriptor.insert(QStringLiteral("name"), name);
    descriptor.insert(QStringLiteral("length"), declaredLength < 0 ? data.size() : declaredLength);
    descriptor.insert(QStringLiteral("sha256"), hash.isEmpty()
        ? QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex())
        : hash);
    QJsonArray members;
    members.append(descriptor);
    QJsonObject manifest;
    manifest.insert(QStringLiteral("format"), QStringLiteral("files-settings-archive"));
    manifest.insert(QStringLiteral("version"), 1);
    manifest.insert(QStringLiteral("appVersion"), QStringLiteral("fixture"));
    manifest.insert(QStringLiteral("members"), members);
    return QJsonDocument(manifest).toJson(QJsonDocument::Compact);
}

ArchiveReadResult legacyArchive(const QVector<ZipItem> &items)
{
    return readSettingsArchive(makeZip(items));
}

void testLegacyWindowsImportAndOneClickMapping()
{
    const QByteArray json = R"({"OpenItemsWithOneClick":true,"OpenFoldersWithOneClick":0,"future":9007199254740993,"PathHistoryList":["C:\\old"]})";
    const ArchiveReadResult archive = legacyArchive({{"user_settings.json", json}});
    CHECK(archive.ok);
    CHECK(archive.legacyWithoutManifest);
    const ImportPlan plan = makeImportPlan(archive);
    CHECK(plan.ok);
    CHECK(!plan.userSettings.contains(QStringLiteral("OpenItemsWithOneClick")));
    CHECK(!plan.userSettings.contains(QStringLiteral("OpenFoldersWithOneClick")));
    bool ok = false;
    CHECK(plan.userSettings.find(QStringLiteral("OpenFilesWithSingleClick"))->toInt(&ok) == 3 && ok);
    CHECK(plan.userSettings.find(QStringLiteral("OpenFoldersWithSingleClick"))->toInt(&ok) == 0 && ok);
    CHECK(plan.userSettings.find(QStringLiteral("OpenFoldersInColumnsViewWithSingleClick"))->toInt(&ok) == 3 && ok);
    CHECK(plan.userSettings.find(QStringLiteral("future"))->raw == QByteArray("9007199254740993"));
    CHECK(plan.userSettings.find(QStringLiteral("PathHistoryList"))->raw == QByteArray("[\"C:\\\\old\"]"));
}

void testManifestAndAllJsonMembers()
{
    const QByteArray data = "{\"$schemaVersion\":1,\"FileTagList\":[{\"TagName\":\"Work\",\"Uid\":\"u\",\"extra\":1}]}";
    const QByteArray manifest = manifestFor(QStringLiteral("filetags.json"), data);
    const ArchiveReadResult archive = readSettingsArchive(makeZip({
        {"filetags.json", data}, {"manifest.json", manifest}}));
    CHECK(archive.ok && !archive.legacyWithoutManifest);
    const ImportPlan plan = makeImportPlan(archive);
    CHECK(plan.ok);
    CHECK(plan.tagDefinitions.size() == 1);
    bool definitionOk = false;
    const FlatJsonObject definition = raw_json::objectValue(plan.tagDefinitions.first(), &definitionOk);
    CHECK(definitionOk);
    CHECK(definition.find(QStringLiteral("extra"))->raw == QByteArray("1"));
}

void testLegacyDatabaseMembersAreJsonAndRetainUnknownData()
{
    const QByteArray tags = R"([{"Frn":42,"FilePath":"C:\\Users\\someone\\file.txt","Tags":["tag-u"],"future":true}])";
    const QByteArray layouts = R"([{"Path":"C:\\Users\\someone","LayoutMode":5,"ShellId":"opaque"}])";
    const ArchiveReadResult archive = legacyArchive({{"filetags.db", tags}, {"user_settings.db", layouts}});
    CHECK(archive.ok);
    const ImportPlan plan = makeImportPlan(archive);
    CHECK(plan.ok);
    CHECK(plan.taggedFileRows.size() == 1 && plan.layoutRows.size() == 1);
    CHECK(plan.diagnostics.size() >= 3); // unresolved Windows path, FRN, and layout path
    FlatJsonObject tag = raw_json::objectValue(plan.taggedFileRows.first(), nullptr);
    CHECK(tag.find(QStringLiteral("Frn"))->raw == QByteArray("42"));
    CHECK(tag.find(QStringLiteral("future"))->raw == QByteArray("true"));
}

void testRejectBadManifestIntegrity()
{
    const QByteArray payload = "{}";
    const QByteArray hashBad = manifestFor(QStringLiteral("user_settings.json"), payload, -1,
                                          QString(64, QLatin1Char('0')));
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", payload},
                                        {"manifest.json", hashBad}})).ok);
    const QByteArray lengthBad = manifestFor(QStringLiteral("user_settings.json"), payload, 9);
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", payload},
                                        {"manifest.json", lengthBad}})).ok);
    const QByteArray versionBad = QByteArray("{\"format\":\"files-settings-archive\",\"version\":99,\"appVersion\":\"x\",\"members\":[]}");
    CHECK(!readSettingsArchive(makeZip({{"manifest.json", versionBad}})).ok);
}

void testRejectUnsafeNamesDuplicatesAndFeatureTypes()
{
    CHECK(!legacyArchive({{"../user_settings.json", "{}"}}).ok);
    CHECK(!legacyArchive({{"/user_settings.json", "{}"}}).ok);
    CHECK(!legacyArchive({{"C:/user_settings.json", "{}"}}).ok);
    CHECK(!legacyArchive({{"user_settings.json", "{}"}, {"user_settings.json", "{}"}}).ok);
    CHECK(!legacyArchive({{"payload.bin", "x"}}).ok);
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", "x", AE_IFLNK, 0777}})).ok);
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", "x", AE_IFREG, 0700}})).ok);
    CHECK(!readSettingsArchive(QByteArray("PK\003\004broken" )).ok);
}

void testLimitsAndPreMutationValidationBoundary()
{
    const QByteArray payload = "{}";
    ArchiveLimits limits;
    limits.maxArchiveBytes = 4;
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", payload}}), limits).ok);
    limits = {};
    limits.maxMemberBytes = 1;
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", payload}}), limits).ok);
    limits = {};
    limits.maxTotalMemberBytes = 1;
    CHECK(!readSettingsArchive(makeZip({{"user_settings.json", payload}}), limits).ok);

    // The parser and mapper are pure: even a valid first member followed by a
    // malformed supported JSON member cannot trigger a partial settings change.
    const ArchiveReadResult archive = legacyArchive({
        {"user_settings.json", "{\"keep\":1}"}, {"filetags.db", "not json"}});
    CHECK(archive.ok);
    const ImportPlan plan = makeImportPlan(archive);
    CHECK(!plan.ok);
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    CHECK(config.isValid() && data.isValid() && cache.isValid());
    const RootsResult roots = explicitRoots(config.path(), data.path(), cache.path());
    CHECK(roots.ok());
    const ArchiveImportResult imported = importSettingsArchive(roots.roots, archive);
    CHECK(!imported.ok);
    CHECK(!QFileInfo::exists(config.path() + QStringLiteral("/files/user_settings.json")));
}

void testExportManifestExclusionsAndOptInAssets()
{
    ArchiveExportOptions options;
    options.appVersion = QStringLiteral("1.2.3");
    options.includePinnedFolders = true;
    options.pinnedFoldersJson = "{\"entries\":[]}";
    options.selectedThemeAssets.append({QStringLiteral("themes/dark/background.png"), "PNG fixture"});
    const QVector<ArchiveMember> members = {
        {QStringLiteral("user_settings.json"),
         R"({"Keep":1,"LastSessionTabList":[1],"LastSessionSelectedTabIndex":2,"LastCrashedTabList":[],"PathHistoryList":[],"PreviousSearchQueriesList":[],"PreviousArchiveExtractionLocations":[],"UserId":"u"})"},
        {QStringLiteral("filetags.json"), R"({"FileTagList":[]})"}
    };
    const ArchiveReadResult exported = writeSettingsArchive(members, options);
    CHECK(exported.ok && !exported.zipBytes.isEmpty());
    const ArchiveReadResult readBack = readSettingsArchive(exported.zipBytes);
    CHECK(readBack.ok && !readBack.legacyWithoutManifest);
    QHash<QString, QByteArray> byName;
    for (const ArchiveMember &member : readBack.members)
        byName.insert(member.name, member.bytes);
    CHECK(byName.contains(QStringLiteral("pinned_folders.json")));
    CHECK(byName.contains(QStringLiteral("themes/dark/background.png")));
    FlatJsonObject settings = FlatJsonObject::parse(byName.value(QStringLiteral("user_settings.json")), nullptr);
    CHECK(settings.contains(QStringLiteral("Keep")) && settings.contains(QStringLiteral("UserId")));
    CHECK(!settings.contains(QStringLiteral("LastSessionTabList")));
    CHECK(!settings.contains(QStringLiteral("LastSessionSelectedTabIndex")));
    CHECK(!settings.contains(QStringLiteral("LastCrashedTabList")));
    CHECK(!settings.contains(QStringLiteral("PathHistoryList")));
    CHECK(!settings.contains(QStringLiteral("PreviousSearchQueriesList")));
    CHECK(!settings.contains(QStringLiteral("PreviousArchiveExtractionLocations")));

    options.selectedThemeAssets.clear();
    options.includePinnedFolders = false;
    const ArchiveReadResult withoutOptional = writeSettingsArchive(members, options);
    CHECK(withoutOptional.ok);
    const ArchiveReadResult minimal = readSettingsArchive(withoutOptional.zipBytes);
    CHECK(minimal.ok);
    for (const ArchiveMember &member : minimal.members)
        CHECK(member.name != QStringLiteral("pinned_folders.json")
              && !member.name.startsWith(QStringLiteral("themes/")));
    options.selectedThemeAssets.append({QStringLiteral("../escape.png"), "x"});
    CHECK(!writeSettingsArchive(members, options).ok);
}

void testInterruptedImportRollsForwardAndRetainsBackup()
{
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    CHECK(config.isValid() && data.isValid() && cache.isValid());
    const RootsResult rootsResult = explicitRoots(config.path(), data.path(), cache.path());
    CHECK(rootsResult.ok());
    const SettingsRoots roots = rootsResult.roots;

    SettingsStore original(roots, QStringLiteral("user_settings.json"));
    CHECK(!original.load().isError());
    CHECK(original.setString(QStringLiteral("Keep"), QStringLiteral("pre-import")));
    CHECK(original.flush().ok);
    QFile originalFile(original.path());
    CHECK(originalFile.open(QIODevice::ReadOnly));
    const QByteArray originalBytes = originalFile.readAll();
    originalFile.close();

    ArchiveExportOptions exportOptions;
    exportOptions.appVersion = QStringLiteral("fixture");
    const ArchiveReadResult exported = writeSettingsArchive({
        {QStringLiteral("user_settings.json"), "{\"incoming\":true}"},
        {QStringLiteral("filetags.json"), "{\"FileTagList\":[{\"Uid\":\"tag-1\",\"TagName\":\"Work\",\"ColorString\":\"#123456\",\"future\":7}]}"},
        {QStringLiteral("filetags.db"), "[{\"Frn\":77,\"FilePath\":\"/fixture/file.txt\",\"Tags\":[\"tag-1\"],\"unknown\":true}]"},
        {QStringLiteral("user_settings.db"), "[{\"Frn\":88,\"FilePath\":\"/fixture/folder\",\"LayoutPreferencesManager\":{\"LayoutMode\":4,\"futureEnum\":99}}]"}
    }, exportOptions);
    CHECK(exported.ok);

    ArchiveImportOptions interruptedOptions;
    interruptedOptions.interrupt = [](ArchiveImportStage stage, int completed) {
        return stage == ArchiveImportStage::AfterStoreWrite && completed == 1;
    };
    const ArchiveImportResult interrupted = importSettingsArchive(roots, exported, interruptedOptions);
    CHECK(!interrupted.ok && interrupted.recoveryRequired);
    CHECK(!interrupted.transactionId.isEmpty());
    CHECK(interrupted.committedStores == QStringList{QStringLiteral("user_settings.json")});
    CHECK(interrupted.backupPaths.size() == 4);

    SettingsStore afterFirst(roots, QStringLiteral("user_settings.json"));
    CHECK(!afterFirst.load().isError());
    CHECK(afterFirst.getBool(QStringLiteral("incoming"), false).value);
    SettingsStore definitionsBefore(roots, QStringLiteral("filetags.json"));
    CHECK(definitionsBefore.load().kind == SettingsErrorKind::None);
    CHECK(definitionsBefore.loadState() == LoadState::Missing);

    const QVector<ArchiveImportResult> recovered = recoverSettingsArchiveTransactions(roots);
    CHECK(recovered.size() == 1 && recovered.first().ok);
    SettingsStore definitions(roots, QStringLiteral("filetags.json"));
    CHECK(!definitions.load().isError());
    const std::optional<JsonToken> definitionsToken = definitions.rawValue(QStringLiteral("FileTagList"));
    CHECK(definitionsToken.has_value());
    bool arrayOk = false;
    const QVector<JsonToken> rows = raw_json::arrayElements(*definitionsToken, &arrayOk);
    CHECK(arrayOk && rows.size() == 1);
    bool rowOk = false;
    const FlatJsonObject row = raw_json::objectValue(rows.first(), &rowOk);
    CHECK(rowOk && row.find(QStringLiteral("future"))->raw == QByteArray("7"));

    SettingsStore layoutStore(roots, QStringLiteral("layout_preferences.json"));
    CHECK(!layoutStore.load().isError());
    const std::optional<JsonToken> layoutToken = layoutStore.rawValue(QStringLiteral("entries"));
    CHECK(layoutToken.has_value());
    bool ok = false;
    const QVector<JsonToken> layoutEntries = raw_json::arrayElements(*layoutToken, &arrayOk);
    CHECK(arrayOk && layoutEntries.size() == 1);
    const FlatJsonObject layoutEntry = raw_json::objectValue(layoutEntries.first(), &rowOk);
    CHECK(rowOk && layoutEntry.find(QStringLiteral("lastKnownPath"))->toString(&ok) == QStringLiteral("/fixture/folder") && ok);
    const FlatJsonObject layoutPreferences = raw_json::objectValue(*layoutEntry.find(QStringLiteral("preferences")), &rowOk);
    CHECK(rowOk && layoutPreferences.find(QStringLiteral("futureEnum"))->raw == QByteArray("99"));
    CHECK(layoutEntry.find(QStringLiteral("legacyWindowsFrn"))->raw == QByteArray("88"));

    SettingsStore associations(roots, QStringLiteral("file_tags.json"), SettingsStoreArea::Data);
    CHECK(!associations.load().isError());
    const std::optional<JsonToken> associationToken = associations.rawValue(QStringLiteral("entries"));
    CHECK(associationToken.has_value());
    const QVector<JsonToken> associationEntries = raw_json::arrayElements(*associationToken, &arrayOk);
    CHECK(arrayOk && associationEntries.size() == 1);
    const FlatJsonObject association = raw_json::objectValue(associationEntries.first(), &rowOk);
    CHECK(rowOk && association.find(QStringLiteral("path"))->toString(&ok) == QStringLiteral("/fixture/file.txt") && ok);
    CHECK(association.find(QStringLiteral("tagUids"))->raw == QByteArray("[\"tag-1\"]"));

    QString backupPath;
    for (const QString &path : interrupted.backupPaths) {
        if (path.endsWith(QStringLiteral("user_settings.json.bak")))
            backupPath = path;
    }
    CHECK(!backupPath.isEmpty());
    QFile backup(backupPath);
    CHECK(backup.open(QIODevice::ReadOnly));
    CHECK(backup.readAll() == originalBytes);
    CHECK(recoverSettingsArchiveTransactions(roots).isEmpty());

    // Inject interruption after every subsequent committed-store boundary as
    // well; the same journal must deterministically complete each suffix.
    for (int boundary = 2; boundary <= 4; ++boundary) {
        QTemporaryDir boundaryConfig;
        QTemporaryDir boundaryData;
        QTemporaryDir boundaryCache;
        CHECK(boundaryConfig.isValid() && boundaryData.isValid() && boundaryCache.isValid());
        const RootsResult boundaryRoots = explicitRoots(boundaryConfig.path(),
                                                        boundaryData.path(), boundaryCache.path());
        CHECK(boundaryRoots.ok());
        ArchiveImportOptions boundaryOptions;
        boundaryOptions.interrupt = [boundary](ArchiveImportStage stage, int completed) {
            return stage == ArchiveImportStage::AfterStoreWrite && completed == boundary;
        };
        const ArchiveImportResult stopped = importSettingsArchive(boundaryRoots.roots,
                                                                  exported, boundaryOptions);
        CHECK(!stopped.ok && stopped.recoveryRequired);
        CHECK(stopped.committedStores.size() == boundary);
        const QVector<ArchiveImportResult> finish = recoverSettingsArchiveTransactions(boundaryRoots.roots);
        CHECK(finish.size() == 1 && finish.first().ok);
    }
}

void testDurableJournalRecoversBeforeFirstStoreWrite()
{
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    CHECK(config.isValid() && data.isValid() && cache.isValid());
    const RootsResult roots = explicitRoots(config.path(), data.path(), cache.path());
    CHECK(roots.ok());
    ArchiveExportOptions exportOptions;
    exportOptions.appVersion = QStringLiteral("fixture");
    const ArchiveReadResult archive = writeSettingsArchive({
        {QStringLiteral("user_settings.json"), "{\"recover\":true}"}
    }, exportOptions);
    CHECK(archive.ok);
    ArchiveImportOptions interruptedOptions;
    interruptedOptions.interrupt = [](ArchiveImportStage stage, int) {
        return stage == ArchiveImportStage::AfterJournal;
    };
    const ArchiveImportResult result = importSettingsArchive(roots.roots, archive, interruptedOptions);
    CHECK(!result.ok && result.recoveryRequired);
    SettingsStore before(roots.roots, QStringLiteral("user_settings.json"));
    CHECK(before.loadState() == LoadState::NotLoaded);
    CHECK(before.loadState() == LoadState::NotLoaded);
    CHECK(before.load().kind == SettingsErrorKind::None);
    CHECK(before.loadState() == LoadState::Missing);
    const QVector<ArchiveImportResult> recovered = recoverSettingsArchiveTransactions(roots.roots);
    CHECK(recovered.size() == 1 && recovered.first().ok);
    SettingsStore after(roots.roots, QStringLiteral("user_settings.json"));
    CHECK(!after.load().isError());
    CHECK(after.getBool(QStringLiteral("recover"), false).value);
}

void testMissingPreImportBackupBlocksRecovery()
{
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    CHECK(config.isValid() && data.isValid() && cache.isValid());
    const RootsResult roots = explicitRoots(config.path(), data.path(), cache.path());
    CHECK(roots.ok());
    ArchiveExportOptions exportOptions;
    exportOptions.appVersion = QStringLiteral("fixture");
    const ArchiveReadResult archive = writeSettingsArchive({
        {QStringLiteral("user_settings.json"), "{\"unsafeToApply\":true}"}
    }, exportOptions);
    CHECK(archive.ok);
    ArchiveImportOptions interruptedOptions;
    interruptedOptions.interrupt = [](ArchiveImportStage stage, int) {
        return stage == ArchiveImportStage::AfterJournal;
    };
    const ArchiveImportResult interrupted = importSettingsArchive(roots.roots, archive, interruptedOptions);
    CHECK(interrupted.recoveryRequired && interrupted.backupPaths.size() == 1);
    CHECK(QFile::remove(interrupted.backupPaths.first()));
    const QVector<ArchiveImportResult> recovered = recoverSettingsArchiveTransactions(roots.roots);
    CHECK(recovered.size() == 1 && !recovered.first().ok);
    SettingsStore untouched(roots.roots, QStringLiteral("user_settings.json"));
    CHECK(untouched.load().kind == SettingsErrorKind::None);
    CHECK(untouched.loadState() == LoadState::Missing);
}

void testInterruptedBeforeJournalDoesNotMutateStores()
{
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    CHECK(config.isValid() && data.isValid() && cache.isValid());
    const RootsResult rootsResult = explicitRoots(config.path(), data.path(), cache.path());
    CHECK(rootsResult.ok());
    ArchiveExportOptions exportOptions;
    exportOptions.appVersion = QStringLiteral("fixture");
    const ArchiveReadResult exported = writeSettingsArchive({
        {QStringLiteral("user_settings.json"), "{\"only\":1}"}
    }, exportOptions);
    CHECK(exported.ok);
    ArchiveImportOptions interruptedOptions;
    interruptedOptions.interrupt = [](ArchiveImportStage stage, int) {
        return stage == ArchiveImportStage::AfterBackups;
    };
    const ArchiveImportResult result = importSettingsArchive(rootsResult.roots, exported, interruptedOptions);
    CHECK(!result.ok && !result.recoveryRequired);
    SettingsStore untouched(rootsResult.roots, QStringLiteral("user_settings.json"));
    CHECK(untouched.loadState() == LoadState::NotLoaded);
    CHECK(untouched.loadState() == LoadState::NotLoaded);
    CHECK(untouched.load().kind == SettingsErrorKind::None);
    CHECK(untouched.loadState() == LoadState::Missing);
    CHECK(recoverSettingsArchiveTransactions(rootsResult.roots).isEmpty());
}

void testInvalidMemberJsonAndDormantEnum()
{
    const ArchiveReadResult badJson = legacyArchive({{"filetags.json", "{"}});
    CHECK(badJson.ok);
    CHECK(!makeImportPlan(badJson).ok);
    const ArchiveReadResult unknownMode = legacyArchive({
        {"user_settings.json", "{\"OpenFoldersWithOneClick\":9}"}});
    const ImportPlan plan = makeImportPlan(unknownMode);
    CHECK(plan.ok);
    CHECK(plan.userSettings.contains(QStringLiteral("OpenFoldersWithOneClick")));
    CHECK(!plan.diagnostics.isEmpty());
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testLegacyWindowsImportAndOneClickMapping();
    testManifestAndAllJsonMembers();
    testLegacyDatabaseMembersAreJsonAndRetainUnknownData();
    testRejectBadManifestIntegrity();
    testRejectUnsafeNamesDuplicatesAndFeatureTypes();
    testLimitsAndPreMutationValidationBoundary();
    testExportManifestExclusionsAndOptInAssets();
    testInterruptedImportRollsForwardAndRetainsBackup();
    testDurableJournalRecoversBeforeFirstStoreWrite();
    testMissingPreImportBackupBlocksRecovery();
    testInterruptedBeforeJournalDoesNotMutateStores();
    testInvalidMemberJsonAndDormantEnum();
    if (failures != 0)
        return EXIT_FAILURE;
    std::cout << "settings-archive: 12 groups passed\n";
    return EXIT_SUCCESS;
}
