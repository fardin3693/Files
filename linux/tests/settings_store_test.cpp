// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 5, slice 2 — the Qt Core settings store:
// injected roots and XDG resolution, raw-preserving flat JSON, typed reads
// with defaults and mismatch preservation, unknown-key round trip, schema
// v0 -> v1 migration and idempotence, locking and concurrent updates, durable
// atomic replacement, corrupt-file backup/recovery, newer-schema read-only
// handling, and deterministic injected write/backup failures.
// (docs/OMARCHY-SETTINGS-STORE-SLICE.md.)
//
// Safety: every store root is a QTemporaryDir created and removed per test;
// the XDG tests build a synthetic QProcessEnvironment and never call
// QProcessEnvironment::systemEnvironment(). No real $HOME, ~/.config,
// ~/.local/share, or Trash path is read or written.

#include "settings/flat_json.h"
#include "settings/settings_roots.h"
#include "settings/settings_store.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTextStream>

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <thread>
#include <vector>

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
        out() << "FAIL: " << what << "\n  expected: " << expected << "\n  actual:   " << actual << '\n';
    }
}

void checkEqualStr(const QString &actual, const QString &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected << "\n  actual:   " << actual << '\n';
    }
}

void checkEqualBytes(const QByteArray &actual, const QByteArray &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << QString::fromUtf8(expected)
              << "\n  actual:   " << QString::fromUtf8(actual) << '\n';
    }
}

struct Fixture {
    QTemporaryDir config;
    QTemporaryDir data;
    QTemporaryDir cache;
    SettingsRoots roots;

    Fixture()
    {
        const RootsResult result = explicitRoots(config.path(), data.path(), cache.path());
        check(result.ok(), QStringLiteral("fixture roots resolve"));
        roots = result.roots;
    }

    QString storePath(const QString &name = QStringLiteral("user_settings.json")) const
    {
        return roots.appConfigDir() + QLatin1Char('/') + name;
    }

    void writeStore(const QByteArray &bytes, const QString &name = QStringLiteral("user_settings.json")) const
    {
        QDir().mkpath(roots.appConfigDir());
        QFile file(storePath(name));
        check(file.open(QIODevice::WriteOnly | QIODevice::Truncate), QStringLiteral("fixture write"));
        file.write(bytes);
        file.close();
    }

    QByteArray readStore(const QString &name = QStringLiteral("user_settings.json")) const
    {
        QFile file(storePath(name));
        if (!file.open(QIODevice::ReadOnly))
            return QByteArray();
        return file.readAll();
    }

    QStringList backups() const
    {
        return QDir(roots.backupsDir()).entryList(QDir::Files, QDir::Name);
    }

    QStringList tempLeftovers() const
    {
        return QDir(roots.appConfigDir()).entryList(QStringList() << QStringLiteral("*.tmp"), QDir::Files);
    }
};

// ---------------------------------------------------------------------------
// Roots
// ---------------------------------------------------------------------------

void testRoots()
{
    {
        const RootsResult result = explicitRoots(QStringLiteral("/tmp/a//"), QStringLiteral("/tmp/b"), QStringLiteral("/tmp/c"));
        check(result.ok(), QStringLiteral("explicit absolute roots accepted"));
        checkEqualStr(result.roots.configRoot, QStringLiteral("/tmp/a"), QStringLiteral("config root normalized"));
        checkEqualStr(result.roots.appConfigDir(), QStringLiteral("/tmp/a/files"), QStringLiteral("app config dir"));
        checkEqualStr(result.roots.backupsDir(), QStringLiteral("/tmp/a/files/backups"), QStringLiteral("backups dir"));
        checkEqualStr(result.roots.appDataDir(), QStringLiteral("/tmp/b/files"), QStringLiteral("app data dir"));
        checkEqualStr(result.roots.appCacheDir(), QStringLiteral("/tmp/c/files"), QStringLiteral("app cache dir"));
    }
    {
        const RootsResult result = explicitRoots(QStringLiteral("relative"), QStringLiteral("/tmp/b"), QStringLiteral("/tmp/c"));
        check(!result.ok() && result.error.kind == RootsErrorKind::EmptyRoot, QStringLiteral("relative explicit root rejected"));
        const RootsResult empty = explicitRoots(QStringLiteral("/tmp/a"), QString(), QStringLiteral("/tmp/c"));
        check(!empty.ok() && empty.error.variable == QStringLiteral("dataRoot"), QStringLiteral("empty explicit root rejected"));
    }

    // Synthetic environment only: never the process environment.
    QProcessEnvironment env;
    env.insert(QStringLiteral("HOME"), QStringLiteral("/synthetic/home"));
    {
        const RootsResult result = rootsFromEnvironment(env);
        check(result.ok(), QStringLiteral("HOME fallbacks resolve"));
        checkEqualStr(result.roots.configRoot, QStringLiteral("/synthetic/home/.config"), QStringLiteral("XDG_CONFIG_HOME fallback"));
        checkEqualStr(result.roots.dataRoot, QStringLiteral("/synthetic/home/.local/share"), QStringLiteral("XDG_DATA_HOME fallback"));
        checkEqualStr(result.roots.cacheRoot, QStringLiteral("/synthetic/home/.cache"), QStringLiteral("XDG_CACHE_HOME fallback"));
    }
    {
        QProcessEnvironment set = env;
        set.insert(QStringLiteral("XDG_CONFIG_HOME"), QStringLiteral("/synthetic/cfg/"));
        set.insert(QStringLiteral("XDG_DATA_HOME"), QString()); // empty == unset
        const RootsResult result = rootsFromEnvironment(set);
        check(result.ok(), QStringLiteral("explicit XDG resolves"));
        checkEqualStr(result.roots.configRoot, QStringLiteral("/synthetic/cfg"), QStringLiteral("XDG_CONFIG_HOME honored"));
        checkEqualStr(result.roots.dataRoot, QStringLiteral("/synthetic/home/.local/share"), QStringLiteral("empty XDG_DATA_HOME treated as unset"));
    }
    {
        QProcessEnvironment relative = env;
        relative.insert(QStringLiteral("XDG_DATA_HOME"), QStringLiteral("share"));
        const RootsResult result = rootsFromEnvironment(relative);
        check(!result.ok() && result.error.kind == RootsErrorKind::RelativeXdgPath
                  && result.error.variable == QStringLiteral("XDG_DATA_HOME"),
              QStringLiteral("set-but-relative XDG fails closed"));
        check(result.roots.dataRoot.isEmpty(), QStringLiteral("no partial data root on failure"));
    }
    {
        QProcessEnvironment noHome;
        noHome.insert(QStringLiteral("XDG_CONFIG_HOME"), QStringLiteral("/synthetic/cfg"));
        const RootsResult result = rootsFromEnvironment(noHome);
        check(!result.ok() && result.error.kind == RootsErrorKind::HomeUnavailable
                  && result.error.variable == QStringLiteral("XDG_DATA_HOME"),
              QStringLiteral("missing HOME fails closed for the first fallback"));
        QProcessEnvironment relHome;
        relHome.insert(QStringLiteral("HOME"), QStringLiteral("home"));
        check(rootsFromEnvironment(relHome).error.kind == RootsErrorKind::HomeUnavailable,
              QStringLiteral("relative HOME fails closed"));
    }
    {
        // A store built on invalid roots never touches the disk.
        SettingsRoots bad;
        bad.configRoot = QStringLiteral("relative");
        SettingsStore store(bad, QStringLiteral("user_settings.json"));
        check(store.load().kind == SettingsErrorKind::InvalidRoots, QStringLiteral("invalid roots: load diagnostic"));
        check(store.isReadOnly(), QStringLiteral("invalid roots: read-only"));
        store.setBool(QStringLiteral("X"), true);
        check(store.flush().error.kind == SettingsErrorKind::InvalidRoots, QStringLiteral("invalid roots: flush refused"));
        check(!QFileInfo::exists(QStringLiteral("relative/files")), QStringLiteral("invalid roots: nothing created in cwd"));
    }
}

// ---------------------------------------------------------------------------
// Flat JSON
// ---------------------------------------------------------------------------

void testFlatJson()
{
    FlatJsonError error;
    {
        const QByteArray text = "{ \"a\" : 1 , \"b\":\"x\\u00e9\\ud83d\\ude00\", \"a\": 2, \"n\": null, \"o\": { \"k\" : [1, 2.50, -0.0e+1] } }";
        const FlatJsonObject object = FlatJsonObject::parse(text, &error);
        check(!error.isError(), QStringLiteral("flat json parses"));
        checkEqual(object.size(), 4, QStringLiteral("duplicate key collapses"));
        checkEqualBytes(object.find(QStringLiteral("a"))->raw, "2", QStringLiteral("duplicate key: last value wins"));
        checkEqualStr(object.members().at(0).key, QStringLiteral("a"), QStringLiteral("duplicate key keeps first position"));
        bool ok = false;
        checkEqualStr(object.find(QStringLiteral("b"))->toString(&ok), QString::fromUtf8("x\xC3\xA9\xF0\x9F\x98\x80"),
                      QStringLiteral("escapes and surrogate pairs decode"));
        check(ok, QStringLiteral("string decodes"));
        checkEqualBytes(object.find(QStringLiteral("o"))->raw, "{ \"k\" : [1, 2.50, -0.0e+1] }",
                        QStringLiteral("nested raw bytes verbatim"));
        check(object.find(QStringLiteral("n"))->kind == JsonKind::Null, QStringLiteral("null kind"));
        const QJsonObject nested = object.find(QStringLiteral("o"))->toObject(&ok);
        check(ok && nested.value(QStringLiteral("k")).toArray().size() == 3, QStringLiteral("nested object decodes"));
    }
    {
        FlatJsonObject::parse("{\"a\": tru}", &error);
        check(error.kind == FlatJsonErrorKind::Syntax && error.offset == 6, QStringLiteral("syntax error with offset"));
        FlatJsonObject::parse("[1, 2]", &error);
        check(error.kind == FlatJsonErrorKind::NonObjectRoot, QStringLiteral("non-object root detected"));
        FlatJsonObject::parse("{\"a\": 1} x", &error);
        check(error.kind == FlatJsonErrorKind::Syntax, QStringLiteral("trailing garbage rejected"));
        FlatJsonObject::parse("", &error);
        check(error.kind == FlatJsonErrorKind::Syntax, QStringLiteral("empty document is a syntax error at this layer"));
        FlatJsonObject::parse("{\"a\": \"tab\there\"}", &error);
        check(error.kind == FlatJsonErrorKind::Syntax, QStringLiteral("raw control char rejected"));
        FlatJsonObject::parse("{\"a\": 01}", &error);
        check(error.kind == FlatJsonErrorKind::Syntax, QStringLiteral("leading zero rejected"));
        QByteArray deep = "{\"a\": ";
        for (int i = 0; i < 100; ++i)
            deep += '[';
        for (int i = 0; i < 100; ++i)
            deep += ']';
        deep += '}';
        FlatJsonObject::parse(deep, &error);
        check(error.kind == FlatJsonErrorKind::TooDeep, QStringLiteral("nesting cap enforced"));
    }
    {
        checkEqualBytes(encodeJsonString(QString::fromUtf8("q\"\\\n\x01\xC3\xA9")), "\"q\\\"\\\\\\n\\u0001\xC3\xA9\"",
                        QStringLiteral("string encoding"));
        check(JsonToken::fromDouble(0.1)->raw == "0.1", QStringLiteral("shortest double lexeme"));
        check(!JsonToken::fromDouble(1.0 / 0.0).has_value(), QStringLiteral("non-finite double rejected"));
        bool ok = false;
        check(JsonToken::parse("18446744073709551615")->toUInt(&ok) == 18446744073709551615ULL && ok,
              QStringLiteral("uint64 max decodes"));
        JsonToken::parse("18446744073709551616")->toUInt(&ok);
        check(!ok, QStringLiteral("uint64 overflow is a mismatch"));
        JsonToken::parse("-1")->toUInt(&ok);
        check(!ok, QStringLiteral("negative is not unsigned"));
        JsonToken::parse("1.0")->toInt(&ok);
        check(!ok, QStringLiteral("fraction lexeme is not an integer"));
        check(JsonToken::parse("1.0")->toDouble(&ok) == 1.0 && ok, QStringLiteral("fraction lexeme is a double"));
        check(JsonToken::parse("7")->toDouble(&ok) == 7.0 && ok, QStringLiteral("integer lexeme reads as double"));
        check(!JsonToken::parse("{\"a\":}").has_value(), QStringLiteral("token parse rejects invalid"));
        FlatJsonObject object;
        check(object.serialize() == "{}\n", QStringLiteral("empty object serialization"));
    }
}

// ---------------------------------------------------------------------------
// Store: defaults, types, round trip, migration
// ---------------------------------------------------------------------------

void testMissingFileDefaults()
{
    Fixture fx;
    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
    const SettingsDiagnostic diagnostic = store.load();
    check(!diagnostic.isError(), QStringLiteral("missing file is not an error"));
    check(store.loadState() == LoadState::Missing, QStringLiteral("missing state"));
    checkEqual(store.diskSchemaVersion(), 0, QStringLiteral("missing file reports v0"));

    const SettingsRead<bool> b = store.getBool(QStringLiteral("ShowDotFiles"), true);
    check(b.value && b.status == ReadStatus::Default, QStringLiteral("bool default"));
    check(store.getInt(QStringLiteral("DefaultLayoutMode"), 3).value == 3, QStringLiteral("int default"));
    check(store.getString(QStringLiteral("AppThemeFontFamily"), QStringLiteral("Segoe UI Variable")).value
              == QStringLiteral("Segoe UI Variable"), QStringLiteral("string default"));
    check(store.getArray(QStringLiteral("ColumnOrder"), QJsonArray()).status == ReadStatus::Default, QStringLiteral("array default"));
    check(!store.contains(QStringLiteral("ShowDotFiles")), QStringLiteral("default read does not materialize key"));

    const FlushResult noop = store.flush();
    check(noop.ok && !noop.wroteFile, QStringLiteral("flush with nothing pending is a no-op"));
    check(!QFileInfo::exists(fx.storePath()), QStringLiteral("no eager default write: file still absent"));

    store.setBool(QStringLiteral("ShowDotFiles"), false);
    const FlushResult first = store.flush();
    check(first.ok && first.wroteFile, QStringLiteral("first flush writes"));
    check(first.backupPath.isEmpty(), QStringLiteral("no pre-migration backup for a missing file"));
    checkEqualBytes(fx.readStore(), "{\n  \"$schemaVersion\": 1,\n  \"ShowDotFiles\": false\n}\n",
                    QStringLiteral("first write content: only the changed key plus schema version"));
    check(fx.tempLeftovers().isEmpty(), QStringLiteral("no temp leftovers"));

    struct stat st;
    check(::stat(fx.storePath().toLocal8Bit().constData(), &st) == 0 && (st.st_mode & 077) == 0,
          QStringLiteral("settings file is owner-only"));
    check(::stat(fx.roots.appConfigDir().toLocal8Bit().constData(), &st) == 0 && (st.st_mode & 077) == 0,
          QStringLiteral("app config dir is owner-only"));
}

void testTypesAndUnknownRoundTrip()
{
    Fixture fx;
    const QByteArray legacy =
        "{\n"
        "  \"ShowFileExtensions\": true,\n"
        "  \"DefaultLayoutMode\": 99,\n"
        "  \"NegativeInt\": -42,\n"
        "  \"Huge\": 18446744073709551615,\n"
        "  \"DimItemOpacity\": 0.5,\n"
        "  \"FloatLexeme\": 1.0,\n"
        "  \"ExpLexeme\": 1e3,\n"
        "  \"AppThemeFontFamily\": \"Segoe UI\\u00a0Variable\",\n"
        "  \"LastSessionTabList\": null,\n"
        "  \"ColumnOrder\": [\"Name\",   \"Size\"],\n"
        "  \"Nested\": {\"a\" : [1, {\"b\":null}] , \"z\":\"\\\"q\\\"\"},\n"
        "  \"Mismatch\": \"notabool\",\n"
        "  \"weird\\nkey\": \"kept\",\n"
        "  \"FutureUnknown\": {\"x\": 12345678901234567890}\n"
        "}";
    fx.writeStore(legacy);

    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
    check(!store.load().isError(), QStringLiteral("legacy v0 loads"));
    check(store.loadState() == LoadState::Loaded, QStringLiteral("loaded state"));
    checkEqual(store.diskSchemaVersion(), 0, QStringLiteral("no $schemaVersion means v0"));

    check(store.getBool(QStringLiteral("ShowFileExtensions"), false).isStored(), QStringLiteral("bool stored"));
    check(store.getBool(QStringLiteral("ShowFileExtensions"), false).value, QStringLiteral("bool value"));
    const SettingsRead<qint64> layout = store.getInt(QStringLiteral("DefaultLayoutMode"), 0);
    check(layout.isStored() && layout.value == 99, QStringLiteral("unknown enum integer is opaque, never coerced to zero"));
    check(store.getInt(QStringLiteral("NegativeInt"), 0).value == -42, QStringLiteral("negative int"));
    check(store.getUInt(QStringLiteral("Huge"), 0).value == 18446744073709551615ULL, QStringLiteral("uint64 max"));
    check(store.getInt(QStringLiteral("Huge"), 7).isMismatch(), QStringLiteral("uint64 max does not fit signed: mismatch"));
    check(store.getInt(QStringLiteral("Huge"), 7).value == 7, QStringLiteral("mismatch returns supplied default"));
    check(store.getDouble(QStringLiteral("DimItemOpacity"), 1.0).value == 0.5, QStringLiteral("double"));
    check(store.getDouble(QStringLiteral("ExpLexeme"), 0).value == 1000.0, QStringLiteral("exponent lexeme"));
    check(store.getInt(QStringLiteral("FloatLexeme"), 0).isMismatch(), QStringLiteral("1.0 is not an integer"));
    checkEqualStr(store.getString(QStringLiteral("AppThemeFontFamily"), QString()).value,
                  QString::fromUtf8("Segoe UI\xC2\xA0Variable"), QStringLiteral("string with escape"));
    check(store.isNull(QStringLiteral("LastSessionTabList")), QStringLiteral("null detected"));
    check(store.contains(QStringLiteral("LastSessionTabList")), QStringLiteral("null key is present"));
    const SettingsRead<QString> nullAsString = store.getString(QStringLiteral("LastSessionTabList"), QStringLiteral("d"));
    check(nullAsString.isMismatch() && nullAsString.value == QStringLiteral("d"), QStringLiteral("null is a mismatch for string"));
    const SettingsRead<QJsonArray> columns = store.getArray(QStringLiteral("ColumnOrder"), QJsonArray());
    check(columns.isStored() && columns.value.size() == 2 && columns.value.at(1).toString() == QStringLiteral("Size"),
          QStringLiteral("array decodes"));
    const SettingsRead<QJsonObject> nested = store.getObject(QStringLiteral("Nested"), QJsonObject());
    check(nested.isStored() && nested.value.value(QStringLiteral("z")).toString() == QStringLiteral("\"q\""),
          QStringLiteral("object decodes"));
    const SettingsRead<bool> mismatch = store.getBool(QStringLiteral("Mismatch"), true);
    check(mismatch.isMismatch() && mismatch.value && !mismatch.message.isEmpty(), QStringLiteral("type mismatch: default + diagnostic"));
    check(store.contains(QStringLiteral("weird\nkey")), QStringLiteral("escaped key decoded for lookup"));
    checkEqual(store.keys().size(), 14, QStringLiteral("all keys visible"));

    // Change one key, add one, remove one; everything else must be byte-exact.
    store.setBool(QStringLiteral("ShowFileExtensions"), false);
    store.setUInt(QStringLiteral("NewUnsigned"), 18446744073709551615ULL);
    store.setDouble(QStringLiteral("NewDouble"), 0.1);
    store.setString(QStringLiteral("NewString"), QString::fromUtf8("a\"b\\c\n\xE2\x82\xAC"));
    store.setNull(QStringLiteral("NewNull"));
    store.setArray(QStringLiteral("NewArray"), QJsonArray{ 1, QStringLiteral("two") });
    store.setObject(QStringLiteral("NewObject"), QJsonObject{ { QStringLiteral("k"), true } });
    store.remove(QStringLiteral("NegativeInt"));
    check(!store.setInt(QStringLiteral("$schemaVersion"), 5), QStringLiteral("schema key is reserved"));
    check(!store.remove(QStringLiteral("$schemaVersion")), QStringLiteral("schema key cannot be removed"));
    check(!store.setDouble(QStringLiteral("Bad"), 0.0 / 0.0), QStringLiteral("NaN rejected"));
    check(!store.setRaw(QStringLiteral("Bad"), JsonToken{ "{oops", JsonKind::Object }), QStringLiteral("invalid raw rejected"));
    check(store.setRaw(QStringLiteral("RawKept"), *JsonToken::parse("[ 1 ,2 ]")), QStringLiteral("valid raw accepted"));
    checkEqual(store.pendingChangeCount(), 9, QStringLiteral("pending count"));

    // Pending changes shadow loaded values before flush.
    check(!store.getBool(QStringLiteral("ShowFileExtensions"), true).value, QStringLiteral("pending set shadows"));
    check(!store.contains(QStringLiteral("NegativeInt")), QStringLiteral("pending remove shadows"));
    checkEqualBytes(fx.readStore(), legacy, QStringLiteral("nothing written before flush"));

    const FlushResult flushed = store.flush();
    check(flushed.ok && flushed.wroteFile, QStringLiteral("flush succeeds"));
    check(!flushed.backupPath.isEmpty() && flushed.backupPath.contains(QStringLiteral("user_settings.json.pre-v1-")),
          QStringLiteral("legacy file gets a pre-v1 backup"));
    checkEqualBytes([&]() { QFile f(flushed.backupPath); f.open(QIODevice::ReadOnly); return f.readAll(); }(), legacy,
                    QStringLiteral("pre-v1 backup is byte-exact"));
    check(!store.hasPendingChanges(), QStringLiteral("pending cleared after success"));
    checkEqual(store.diskSchemaVersion(), 1, QStringLiteral("now v1"));

    const QByteArray expected =
        "{\n"
        "  \"$schemaVersion\": 1,\n"
        "  \"ShowFileExtensions\": false,\n"
        "  \"DefaultLayoutMode\": 99,\n"
        "  \"Huge\": 18446744073709551615,\n"
        "  \"DimItemOpacity\": 0.5,\n"
        "  \"FloatLexeme\": 1.0,\n"
        "  \"ExpLexeme\": 1e3,\n"
        "  \"AppThemeFontFamily\": \"Segoe UI\\u00a0Variable\",\n"
        "  \"LastSessionTabList\": null,\n"
        "  \"ColumnOrder\": [\"Name\",   \"Size\"],\n"
        "  \"Nested\": {\"a\" : [1, {\"b\":null}] , \"z\":\"\\\"q\\\"\"},\n"
        "  \"Mismatch\": \"notabool\",\n"
        "  \"weird\\nkey\": \"kept\",\n"
        "  \"FutureUnknown\": {\"x\": 12345678901234567890},\n"
        "  \"NewUnsigned\": 18446744073709551615,\n"
        "  \"NewDouble\": 0.1,\n"
        "  \"NewString\": \"a\\\"b\\\\c\\n\xE2\x82\xAC\",\n"
        "  \"NewNull\": null,\n"
        "  \"NewArray\": [1,\"two\"],\n"
        "  \"NewObject\": {\"k\":true},\n"
        "  \"RawKept\": [ 1 ,2 ]\n"
        "}\n";
    checkEqualBytes(fx.readStore(), expected, QStringLiteral("v1 file: schema first, unknown raw values and mismatch token byte-exact"));

    // Idempotence: a second instance reads v1, a no-op flush changes nothing,
    // migrateToCurrent is a no-op, and no second pre-v1 backup appears.
    SettingsStore again(fx.roots, QStringLiteral("user_settings.json"));
    check(!again.load().isError() && again.diskSchemaVersion() == 1, QStringLiteral("v1 reloads"));
    check(again.getBool(QStringLiteral("Mismatch"), true).isMismatch(), QStringLiteral("mismatch token still present after unrelated write"));
    checkEqualStr(again.getString(QStringLiteral("NewString"), QString()).value, QString::fromUtf8("a\"b\\c\n\xE2\x82\xAC"),
                  QStringLiteral("string round trip"));
    check(again.getUInt(QStringLiteral("NewUnsigned"), 0).value == 18446744073709551615ULL, QStringLiteral("uint round trip"));
    check(again.getDouble(QStringLiteral("NewDouble"), 0).value == 0.1, QStringLiteral("double round trip"));
    check(again.isNull(QStringLiteral("NewNull")), QStringLiteral("null round trip"));
    const FlushResult migrate = again.migrateToCurrent();
    check(migrate.ok && !migrate.wroteFile, QStringLiteral("migrate on v1 is a no-op"));
    checkEqualBytes(fx.readStore(), expected, QStringLiteral("idempotent: bytes unchanged"));
    checkEqual(fx.backups().size(), 1, QStringLiteral("exactly one pre-v1 backup"));

    // Repairing the mismatched key replaces its raw token.
    again.setBool(QStringLiteral("Mismatch"), false);
    check(again.flush().ok, QStringLiteral("repair flush"));
    check(fx.readStore().contains("\"Mismatch\": false"), QStringLiteral("mismatch token replaced only when explicitly set"));
    check(!fx.readStore().contains("notabool"), QStringLiteral("old token gone"));
}

void testExplicitMigrationAndEmptyFile()
{
    Fixture fx;
    fx.writeStore("{\"A\": 1}");
    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
    store.load();
    const FlushResult noop = store.flush();
    check(noop.ok && !noop.wroteFile, QStringLiteral("flush without changes never migrates implicitly"));
    checkEqualBytes(fx.readStore(), "{\"A\": 1}", QStringLiteral("v0 file untouched by plain flush"));

    const FlushResult migrated = store.migrateToCurrent();
    check(migrated.ok && migrated.wroteFile && !migrated.backupPath.isEmpty(), QStringLiteral("explicit migration writes with backup"));
    checkEqualBytes(fx.readStore(), "{\n  \"$schemaVersion\": 1,\n  \"A\": 1\n}\n", QStringLiteral("migrated content"));
    const FlushResult second = store.migrateToCurrent();
    check(second.ok && !second.wroteFile, QStringLiteral("migration idempotent"));
    checkEqual(fx.backups().size(), 1, QStringLiteral("single pre-v1 backup"));

    // Zero-length / whitespace-only file counts as an empty object (reference
    // behavior), not corruption; no backup is taken for it.
    Fixture empty;
    empty.writeStore("  \n");
    SettingsStore emptyStore(empty.roots, QStringLiteral("user_settings.json"));
    check(!emptyStore.load().isError() && emptyStore.loadState() == LoadState::Loaded, QStringLiteral("empty file loads"));
    emptyStore.setInt(QStringLiteral("K"), 1);
    const FlushResult written = emptyStore.flush();
    check(written.ok && written.backupPath.isEmpty(), QStringLiteral("empty legacy file needs no backup"));
    checkEqualBytes(empty.readStore(), "{\n  \"$schemaVersion\": 1,\n  \"K\": 1\n}\n", QStringLiteral("empty file replaced"));
}

// ---------------------------------------------------------------------------
// Locking, merging, concurrency
// ---------------------------------------------------------------------------

void testConcurrentInstancesMerge()
{
    Fixture fx;
    fx.writeStore("{\"$schemaVersion\": 1, \"Shared\": \"orig\", \"Unknown\": [1]}");
    SettingsStore a(fx.roots, QStringLiteral("user_settings.json"));
    SettingsStore b(fx.roots, QStringLiteral("user_settings.json"));
    a.load();
    b.load();
    a.setString(QStringLiteral("FromA"), QStringLiteral("a"));
    b.setString(QStringLiteral("FromB"), QStringLiteral("b"));
    b.remove(QStringLiteral("Shared"));
    check(a.flush().ok, QStringLiteral("A flushes"));
    check(b.flush().ok, QStringLiteral("B flushes after A"));

    SettingsStore reader(fx.roots, QStringLiteral("user_settings.json"));
    reader.load();
    check(reader.getString(QStringLiteral("FromA"), QString()).value == QStringLiteral("a"), QStringLiteral("A's key survived B's write"));
    check(reader.getString(QStringLiteral("FromB"), QString()).value == QStringLiteral("b"), QStringLiteral("B's key present"));
    check(!reader.contains(QStringLiteral("Shared")), QStringLiteral("B's remove applied"));
    check(reader.rawValue(QStringLiteral("Unknown"))->raw == "[1]", QStringLiteral("unknown member preserved through both"));
}

void testThreadedCounter()
{
    Fixture fx;
    constexpr int kThreads = 4;
    constexpr int kIterations = 20;
    std::atomic<int> failures{ 0 };
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&fx, &failures]() {
            SettingsStore store(fx.roots, QStringLiteral("counter.json"));
            store.load();
            for (int i = 0; i < kIterations; ++i) {
                const FlushResult result = store.update([](SettingsStore &s) {
                    s.setInt(QStringLiteral("Counter"), s.getInt(QStringLiteral("Counter"), 0).value + 1);
                });
                if (!result.ok)
                    ++failures;
            }
        });
    }
    for (std::thread &thread : threads)
        thread.join();
    checkEqual(failures.load(), 0, QStringLiteral("every locked update succeeded"));
    SettingsStore reader(fx.roots, QStringLiteral("counter.json"));
    reader.load();
    checkEqual(static_cast<int>(reader.getInt(QStringLiteral("Counter"), 0).value), kThreads * kIterations,
               QStringLiteral("read-modify-write under lock loses no increment"));
    check(fx.tempLeftovers().isEmpty(), QStringLiteral("no temp leftovers after contention"));
}

void testLockTimeout()
{
    Fixture fx;
    fx.writeStore("{\"$schemaVersion\": 1, \"A\": 1}");
    SettingsStoreOptions options;
    options.lockTimeoutMs = 150;
    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"), options);
    store.load();
    store.setInt(QStringLiteral("A"), 2);

    QLockFile foreign(store.lockPath());
    check(foreign.tryLock(0), QStringLiteral("test holds the lock"));
    const FlushResult result = store.flush();
    check(!result.ok && result.error.kind == SettingsErrorKind::LockTimeout, QStringLiteral("bounded lock timeout reported"));
    check(store.hasPendingChanges(), QStringLiteral("pending retained after lock timeout"));
    checkEqualBytes(fx.readStore(), "{\"$schemaVersion\": 1, \"A\": 1}", QStringLiteral("file untouched during timeout"));
    foreign.unlock();
    check(store.flush().ok, QStringLiteral("flush succeeds once the lock is free"));
    check(store.getInt(QStringLiteral("A"), 0).value == 2 && fx.readStore().contains("\"A\": 2"), QStringLiteral("value written"));
}

// ---------------------------------------------------------------------------
// Corruption and recovery
// ---------------------------------------------------------------------------

void testCorruptBackupAndRecovery()
{
    Fixture fx;
    const QByteArray corrupt = "{\"ShowDotFiles\": tru\x01\xff";
    fx.writeStore(corrupt);
    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
    const SettingsDiagnostic diagnostic = store.load();
    check(diagnostic.kind == SettingsErrorKind::ParseError, QStringLiteral("parse error reported"));
    check(diagnostic.offset >= 0, QStringLiteral("parse error carries an offset"));
    check(diagnostic.storePath == fx.storePath(), QStringLiteral("diagnostic names the store"));
    check(!diagnostic.backupPath.isEmpty() && diagnostic.backupPath.startsWith(fx.roots.backupsDir() + QLatin1Char('/')),
          QStringLiteral("backup path under the injected config root"));
    check(QFileInfo(diagnostic.backupPath).fileName().startsWith(QStringLiteral("user_settings.json.corrupt-"))
              && diagnostic.backupPath.endsWith(QStringLiteral(".bak")),
          QStringLiteral("backup naming"));
    checkEqualBytes([&]() { QFile f(diagnostic.backupPath); f.open(QIODevice::ReadOnly); return f.readAll(); }(), corrupt,
                    QStringLiteral("backup is byte-exact"));
    check(store.loadState() == LoadState::Recovered && !store.isReadOnly(), QStringLiteral("recovered, writable"));
    check(store.getBool(QStringLiteral("ShowDotFiles"), true).status == ReadStatus::Default, QStringLiteral("defaults in memory"));
    checkEqualBytes(fx.readStore(), corrupt, QStringLiteral("load never replaces the corrupt file"));

    const FlushResult noop = store.flush();
    check(noop.ok && !noop.wroteFile, QStringLiteral("no pending: still no silent replacement"));
    checkEqualBytes(fx.readStore(), corrupt, QStringLiteral("corrupt file intact after no-op flush"));
    checkEqual(fx.backups().size(), 1, QStringLiteral("re-reading the same corrupt bytes makes no second backup"));

    store.setBool(QStringLiteral("ShowDotFiles"), false);
    const FlushResult repaired = store.flush();
    check(repaired.ok && repaired.wroteFile, QStringLiteral("explicit change writes a fresh file after backup"));
    checkEqualBytes(fx.readStore(), "{\n  \"$schemaVersion\": 1,\n  \"ShowDotFiles\": false\n}\n", QStringLiteral("fresh valid file"));
    check(store.loadState() == LoadState::Loaded, QStringLiteral("back to loaded"));
    checkEqual(fx.backups().size(), 1, QStringLiteral("still exactly one corrupt backup"));

    // Non-object root.
    Fixture arr;
    arr.writeStore("[1, 2]");
    SettingsStore arrStore(arr.roots, QStringLiteral("user_settings.json"));
    check(arrStore.load().kind == SettingsErrorKind::NonObjectRoot, QStringLiteral("non-object root diagnostic"));
    check(arrStore.loadState() == LoadState::Recovered && arr.backups().size() == 1, QStringLiteral("non-object root backed up"));

    // Invalid schema version keeps the valid siblings and rewrites the version.
    Fixture bad;
    bad.writeStore("{\"$schemaVersion\": -1, \"Keep\": \"me\"}");
    SettingsStore badStore(bad.roots, QStringLiteral("user_settings.json"));
    check(badStore.load().kind == SettingsErrorKind::InvalidSchemaVersion, QStringLiteral("negative schema is a schema error"));
    check(badStore.diskSchemaVersion() == -1, QStringLiteral("not treated as v0"));
    check(badStore.getString(QStringLiteral("Keep"), QString()).value == QStringLiteral("me"), QStringLiteral("siblings retained"));
    checkEqual(bad.backups().size(), 1, QStringLiteral("invalid schema backed up"));
    badStore.setInt(QStringLiteral("New"), 1);
    check(badStore.flush().ok, QStringLiteral("explicit change repairs schema"));
    checkEqualBytes(bad.readStore(), "{\n  \"$schemaVersion\": 1,\n  \"Keep\": \"me\",\n  \"New\": 1\n}\n",
                    QStringLiteral("schema rewritten, siblings kept"));
    Fixture str;
    str.writeStore("{\"$schemaVersion\": \"1\"}");
    SettingsStore strStore(str.roots, QStringLiteral("user_settings.json"));
    check(strStore.load().kind == SettingsErrorKind::InvalidSchemaVersion, QStringLiteral("string schema version is a schema error"));
}

void testNewerSchemaReadOnly()
{
    Fixture fx;
    const QByteArray newer = "{\"$schemaVersion\": 2, \"Future\": true, \"ShowDotFiles\": false}";
    fx.writeStore(newer);
    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
    check(store.load().kind == SettingsErrorKind::UnsupportedNewerSchema, QStringLiteral("newer schema diagnostic"));
    check(store.loadState() == LoadState::ReadOnlyNewer && store.isReadOnly(), QStringLiteral("newer schema is read-only"));
    check(!store.getBool(QStringLiteral("ShowDotFiles"), true).value, QStringLiteral("reads still work"));
    store.setBool(QStringLiteral("ShowDotFiles"), true);
    const FlushResult result = store.flush();
    check(!result.ok && result.error.kind == SettingsErrorKind::ReadOnly, QStringLiteral("write refused"));
    check(store.hasPendingChanges(), QStringLiteral("pending retained"));
    checkEqualBytes(fx.readStore(), newer, QStringLiteral("newer file never downgraded"));
    check(fx.backups().isEmpty(), QStringLiteral("no backup for a valid newer file"));
    check(store.migrateToCurrent().error.kind == SettingsErrorKind::ReadOnly, QStringLiteral("migration refused too"));
}

// ---------------------------------------------------------------------------
// Injected failures
// ---------------------------------------------------------------------------

struct InjectedFailure {
    WriteStage stage;
    int errnoValue;
    SettingsErrorKind expected;
};

void testInjectedWriteFailures()
{
    const InjectedFailure cases[] = {
        { WriteStage::EnsureDirectory, EACCES, SettingsErrorKind::DirectoryUnavailable },
        { WriteStage::Lock, ETIMEDOUT, SettingsErrorKind::LockTimeout },
        { WriteStage::Lock, EACCES, SettingsErrorKind::LockFailed },
        { WriteStage::ReadForMerge, EIO, SettingsErrorKind::ReadFailed },
        { WriteStage::CreateTemp, EACCES, SettingsErrorKind::TempCreateFailed },
        { WriteStage::Write, ENOSPC, SettingsErrorKind::WriteFailed },
        { WriteStage::FsyncFile, EIO, SettingsErrorKind::FsyncFailed },
        { WriteStage::Rename, EXDEV, SettingsErrorKind::RenameFailed },
    };
    const QByteArray original = "{\"$schemaVersion\": 1, \"A\": 1}";
    for (const InjectedFailure &testCase : cases) {
        Fixture fx;
        fx.writeStore(original);
        SettingsStoreOptions options;
        bool armed = true;
        options.failureHook = [&](WriteStage stage) { return (armed && stage == testCase.stage) ? testCase.errnoValue : 0; };
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"), options);
        store.load();
        store.setInt(QStringLiteral("A"), 2);
        const FlushResult result = store.flush();
        const QString label = writeStageName(testCase.stage);
        check(!result.ok && !result.wroteFile, label + QStringLiteral(": failure not reported as success"));
        check(result.error.kind == testCase.expected,
              label + QStringLiteral(": kind ") + settingsErrorKindName(result.error.kind) + QStringLiteral(" expected ")
                  + settingsErrorKindName(testCase.expected));
        check(result.error.errnoValue == testCase.errnoValue, label + QStringLiteral(": errno carried"));
        check(!result.error.recoveryAction.isEmpty(), label + QStringLiteral(": recovery action present"));
        check(store.hasPendingChanges(), label + QStringLiteral(": pending retained"));
        checkEqualBytes(fx.readStore(), original, label + QStringLiteral(": last good file intact"));
        check(fx.tempLeftovers().isEmpty(), label + QStringLiteral(": temp file removed"));
        armed = false;
        const FlushResult retry = store.flush();
        check(retry.ok && retry.wroteFile, label + QStringLiteral(": retry succeeds"));
        check(fx.readStore().contains("\"A\": 2"), label + QStringLiteral(": retry wrote the pending change"));
    }

    // Directory fsync failure: the rename already happened, so the content is
    // in place; it is reported as not-ok with wroteFile=true, never as a
    // silent success and never with a damaged file.
    {
        Fixture fx;
        fx.writeStore(original);
        SettingsStoreOptions options;
        options.failureHook = [](WriteStage stage) { return stage == WriteStage::FsyncDirectory ? EIO : 0; };
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"), options);
        store.load();
        store.setInt(QStringLiteral("A"), 3);
        const FlushResult result = store.flush();
        check(!result.ok && result.wroteFile && result.error.kind == SettingsErrorKind::DirectoryFsyncFailed,
              QStringLiteral("directory fsync failure is surfaced"));
        check(fx.readStore().contains("\"A\": 3"), QStringLiteral("content replaced before the directory fsync"));
        check(!store.hasPendingChanges(), QStringLiteral("pending cleared: content is on disk"));
    }
}

void testInjectedBackupFailures()
{
    // Corrupt file whose backup cannot be created: store goes read-only and
    // the only copy is never overwritten.
    {
        Fixture fx;
        const QByteArray corrupt = "{\"broken\": ";
        fx.writeStore(corrupt);
        SettingsStoreOptions options;
        bool armed = true;
        options.failureHook = [&](WriteStage stage) { return (armed && stage == WriteStage::BackupCreate) ? ENOSPC : 0; };
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"), options);
        const SettingsDiagnostic diagnostic = store.load();
        check(diagnostic.kind == SettingsErrorKind::BackupFailed && diagnostic.errnoValue == ENOSPC,
              QStringLiteral("backup failure diagnostic"));
        check(diagnostic.backupPath.isEmpty(), QStringLiteral("no backup path claimed"));
        check(store.loadState() == LoadState::ReadOnlyRecovery && store.isReadOnly(), QStringLiteral("read-only after failed backup"));
        store.setBool(QStringLiteral("X"), true);
        const FlushResult refused = store.flush();
        check(!refused.ok && refused.error.kind == SettingsErrorKind::ReadOnly, QStringLiteral("write refused while read-only"));
        checkEqualBytes(fx.readStore(), corrupt, QStringLiteral("corrupt file not overwritten"));
        check(fx.backups().isEmpty(), QStringLiteral("no partial backup left"));
        // Once the backup can be made (e.g. space freed), flush recovers.
        armed = false;
        const FlushResult recovered = store.flush();
        check(recovered.ok && recovered.wroteFile, QStringLiteral("flush recovers once backup succeeds"));
        checkEqual(fx.backups().size(), 1, QStringLiteral("backup created on recovery"));
        check(fx.readStore().contains("\"X\": true"), QStringLiteral("new file written"));
    }
    // Backup write/fsync failures leave no half backup behind.
    for (const WriteStage stage : { WriteStage::BackupWrite, WriteStage::BackupFsync }) {
        Fixture fx;
        fx.writeStore("not json");
        SettingsStoreOptions options;
        options.failureHook = [stage](WriteStage s) { return s == stage ? EIO : 0; };
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"), options);
        check(store.load().kind == SettingsErrorKind::BackupFailed, writeStageName(stage) + QStringLiteral(": backup failed"));
        check(fx.backups().isEmpty(), writeStageName(stage) + QStringLiteral(": no partial backup file"));
        check(store.isReadOnly(), writeStageName(stage) + QStringLiteral(": read-only"));
    }
    // Pre-migration backup failure: legacy file untouched, pending retained.
    {
        Fixture fx;
        fx.writeStore("{\"Legacy\": 1}");
        SettingsStoreOptions options;
        options.failureHook = [](WriteStage stage) { return stage == WriteStage::BackupCreate ? EACCES : 0; };
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"), options);
        store.load();
        store.setInt(QStringLiteral("Legacy"), 2);
        const FlushResult result = store.flush();
        check(!result.ok && result.error.kind == SettingsErrorKind::BackupFailed, QStringLiteral("pre-v1 backup failure blocks migration"));
        check(store.hasPendingChanges(), QStringLiteral("pending retained"));
        checkEqualBytes(fx.readStore(), "{\"Legacy\": 1}", QStringLiteral("legacy file untouched"));
    }
}

void testNoSymlinkStorePathsAndDataArea()
{
    // A symlinked store leaf must not be read through or overwrite its target.
    {
        Fixture fx;
        fx.writeStore("{\"Target\": 1}", QStringLiteral("target.json"));
        const QString path = fx.storePath();
        check(::symlink(QFile::encodeName(fx.storePath(QStringLiteral("target.json"))).constData(),
                        QFile::encodeName(path).constData()) == 0,
              QStringLiteral("fixture creates settings-file symlink"));
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
        const SettingsDiagnostic loaded = store.load();
        check(loaded.kind == SettingsErrorKind::ReadFailed && store.isReadOnly(),
              QStringLiteral("settings file symlink is refused without following it"));
        store.setInt(QStringLiteral("Target"), 2);
        check(!store.flush().ok, QStringLiteral("symlink-backed store cannot be written"));
        checkEqualBytes(fx.readStore(QStringLiteral("target.json")), "{\"Target\": 1}",
                        QStringLiteral("symlink target bytes remain unchanged"));
    }

    // A FIFO is not a settings file. The nonblocking open must reject it
    // immediately instead of hanging while waiting for a writer.
    {
        Fixture fx;
        check(QDir().mkpath(fx.roots.appConfigDir()),
              QStringLiteral("FIFO fixture creates the settings directory"));
        check(::mkfifo(QFile::encodeName(fx.storePath()).constData(), 0600) == 0,
              QStringLiteral("fixture creates a FIFO at the settings path"));
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
        check(store.load().kind == SettingsErrorKind::ReadFailed && store.isReadOnly(),
              QStringLiteral("non-regular settings paths are refused without blocking"));
    }

    // A symlinked app directory is refused as well, even though the target
    // contains a valid store file and is writable.
    {
        Fixture fx;
        QTemporaryDir target;
        check(target.isValid(), QStringLiteral("symlink target fixture exists"));
        QDir().mkpath(target.path() + QStringLiteral("/files"));
        QFile targetFile(target.path() + QStringLiteral("/files/user_settings.json"));
        check(targetFile.open(QIODevice::WriteOnly), QStringLiteral("symlink target store opens"));
        targetFile.write("{\"Target\": 1}");
        targetFile.close();
        check(::symlink(QFile::encodeName(target.path() + QStringLiteral("/files")).constData(),
                        QFile::encodeName(fx.roots.appConfigDir()).constData()) == 0,
              QStringLiteral("fixture creates app-directory symlink"));
        SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
        check(store.load().kind == SettingsErrorKind::ReadFailed && store.isReadOnly(),
              QStringLiteral("symlinked app directory is refused"));
        checkEqualBytes([&]() {
            QFile file(target.path() + QStringLiteral("/files/user_settings.json"));
            if (!file.open(QIODevice::ReadOnly)) return QByteArray();
            return file.readAll();
        }(), "{\"Target\": 1}", QStringLiteral("app-directory symlink target remains unchanged"));
    }

    // Data-side adapters use the same SettingsStore implementation and keep
    // their native XDG_DATA_HOME location.
    {
        Fixture fx;
        SettingsStore store(fx.roots, QStringLiteral("file_tags.json"), SettingsStoreArea::Data);
        checkEqualStr(store.path(), fx.roots.appDataDir() + QStringLiteral("/file_tags.json"),
                      QStringLiteral("data-area path is under appDataDir"));
        check(store.loadState() == LoadState::NotLoaded, QStringLiteral("data store is lazy before load"));
        store.load();
        store.setString(QStringLiteral("probe"), QStringLiteral("ok"));
        const FlushResult flushed = store.flush();
        check(flushed.ok && QFileInfo::exists(store.path()), QStringLiteral("data-area write uses SettingsStore"));
    }

    // The Data-area directory walk has the same no-follow rule as Config.
    {
        Fixture fx;
        QTemporaryDir target;
        check(target.isValid(), QStringLiteral("data symlink target fixture exists"));
        QDir().mkpath(target.path() + QStringLiteral("/files"));
        const QString targetStorePath = target.path() + QStringLiteral("/files/file_tags.json");
        QFile targetStore(targetStorePath);
        check(targetStore.open(QIODevice::WriteOnly), QStringLiteral("data symlink target store opens"));
        targetStore.write("{\"Target\": 1}");
        targetStore.close();
        check(::symlink(QFile::encodeName(target.path() + QStringLiteral("/files")).constData(),
                        QFile::encodeName(fx.roots.appDataDir()).constData()) == 0,
              QStringLiteral("fixture creates data-area app-directory symlink"));
        SettingsStore store(fx.roots, QStringLiteral("file_tags.json"), SettingsStoreArea::Data);
        check(store.load().kind == SettingsErrorKind::ReadFailed && store.isReadOnly(),
              QStringLiteral("symlinked data app directory is refused"));
        QFile verify(targetStorePath);
        check(verify.open(QIODevice::ReadOnly), QStringLiteral("data symlink target can be checked"));
        const QByteArray targetBytes = verify.readAll();
        verify.close();
        checkEqualBytes(targetBytes, "{\"Target\": 1}",
                        QStringLiteral("data app-directory symlink target remains unchanged"));
    }
}

void testUnreadableExistingFile()
{
    if (::geteuid() == 0) {
        out() << "SKIP: unreadable-file check needs a non-root user (root bypasses mode bits)\n";
        return;
    }
    Fixture fx;
    fx.writeStore("{\"A\": 1}");
    ::chmod(fx.storePath().toLocal8Bit().constData(), 0);
    SettingsStore store(fx.roots, QStringLiteral("user_settings.json"));
    check(store.load().kind == SettingsErrorKind::ReadFailed, QStringLiteral("unreadable file reports ReadFailed"));
    check(store.loadState() == LoadState::ReadOnlyUnreadable, QStringLiteral("unreadable -> read-only"));
    store.setInt(QStringLiteral("A"), 2);
    check(store.flush().error.kind == SettingsErrorKind::ReadFailed, QStringLiteral("never overwrites an unreadable file"));
    ::chmod(fx.storePath().toLocal8Bit().constData(), 0600);
    checkEqualBytes(fx.readStore(), "{\"A\": 1}", QStringLiteral("unreadable file intact"));
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    testRoots();
    testFlatJson();
    testMissingFileDefaults();
    testTypesAndUnknownRoundTrip();
    testExplicitMigrationAndEmptyFile();
    testConcurrentInstancesMerge();
    testThreadedCounter();
    testLockTimeout();
    testCorruptBackupAndRecovery();
    testNewerSchemaReadOnly();
    testInjectedWriteFailures();
    testInjectedBackupFailures();
    testNoSymlinkStorePathsAndDataArea();
    testUnreadableExistingFile();

    if (g_failures == 0) {
        out() << "PASS: settings-store (" << 14 << " groups)\n";
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    return 1;
}
