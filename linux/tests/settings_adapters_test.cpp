// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 5, slice 3 adapter tests. All persistence roots and filesystem entries
// are disposable QTemporaryDir fixtures; the only xattr results are supplied by
// deterministic hooks. No real home, XDG directory, mount, or Trash is touched.

#include "../src/core/fs_entry_model.h"
#include "../src/core/name_order_proxy_model.h"
#include "fake_entry_model.h"
#include "settings/preference_adapters.h"
#include "settings/raw_json_values.h"

#include <QAbstractTableModel>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include <cerrno>
#include <map>
#include <sys/stat.h>
#include <unistd.h>

using namespace files::settings;

namespace {

int g_failures = 0;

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

void checkEqual(qint64 actual, qint64 expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void checkEqualString(const QString &actual, const QString &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void checkEqualStrings(const QStringList &actual, const QStringList &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected.join(QStringLiteral(", "))
              << "\n  actual:   " << actual.join(QStringLiteral(", ")) << '\n';
    }
}

QByteArray readBytes(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool existsNoFollow(const QString &path)
{
    struct stat status {};
    return ::lstat(QFile::encodeName(path).constData(), &status) == 0;
}

JsonToken parseToken(const QByteArray &raw)
{
    const std::optional<JsonToken> token = JsonToken::parse(raw);
    if (!token) {
        check(false, QStringLiteral("test fixture JSON is valid: ") + QString::fromUtf8(raw));
        return JsonToken::null();
    }
    return *token;
}

struct Fixture {
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    SettingsRoots roots;

    Fixture()
    {
        const RootsResult result = explicitRoots(config.path(), data.path(), cache.path());
        check(result.ok(), QStringLiteral("temporary XDG roots resolve"));
        roots = result.roots;
    }
};

void seedGlobalSettings(SettingsStore &store)
{
    store.load();
    store.setInt(QStringLiteral("DefaultLayoutMode"), 5);
    store.setInt(QStringLiteral("DefaultSortOption"), 3);
    store.setString(QStringLiteral("DefaultSortColumnId"), QStringLiteral("portable.size"));
    store.setInt(QStringLiteral("DefaultDirectorySortDirection"), 1);
    store.setBool(QStringLiteral("DefaultSortDirectoriesAlongsideFiles"), true);
    store.setBool(QStringLiteral("DefaultSortFilesFirst"), true);
    store.setInt(QStringLiteral("DefaultGroupOption"), 2);
    store.setString(QStringLiteral("DefaultGroupColumnId"), QStringLiteral("portable.modified"));
    store.setInt(QStringLiteral("DefaultDirectoryGroupDirection"), 1);
    store.setInt(QStringLiteral("DefaultGroupByDateUnit"), 2);
    store.setBool(QStringLiteral("ShowDotFiles"), true);
    store.setBool(QStringLiteral("ShowHiddenItems"), false);
    store.setDouble(QStringLiteral("NameColumnWidth"), 300.5);
    store.setBool(QStringLiteral("ShowDateCreatedColumn"), true);
    store.setDouble(QStringLiteral("DateCreatedColumnWidth"), 123.25);
    store.setRaw(QStringLiteral("ColumnOrder"), raw_json::makeStringArrayToken({
        QStringLiteral("System.ItemNameDisplay"), QStringLiteral("System.Size") }));
    const FlushResult result = store.flush();
    check(result.ok, QStringLiteral("global layout defaults fixture writes"));
}

void testLayoutPathIdentityDefaultsAndMigration()
{
    Fixture fixture;
    SettingsStore global(fixture.roots, QStringLiteral("user_settings.json"));
    seedGlobalSettings(global);

    const QString oldPath = fixture.config.path() + QStringLiteral("/folder-original");
    const QString renamedPath = fixture.config.path() + QStringLiteral("/folder-renamed");
    check(QDir().mkpath(oldPath), QStringLiteral("original folder identity fixture creates"));
    const FolderIdentity identity = directoryIdentityNoFollow(oldPath);
    check(identity.valid, QStringLiteral("original folder identity is observed without following symlinks"));

    SettingsStore seed(fixture.roots, QStringLiteral("layout_preferences.json"));
    seed.load();
    FlatJsonError preferencesError;
    const FlatJsonObject preferenceFields = FlatJsonObject::parse(R"JSON({
      "DirectorySortOption":3,"FuturePreference":{"rawNumber":1.00e+2},
      "ColumnsViewModel":{"ColumnOrder":["System.Size","System.ItemNameDisplay"],
        "DateModifiedColumn":{"UserLengthPixels":221.5,"UserCollapsed":true},
        "FutureColumnState":{"rawNumber":-0.0}}
    })JSON", &preferencesError);
    check(!preferencesError.isError(), QStringLiteral("layout preference fixture parses"));
    FlatJsonObject identityRecord;
    identityRecord.set(QStringLiteral("lastKnownPath"), JsonToken::fromString(oldPath));
    identityRecord.set(QStringLiteral("device"), JsonToken::fromUInt(identity.device));
    identityRecord.set(QStringLiteral("inode"), JsonToken::fromUInt(identity.inode));
    identityRecord.set(QStringLiteral("preferences"), raw_json::makeObjectToken(preferenceFields));
    identityRecord.set(QStringLiteral("futureEntry"), parseToken(R"JSON({"rawNumber":8.2500})JSON"));
    seed.setRaw(QStringLiteral("entries"), raw_json::makeArrayToken({ raw_json::makeObjectToken(identityRecord) }));
    seed.setRaw(QStringLiteral("futureRoot"), parseToken(R"JSON({"rawNumber":3.1400})JSON"));
    check(seed.flush().ok, QStringLiteral("layout fixture writes through SettingsStore"));
    check(QDir().rename(oldPath, renamedPath), QStringLiteral("folder identity fixture is renamed"));
    const FolderIdentity renamedIdentity = directoryIdentityNoFollow(renamedPath);
    check(renamedIdentity.valid && renamedIdentity.device == identity.device
              && renamedIdentity.inode == identity.inode,
          QStringLiteral("same-filesystem folder rename retains its verified identity"));

    LayoutPreferencesStore layouts(fixture.roots, global);
    const LayoutPreferencesDefaults defaults = layoutDefaultsFromSettings(global);
    LayoutPreferencesItem globalDefault(defaults);
    checkEqual(globalDefault.layoutMode(), 0, QStringLiteral("Adaptive global layout seeds DetailsView"));
    check(!globalDefault.isAdaptiveLayoutOverridden(), QStringLiteral("Adaptive default is not overridden"));
    checkEqual(globalDefault.directorySortOption(), 3, QStringLiteral("sort default reads global LayoutSettingsService key"));
    checkEqual(globalDefault.directorySortDirection(), 1, QStringLiteral("sort direction default is retained"));
    check(globalDefault.sortDirectoriesAlongsideFiles() && globalDefault.sortFilesFirst(),
          QStringLiteral("both grouping defaults read from the global store"));
    checkEqual(globalDefault.directoryGroupOption(), 2, QStringLiteral("group option default reads global key"));
    checkEqual(globalDefault.directoryGroupByDateUnit(), 2, QStringLiteral("date grouping unit default reads global key"));
    check(globalDefault.columns().contains(QStringLiteral("System.DateCreated|123.25|1")),
          QStringLiteral("per-folder column defaults include global visibility and width"));
    checkEqualStrings(globalDefault.columnOrder(),
                      { QStringLiteral("System.ItemNameDisplay"), QStringLiteral("System.Size") },
                      QStringLiteral("global column order seeds per-folder defaults"));

    const LayoutLookupResult renamedLookup = layouts.preferencesForPath(renamedPath, identity);
    check(renamedLookup.found && renamedLookup.matchedByIdentity,
          QStringLiteral("folder identity fallback finds a record after rename"));
    checkEqualString(renamedLookup.lastKnownPath, oldPath,
                     QStringLiteral("identity fallback reports last known path"));
    checkEqual(renamedLookup.preferences.directorySortOption(), 3,
               QStringLiteral("per-folder value overrides the global default"));
    check(renamedLookup.preferences.columns().contains(QStringLiteral("System.DateModified|221.5|0")),
          QStringLiteral("legacy per-column object maps to the serialized Columns array"));
    checkEqualStrings(renamedLookup.preferences.columnOrder(),
                      { QStringLiteral("System.Size"), QStringLiteral("System.ItemNameDisplay") },
                      QStringLiteral("legacy column order is retained"));

    const PreferenceWriteResult saved = layouts.save(renamedPath, identity, renamedLookup.preferences);
    check(saved.ok, QStringLiteral("saving a renamed folder preference succeeds"));
    const QByteArray after = readBytes(layouts.path());
    check(after.contains(QByteArrayLiteral("\"lastKnownPath\": \"") + QFile::encodeName(renamedPath)),
          QStringLiteral("identity match refreshes the last known path on explicit save"));
    const bool rawLayoutPreserved = after.contains("1.00e+2")
        && after.contains("8.2500")
        && after.contains("3.1400")
        && after.contains("-0.0");
    check(rawLayoutPreserved,
          QStringLiteral("unknown preference, entry, nested-column, and root values keep raw number lexemes"));
    check(after.contains("\"Columns\"") && !after.contains("\"DateModifiedColumn\""),
          QStringLiteral("legacy per-column fields migrate to Columns only on explicit save"));

    const LayoutLookupResult pathLookup = layouts.preferencesForPath(renamedPath, identity);
    check(pathLookup.found && !pathLookup.matchedByIdentity,
          QStringLiteral("updated path takes priority on subsequent lookup"));

    const QString unrelatedPath = fixture.config.path() + QStringLiteral("/unrelated-folder");
    check(QDir().mkpath(unrelatedPath), QStringLiteral("unrelated folder identity fixture creates"));
    const FolderIdentity unrelatedIdentity = directoryIdentityNoFollow(unrelatedPath);
    check(unrelatedIdentity.valid && (unrelatedIdentity.device != identity.device
                                      || unrelatedIdentity.inode != identity.inode),
          QStringLiteral("unrelated folder has a distinct current identity"));
    const LayoutLookupResult staleHintLookup = layouts.preferencesForPath(unrelatedPath, identity);
    check(!staleHintLookup.found,
          QStringLiteral("stale caller identity is verified against the current path before fallback lookup"));

    const SortOptionsSnapshot folderOptions = resolveSortOptions(global, &pathLookup.preferences);
    check(folderOptions.sortOption == SortOption::Size && folderOptions.direction == SortDirection::Descending,
          QStringLiteral("SortOptions snapshot resolves per-folder/global order values"));
    check(folderOptions.sortDirectoriesAlongsideFiles && folderOptions.sortFilesFirst,
          QStringLiteral("SortOptions snapshot carries grouping toggles"));
    check(folderOptions.hiddenItems.showDotFiles && !folderOptions.hiddenItems.showHiddenItems,
          QStringLiteral("SortOptions snapshot keeps dotfile and explicit-hidden settings separate"));

    LayoutPreferencesItem differingFolderPreference = pathLookup.preferences;
    differingFolderPreference.setDirectorySortOption(1);
    check(layouts.save(renamedPath, identity, differingFolderPreference).ok,
          QStringLiteral("per-folder override saves while cross-directory sync is disabled"));
    global.setBool(QStringLiteral("SyncFolderPreferencesAcrossDirectories"), true);
    check(global.flush().ok, QStringLiteral("global sync preference fixture writes"));
    LayoutPreferencesStore synchronizedLayouts(fixture.roots, global);
    const LayoutLookupResult synchronizedLookup = synchronizedLayouts.preferencesForPath(renamedPath, identity);
    check(!synchronizedLookup.found && synchronizedLookup.preferences.directorySortOption() == 3,
          QStringLiteral("SyncFolderPreferencesAcrossDirectories bypasses stored folder entries and uses global defaults"));
    check(!synchronizedLayouts.save(renamedPath, identity, differingFolderPreference).ok,
          QStringLiteral("folder adapter refuses to save per-folder state while global sync is enabled"));
}

void testTagDefinitionsRoundTrip()
{
    Fixture fixture;
    FileTagDefinitionsStore definitions(fixture.roots);
    const QVector<FileTagDefinition> builtIns = definitions.definitions();
    check(builtIns.size() == 4, QStringLiteral("missing FileTagList returns the four reference defaults"));
    if (builtIns.size() == 4) {
        checkEqualString(builtIns.at(0).uid, QStringLiteral("f7e0e137-2eb5-4fa4-a50d-ddd65df17c34"),
                         QStringLiteral("Home keeps its stable reference UID"));
        checkEqualString(builtIns.at(3).name, QStringLiteral("Important"),
                         QStringLiteral("built-in tag names match the reference"));
    }
    check(!existsNoFollow(definitions.path()), QStringLiteral("reading tag defaults does not eagerly create filetags.json"));

    FlatJsonError parseError;
    FlatJsonObject rawFields = FlatJsonObject::parse(
        R"JSON({"Uid":"custom-stable-uid","TagName":"Focus","ColorString":"#abcdef","future":{"rawNumber":1.2500}})JSON",
        &parseError);
    check(!parseError.isError(), QStringLiteral("custom tag fixture parses"));
    FileTagDefinition custom;
    custom.uid = QStringLiteral("custom-stable-uid");
    custom.name = QStringLiteral("Focus");
    custom.colorString = QStringLiteral("#abcdef");
    custom.serializedFields = rawFields;
    const PreferenceWriteResult saved = definitions.saveDefinitions({ custom });
    check(saved.ok, QStringLiteral("tag definitions save through SettingsStore"));
    const QVector<FileTagDefinition> roundTrip = definitions.definitions();
    check(roundTrip.size() == 1 && roundTrip.constFirst().uid == custom.uid,
          QStringLiteral("tag definition keeps its stable UID on round-trip"));
    const JsonToken *future = roundTrip.isEmpty()
        ? nullptr : roundTrip.constFirst().serializedFields.find(QStringLiteral("future"));
    check(future && future->raw == R"JSON({"rawNumber":1.2500})JSON",
          QStringLiteral("unknown tag definition fields retain raw bytes"));
    check(readBytes(definitions.path()).contains("1.2500"),
          QStringLiteral("raw tag definition lexeme is written unchanged"));
    check(!definitions.saveDefinitions({ custom, custom }).ok,
          QStringLiteral("duplicate tag UIDs are rejected without changing the file"));
}

void testFavoritesOrderingAndRetention()
{
    Fixture fixture;
    const QString pinnedPath = QDir(fixture.roots.appDataDir()).filePath(QStringLiteral("pinned_folders.json"));
    const QString missingMount = QStringLiteral("/mnt/offline-share");
    const QString secondPath = QStringLiteral("/home/user/second-folder");
    SettingsStore seed(fixture.roots, QStringLiteral("pinned_folders.json"), SettingsStoreArea::Data);
    seed.load();
    seed.setRaw(QStringLiteral("entries"), parseToken(R"JSON([
      {"path":"/mnt/offline-share","future":{"rawNumber":7.2500}},
      {"path":"/mnt/./offline-share","duplicate":true},
      "/mnt/offline-share",
      {"path":"/home/user/second-folder","note":"kept"},
      {"futureEntry":{"rawNumber":4.500}}
    ])JSON"));
    check(seed.flush().ok, QStringLiteral("favorites fixture writes through data-side SettingsStore"));

    FavoritesStore favorites(fixture.roots);
    checkEqualStrings(favorites.paths(), { missingMount, secondPath },
                      QStringLiteral("favorites preserve order, normalize, and deduplicate without checking mount existence"));
    check(!existsNoFollow(missingMount), QStringLiteral("pinned path fixture is currently missing"));
    check(favorites.add(QStringLiteral("/mnt/./offline-share")).ok,
          QStringLiteral("adding a duplicate favorite is idempotent"));
    check(favorites.add(QStringLiteral("/home/user/new-folder")).ok,
          QStringLiteral("adding a new favorite succeeds"));
    check(favorites.move(secondPath, 0).ok, QStringLiteral("favorite move changes ordering"));
    checkEqualStrings(favorites.paths(),
                      { secondPath, missingMount, QStringLiteral("/home/user/new-folder") },
                      QStringLiteral("ordered favorites reflect move and retain missing path"));
    const QByteArray movedBytes = readBytes(pinnedPath);
    check(movedBytes.contains("7.2500") && movedBytes.contains("4.500")
              && movedBytes.contains("\"note\":\"kept\""),
          QStringLiteral("unknown favorite fields and future records survive dedupe and reorder"));
    check(favorites.remove(missingMount).ok, QStringLiteral("explicit favorite removal succeeds"));
    checkEqualStrings(favorites.paths(),
                      { secondPath, QStringLiteral("/home/user/new-folder") },
                      QStringLiteral("only explicit removal drops a pinned path"));
    const QByteArray contents = readBytes(pinnedPath);
    const bool rawFavoritesPreserved = !contents.contains("7.2500")
        && contents.contains("\"note\":\"kept\"") && contents.contains("4.500");
    check(rawFavoritesPreserved,
          QStringLiteral("unknown favorite-entry members/records survive dedupe, reorder, and mutations"));
}

void testActionsToolbarAndContextSentinels()
{
    Fixture fixture;
    SettingsStore global(fixture.roots, QStringLiteral("user_settings.json"));
    global.load();
    global.setRaw(QStringLiteral("ActionsV2"), parseToken(R"JSON([
      {"CommandCode":"Open","KeyBinding":"","CommandParameter":"","future":{"rawNumber":4.00e+2}},
      {"CommandCode":"Copy","KeyBinding":"Ctrl+C","CommandParameter":"selection"}
    ])JSON"));
    global.setRaw(QStringLiteral("CustomToolbarItems"), parseToken(R"JSON({
      "main":[{"CommandCode":"Open","CommandGroup":"File","ShowIcon":true,"ShowLabel":false,"future":{"rawNumber":9.500}}],
      "futureContext":[{"command":"preserve"}]
    })JSON"));
    global.setRaw(QStringLiteral("LastKnownToolbarDefaults"), parseToken(R"JSON({
      "main":["Open","Unknown.Future"],"futureContext":["kept"]
    })JSON"));
    check(global.flush().ok, QStringLiteral("action and toolbar fixture uses user SettingsStore"));

    ActionBindings actions = ActionSettingsAdapter::actions(global);
    check(!actions.useDefaults && actions.records.size() == 2,
          QStringLiteral("non-empty ActionsV2 array is an explicit binding list"));
    if (actions.records.size() == 2) {
        check(actions.records.at(0).isUnbound(),
              QStringLiteral("an explicit empty KeyBinding means unbound, not default"));
        checkEqualString(actions.records.at(0).commandCode, QStringLiteral("Open"),
                         QStringLiteral("ActionWithParameterItem CommandCode typed read"));
    }
    check(ActionSettingsAdapter::setActions(global, actions).ok,
          QStringLiteral("typed action records write through the global store"));
    check(readBytes(global.path()).contains("4.00e+2"),
          QStringLiteral("unknown action members survive typed read/write"));
    ActionBindings defaults;
    check(ActionSettingsAdapter::setActions(global, defaults).ok,
          QStringLiteral("empty action list writes the all-defaults sentinel"));
    const ActionBindings defaultRead = ActionSettingsAdapter::actions(global);
    check(defaultRead.useDefaults && defaultRead.records.isEmpty(),
          QStringLiteral("empty ActionsV2 array resolves to all built-in defaults"));

    ToolbarItemsRead toolbar = ActionSettingsAdapter::toolbarItems(global, QStringLiteral("main"));
    check(toolbar.found && toolbar.records.size() == 1,
          QStringLiteral("custom toolbar context reads as typed records"));
    if (!toolbar.records.isEmpty()) {
        check(toolbar.records.constFirst().showIcon && !toolbar.records.constFirst().showLabel,
              QStringLiteral("toolbar booleans use typed reference defaults"));
        toolbar.records[0].commandCode.reset();
        toolbar.records[0].commandGroup = QStringLiteral("LinuxActions");
    }
    check(ActionSettingsAdapter::setToolbarItems(global, QStringLiteral("main"), toolbar).ok,
          QStringLiteral("custom toolbar entries write typed nullable command fields"));
    QByteArray globalBytes = readBytes(global.path());
    check(globalBytes.contains("9.500") && globalBytes.contains("futureContext")
              && !globalBytes.contains("\"CommandCode\": \"Open\""),
          QStringLiteral("toolbar unknown members/context survive and null command fields are omitted"));

    bool defaultsOk = false;
    checkEqualStrings(ActionSettingsAdapter::lastKnownToolbarDefaults(global, QStringLiteral("main"), &defaultsOk),
                      { QStringLiteral("Open"), QStringLiteral("Unknown.Future") },
                      QStringLiteral("last-known toolbar defaults preserve unknown command IDs"));
    check(defaultsOk, QStringLiteral("toolbar-default array typed decode succeeds"));
    check(ActionSettingsAdapter::setLastKnownToolbarDefaults(
              global, QStringLiteral("main"), { QStringLiteral("New"), QStringLiteral("Unknown.Future") }).ok,
          QStringLiteral("toolbar default ID array typed write succeeds"));
    globalBytes = readBytes(global.path());
    check(globalBytes.contains("futureContext") && globalBytes.contains("Unknown.Future"),
          QStringLiteral("toolbar default write preserves other contexts and unknown IDs"));

    ToolbarItemsRead emptyOverride;
    emptyOverride.found = true;
    check(ActionSettingsAdapter::setToolbarItems(global, QStringLiteral("main"), emptyOverride).ok,
          QStringLiteral("an explicit empty toolbar list is persisted as a customization"));
    const ToolbarItemsRead emptyRead = ActionSettingsAdapter::toolbarItems(global, QStringLiteral("main"));
    check(emptyRead.found && emptyRead.records.isEmpty(),
          QStringLiteral("empty toolbar customization remains distinct from built-in defaults"));
    ToolbarItemsRead useBuiltIns;
    check(ActionSettingsAdapter::setToolbarItems(global, QStringLiteral("main"), useBuiltIns).ok,
          QStringLiteral("an absent toolbar context removes only that context override"));
    check(!ActionSettingsAdapter::toolbarItems(global, QStringLiteral("main")).found,
          QStringLiteral("removed toolbar context falls back to built-in items"));
    globalBytes = readBytes(global.path());
    check(globalBytes.contains("futureContext"),
          QStringLiteral("removing one toolbar context preserves other contexts"));

    check(ContextMenuSettingsAdapter::isKnownKey(QStringLiteral("ShowOpenTerminal")),
          QStringLiteral("context-menu adapter recognizes reference keys"));
    check(ContextMenuSettingsAdapter::read(global, QStringLiteral("ShowFlattenOptions")).value == false,
          QStringLiteral("context-menu default reads match the inventory"));
    check(ContextMenuSettingsAdapter::write(global, QStringLiteral("ShowFlattenOptions"), true).ok,
          QStringLiteral("context-menu boolean writes through SettingsStore"));
    check(ContextMenuSettingsAdapter::read(global, QStringLiteral("ShowFlattenOptions")).value,
          QStringLiteral("context-menu typed read observes explicit stored value"));
    check(!ContextMenuSettingsAdapter::write(global, QStringLiteral("NotASetting"), true).ok,
          QStringLiteral("unknown context-menu keys are rejected"));
}

void testXattrAndInjectedFallbackAssociations()
{
    Fixture fixture;
    const QString filePath = fixture.config.path() + QStringLiteral("/tagged.txt");
    QFile file(filePath);
    check(file.open(QIODevice::WriteOnly), QStringLiteral("tag fixture file opens"));
    file.write("fixture\n");
    file.close();

    std::map<QString, QByteArray> xattrs;
    int xattrReads = 0;
    int xattrWrites = 0;
    int xattrRemoves = 0;
    XattrHooks supported;
    supported.read = [&](const QString &path, QByteArray *value) {
        ++xattrReads;
        const auto found = xattrs.find(path);
        if (found == xattrs.end())
            return ENODATA;
        *value = found->second;
        return 0;
    };
    supported.write = [&](const QString &path, const QByteArray &value) {
        ++xattrWrites;
        xattrs[path] = value;
        return 0;
    };
    supported.remove = [&](const QString &path) {
        ++xattrRemoves;
        return xattrs.erase(path) == 0 ? ENODATA : 0;
    };
    FileTagAssociationStore nativeTags(fixture.roots, supported);
    const TagAssociationWriteResult nativeWrite = nativeTags.setTags(
        filePath, { QStringLiteral("uid-home"), QStringLiteral("uid-work") });
    check(nativeWrite.ok && nativeWrite.backend == TagAssociationBackend::Xattr,
          QStringLiteral("supported user.files.tags xattr stores tag UIDs"));
    checkEqualString(QString::fromLatin1(kFileTagsXattrName), QStringLiteral("user.files.tags"),
                     QStringLiteral("xattr adapter name is explicit and user-scoped"));
    const TagAssociationReadResult nativeRead = nativeTags.tagsForPath(filePath);
    check(nativeRead.ok && nativeRead.backend == TagAssociationBackend::Xattr,
          QStringLiteral("xattr association reads back through its adapter"));
    checkEqualStrings(nativeRead.tagUids, { QStringLiteral("uid-home"), QStringLiteral("uid-work") },
                      QStringLiteral("xattr JSON array keeps tag UID order"));
    check(xattrReads > 0 && xattrWrites == 1 && xattrRemoves == 0,
          QStringLiteral("injected xattr read/write operations were exercised without an unexpected remove"));
    check(!existsNoFollow(nativeTags.fallbackPath()),
          QStringLiteral("supported xattrs do not eagerly create the fallback index"));

    // Seed a data-side record with an unknown field. ENOTSUP is injected for
    // every xattr operation so fallback behavior is deterministic on any host.
    SettingsStore fallbackSeed(fixture.roots, QStringLiteral("file_tags.json"), SettingsStoreArea::Data);
    fallbackSeed.load();
    fallbackSeed.setRaw(QStringLiteral("entries"), parseToken(QByteArrayLiteral("[{")
        + "\"path\":" + encodeJsonString(filePath)
        + ",\"tagUids\":[\"old\"],\"future\":{\"rawNumber\":6.1250}}]"));
    check(fallbackSeed.flush().ok, QStringLiteral("fallback index seed uses SettingsStore machinery"));

    int unsupportedCalls = 0;
    XattrHooks unsupported;
    unsupported.read = [&](const QString &, QByteArray *) { ++unsupportedCalls; return ENOTSUP; };
    unsupported.write = [&](const QString &, const QByteArray &) { ++unsupportedCalls; return ENOTSUP; };
    unsupported.remove = [&](const QString &) { ++unsupportedCalls; return ENOTSUP; };
    FileTagAssociationStore fallbackTags(fixture.roots, unsupported);
    const TagAssociationWriteResult fallbackWrite = fallbackTags.setTags(
        filePath, { QStringLiteral("uid-home"), QStringLiteral("uid-work"), QStringLiteral("uid-home") });
    check(fallbackWrite.ok && fallbackWrite.backend == TagAssociationBackend::DataFallback,
          QStringLiteral("ENOTSUP deterministically selects the XDG data fallback"));
    const TagAssociationReadResult fallbackRead = fallbackTags.tagsForPath(filePath);
    check(fallbackRead.ok && fallbackRead.backend == TagAssociationBackend::DataFallback,
          QStringLiteral("fallback association reloads from file_tags.json"));
    checkEqualStrings(fallbackRead.tagUids, { QStringLiteral("uid-home"), QStringLiteral("uid-work") },
                      QStringLiteral("fallback tags are deduplicated while preserving order"));
    const QByteArray fallbackBytes = readBytes(fallbackTags.fallbackPath());
    check(fallbackBytes.contains("6.1250") && fallbackBytes.contains("$schemaVersion")
              && fallbackBytes.contains("\"tagUids\""),
          QStringLiteral("fallback index uses versioned SettingsStore JSON and preserves unknown record members"));
    check(unsupportedCalls >= 2, QStringLiteral("ENOTSUP hook is used for both read and write"));

    const QString renamedFilePath = QDir(fixture.config.path()).filePath(QStringLiteral("tagged-renamed.txt"));
    check(QFile::rename(filePath, renamedFilePath), QStringLiteral("tag association fixture file renames"));
    const TagAssociationReadResult renamedRead = fallbackTags.tagsForPath(renamedFilePath);
    check(renamedRead.ok && renamedRead.backend == TagAssociationBackend::DataFallback
              && renamedRead.tagUids == QStringList({ QStringLiteral("uid-home"), QStringLiteral("uid-work") }),
          QStringLiteral("fallback association lookup uses device/inode identity after file rename"));
    check(fallbackTags.setTags(renamedFilePath,
                               { QStringLiteral("uid-home"), QStringLiteral("uid-work") }).ok,
          QStringLiteral("explicit write refreshes fallback association path after rename"));
    const QByteArray renamedFallbackBytes = readBytes(fallbackTags.fallbackPath());
    check(renamedFallbackBytes.contains(QFile::encodeName(renamedFilePath))
              && renamedFallbackBytes.contains("6.1250"),
          QStringLiteral("renamed fallback entry updates last-known path and preserves unknown fields"));

    const QString symlinkPath = fixture.config.path() + QStringLiteral("/tag-link");
    check(::symlink(QFile::encodeName(renamedFilePath).constData(), QFile::encodeName(symlinkPath).constData()) == 0,
          QStringLiteral("symlink tag fixture creates"));
    const int callsBeforeSymlink = unsupportedCalls;
    const TagAssociationReadResult symlinkRead = fallbackTags.tagsForPath(symlinkPath);
    check(symlinkRead.ok && symlinkRead.backend == TagAssociationBackend::DataFallback,
          QStringLiteral("symlink tags use the fallback, never the target xattr"));
    const TagAssociationWriteResult symlinkWrite = fallbackTags.setTags(symlinkPath, { QStringLiteral("uid-link") });
    check(symlinkWrite.ok && symlinkWrite.backend == TagAssociationBackend::DataFallback,
          QStringLiteral("writing a symlink association never touches its target xattr"));
    checkEqual(unsupportedCalls, callsBeforeSymlink,
               QStringLiteral("no xattr hook is called for symlink entries"));

    const QString realDirectory = QDir(fixture.config.path()).filePath(QStringLiteral("real-directory"));
    check(QDir().mkpath(realDirectory), QStringLiteral("no-follow parent fixture directory creates"));
    const QString nestedFile = QDir(realDirectory).filePath(QStringLiteral("nested.txt"));
    QFile nested(nestedFile);
    check(nested.open(QIODevice::WriteOnly), QStringLiteral("no-follow parent fixture file opens"));
    nested.close();
    const QString directoryLink = QDir(fixture.config.path()).filePath(QStringLiteral("directory-link"));
    check(::symlink(QFile::encodeName(realDirectory).constData(),
                    QFile::encodeName(directoryLink).constData()) == 0,
          QStringLiteral("no-follow parent symlink fixture creates"));
    const QString linkedChild = QDir(directoryLink).filePath(QStringLiteral("nested.txt"));
    const int callsBeforeParentLink = unsupportedCalls;
    const TagAssociationReadResult parentLinkRead = fallbackTags.tagsForPath(linkedChild);
    check(parentLinkRead.ok && parentLinkRead.backend == TagAssociationBackend::DataFallback,
          QStringLiteral("reading through a symlinked parent uses only the data fallback"));
    check(!fallbackTags.setTags(linkedChild, { QStringLiteral("uid-no-follow") }).ok,
          QStringLiteral("writing through a symlinked parent is refused"));
    checkEqual(unsupportedCalls, callsBeforeParentLink,
               QStringLiteral("no xattr hook is called through a symlinked parent"));

    const QString systemPath = QDir(fixture.config.path()).filePath(QStringLiteral("system-xattr.txt"));
    QFile systemFile(systemPath);
    check(systemFile.open(QIODevice::WriteOnly), QStringLiteral("system xattr fixture opens"));
    systemFile.close();
    FileTagAssociationStore systemTags(fixture.roots);
    const TagAssociationWriteResult systemWrite = systemTags.setTags(
        systemPath, { QStringLiteral("uid-system"), QStringLiteral("uid-system") });
    const TagAssociationReadResult systemRead = systemTags.tagsForPath(systemPath);
    check(systemWrite.ok && systemRead.ok
              && systemRead.tagUids == QStringList({ QStringLiteral("uid-system") }),
          QStringLiteral("default fd-based xattr adapter round-trips or safely falls back on the host filesystem"));
    const QString systemLinkPath = QDir(fixture.config.path()).filePath(QStringLiteral("system-link"));
    check(::symlink(QFile::encodeName(systemPath).constData(), QFile::encodeName(systemLinkPath).constData()) == 0,
          QStringLiteral("default xattr symlink fixture creates"));
    const TagAssociationWriteResult systemLinkWrite = systemTags.setTags(
        systemLinkPath, { QStringLiteral("uid-link") });
    const TagAssociationReadResult systemLinkRead = systemTags.tagsForPath(systemLinkPath);
    const TagAssociationReadResult systemTargetRead = systemTags.tagsForPath(systemPath);
    check(systemLinkWrite.ok && systemLinkRead.ok
              && systemLinkRead.tagUids == QStringList({ QStringLiteral("uid-link") })
              && systemTargetRead.ok
              && systemTargetRead.tagUids == QStringList({ QStringLiteral("uid-system") }),
          QStringLiteral("default descriptor-based xattr adapter stores symlink tags in fallback without changing the target"));

    // A path-only fallback remains usable when no identity was stored, but a
    // known, mismatched inode must not transfer stale tags to a replacement
    // file that reuses the same pathname.
    {
        Fixture staleFixture;
        const QString stalePath = QDir(staleFixture.config.path()).filePath(QStringLiteral("reused-name.txt"));
        const QString replacementPath = QDir(staleFixture.config.path()).filePath(QStringLiteral("replacement.txt"));
        const QString pathOnlyPath = QDir(staleFixture.config.path()).filePath(QStringLiteral("path-only.txt"));
        QFile staleFile(stalePath);
        QFile replacementFile(replacementPath);
        QFile pathOnlyFile(pathOnlyPath);
        check(staleFile.open(QIODevice::WriteOnly), QStringLiteral("stale identity original file opens"));
        staleFile.close();
        check(replacementFile.open(QIODevice::WriteOnly), QStringLiteral("replacement identity file opens"));
        replacementFile.close();
        check(pathOnlyFile.open(QIODevice::WriteOnly), QStringLiteral("path-only fallback file opens"));
        pathOnlyFile.close();
        struct stat staleStatus {};
        struct stat replacementStatus {};
        check(::lstat(QFile::encodeName(stalePath).constData(), &staleStatus) == 0
                  && ::lstat(QFile::encodeName(replacementPath).constData(), &replacementStatus) == 0,
              QStringLiteral("fallback identity fixture stats both live inodes"));
        check(staleStatus.st_dev != replacementStatus.st_dev || staleStatus.st_ino != replacementStatus.st_ino,
              QStringLiteral("replacement inode differs while original is still present"));

        FlatJsonObject staleRecord;
        staleRecord.set(QStringLiteral("path"), JsonToken::fromString(stalePath));
        staleRecord.set(QStringLiteral("device"), JsonToken::fromUInt(static_cast<quint64>(staleStatus.st_dev)));
        staleRecord.set(QStringLiteral("inode"), JsonToken::fromUInt(static_cast<quint64>(staleStatus.st_ino)));
        staleRecord.set(QStringLiteral("tagUids"), raw_json::makeStringArrayToken({ QStringLiteral("stale-tag") }));
        FlatJsonObject pathOnlyRecord;
        pathOnlyRecord.set(QStringLiteral("path"), JsonToken::fromString(pathOnlyPath));
        pathOnlyRecord.set(QStringLiteral("tagUids"), raw_json::makeStringArrayToken({ QStringLiteral("path-tag") }));
        SettingsStore staleSeed(staleFixture.roots, QStringLiteral("file_tags.json"), SettingsStoreArea::Data);
        staleSeed.load();
        staleSeed.setRaw(QStringLiteral("entries"), raw_json::makeArrayToken({
            raw_json::makeObjectToken(staleRecord), raw_json::makeObjectToken(pathOnlyRecord) }));
        check(staleSeed.flush().ok, QStringLiteral("stale identity fallback records seed through SettingsStore"));
        check(QFile::remove(stalePath) && QFile::rename(replacementPath, stalePath),
              QStringLiteral("replacement file takes over the old exact path"));

        XattrHooks noXattrs;
        noXattrs.read = [](const QString &, QByteArray *) { return ENOTSUP; };
        FileTagAssociationStore staleAssociations(staleFixture.roots, noXattrs);
        const TagAssociationReadResult staleRead = staleAssociations.tagsForPath(stalePath);
        check(staleRead.ok && staleRead.backend == TagAssociationBackend::DataFallback
                  && staleRead.tagUids.isEmpty(),
              QStringLiteral("mismatched stored inode does not reattach tags to a replacement at the same path"));
        const TagAssociationReadResult pathOnlyRead = staleAssociations.tagsForPath(pathOnlyPath);
        check(pathOnlyRead.ok && pathOnlyRead.tagUids == QStringList({ QStringLiteral("path-tag") }),
              QStringLiteral("exact-path fallback still works when identity metadata is unavailable"));
    }
}

QStringList visibleNames(const files::core::NameOrderProxyModel &proxy)
{
    QStringList names;
    for (int row = 0; row < proxy.rowCount(); ++row)
        names.append(proxy.index(row, 0).data().toString());
    return names;
}

void testSortSnapshotGroupingInputs()
{
    FakeEntryModel source;
    source.setTree({ QStringLiteral("d-file"), QStringLiteral("b-folder"),
                     QStringLiteral("c-file"), QStringLiteral("a-folder") },
                    { false, true, false, true });
    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&source);
    proxy.setNameProviders([&source](const QModelIndex &index) { return source.nameAt(index); },
                           [&source](const QModelIndex &index) { return source.directoryAt(index); });

    files::settings::SortOptionsSnapshot snapshot;
    snapshot.sortOption = files::settings::SortOption::Name;
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy),
                      { QStringLiteral("a-folder"), QStringLiteral("b-folder"),
                        QStringLiteral("c-file"), QStringLiteral("d-file") },
                      QStringLiteral("default grouping keeps folders first"));

    snapshot.sortFilesFirst = true;
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy),
                      { QStringLiteral("c-file"), QStringLiteral("d-file"),
                        QStringLiteral("a-folder"), QStringLiteral("b-folder") },
                      QStringLiteral("SortFilesFirst changes only the reference grouping key"));

    snapshot.sortFilesFirst = false;
    snapshot.sortDirectoriesAlongsideFiles = true;
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy),
                      { QStringLiteral("a-folder"), QStringLiteral("b-folder"),
                        QStringLiteral("c-file"), QStringLiteral("d-file") },
                      QStringLiteral("SortDirectoriesAlongsideFiles merges folders and files into one name group"));

    snapshot.sortOption = static_cast<files::settings::SortOption>(999);
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy),
                      { QStringLiteral("d-file"), QStringLiteral("b-folder"),
                        QStringLiteral("c-file"), QStringLiteral("a-folder") },
                      QStringLiteral("unknown sort option is not silently remapped to a prior sort column"));
}

void testHiddenPolicySeparatesDotfilesAndExplicitMarker()
{
    const HiddenItemPolicy defaults;
    check(defaults.isVisible(true, false), QStringLiteral("dotfiles remain visible under the reference default"));
    check(!defaults.isVisible(false, true), QStringLiteral("explicit hidden marker is hidden by default"));
    check(!defaults.isVisible(true, true), QStringLiteral("a dotfile with an explicit marker requires both switches"));
    check(defaults.isVisible(false, false), QStringLiteral("ordinary entries remain visible"));

    QTemporaryDir tree;
    check(tree.isValid(), QStringLiteral("hidden-policy tree fixture creates"));
    const QStringList names = { QStringLiteral(".dot"), QStringLiteral("explicit"),
                                QStringLiteral(".both"), QStringLiteral("plain") };
    for (const QString &name : names) {
        QFile file(QDir(tree.path()).filePath(name));
        check(file.open(QIODevice::WriteOnly), QStringLiteral("hidden-policy fixture entry opens: ") + name);
        file.close();
    }

    files::core::FsEntryModel source(tree.path());
    check(source.setRootPath(tree.path()), QStringLiteral("FsEntryModel loads hidden-policy fixture"));
    const QString explicitPath = QDir(tree.path()).filePath(QStringLiteral("explicit"));
    const QString bothPath = QDir(tree.path()).filePath(QStringLiteral(".both"));
    source.setExplicitlyHiddenPaths({ explicitPath, bothPath });
    bool sawDot = false;
    bool sawExplicit = false;
    bool sawBoth = false;
    for (int row = 0; row < source.rowCount(); ++row) {
        const QModelIndex index = source.index(row, 0);
        const QString name = index.data(files::core::FsEntryModel::FileNameRole).toString();
        const bool dotFile = index.data(files::core::FsEntryModel::IsHiddenRole).toBool();
        const bool explicitHidden = index.data(files::core::FsEntryModel::IsExplicitHiddenRole).toBool();
        if (name == QStringLiteral(".dot"))
            sawDot = dotFile && !explicitHidden;
        else if (name == QStringLiteral("explicit"))
            sawExplicit = !dotFile && explicitHidden;
        else if (name == QStringLiteral(".both"))
            sawBoth = dotFile && explicitHidden;
    }
    check(sawDot && sawExplicit && sawBoth,
          QStringLiteral("FsEntryModel reports dotfile and explicit-marker roles separately"));

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&source);
    proxy.setNameProviders([&source](const QModelIndex &index) { return source.fileName(index); },
                           [&source](const QModelIndex &index) { return source.isDir(index); });
    files::settings::SortOptionsSnapshot snapshot;
    snapshot.hiddenItems = { true, false };
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy), { QStringLiteral(".dot"), QStringLiteral("plain") },
                      QStringLiteral("ShowDotFiles and ShowHiddenItems filter separate source roles"));
    snapshot.hiddenItems = { false, true };
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy), { QStringLiteral("explicit"), QStringLiteral("plain") },
                      QStringLiteral("showing explicit markers does not show dotfiles"));
    snapshot.hiddenItems = { true, true };
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy),
                      { QStringLiteral(".both"), QStringLiteral(".dot"),
                        QStringLiteral("explicit"), QStringLiteral("plain") },
                      QStringLiteral("both visibility switches show all four categories"));

    source.setExplicitlyHiddenPaths({ explicitPath, bothPath, QDir(tree.path()).filePath(QStringLiteral("plain")) });
    snapshot.hiddenItems = { true, false };
    proxy.setSortOptionsSnapshot(snapshot);
    checkEqualStrings(visibleNames(proxy), { QStringLiteral(".dot") },
                      QStringLiteral("explicit hidden-marker updates invalidate proxy filtering"));
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testLayoutPathIdentityDefaultsAndMigration();
    testTagDefinitionsRoundTrip();
    testFavoritesOrderingAndRetention();
    testActionsToolbarAndContextSentinels();
    testXattrAndInjectedFallbackAssociations();
    testSortSnapshotGroupingInputs();
    testHiddenPolicySeparatesDotfilesAndExplicitMarker();
    if (g_failures == 0) {
        out() << "PASS: settings-adapters (7 groups)\n";
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    return 1;
}
