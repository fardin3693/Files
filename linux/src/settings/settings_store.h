// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 5, slice 2 — Qt Core flat-JSON settings store.
//
// Reference basis (docs/OMARCHY-SETTINGS-INVENTORY.md §1–§5): the Windows
// app keeps `user_settings.json` as one flat object shared by nine settings
// services; keys are PascalCase property names; enums are numeric; unknown
// keys are retained as opaque JSON; a missing key yields the caller's default;
// writes go through a unique sibling temp file and an exclusive `.lock`
// lease; a write failure keeps the pending changes and reports failure.
//
// This store implements the Linux contract on top of that behavior:
//
//   Roots      Constructor-injected `SettingsRoots` (never implicit $HOME).
//   Schema     Reads legacy v0 (no `$schemaVersion`), writes v1 with the
//              reserved `"$schemaVersion": 1` first. A newer version than
//              kCurrentSchemaVersion makes the store read-only and the file
//              is never downgraded. A malformed/negative version is a
//              recoverable schema error (backup + diagnostic), not v0.
//   Defaults   Supplied at read time only. Nothing is written until an
//              explicit set/remove is flushed or migrateToCurrent() is
//              called; no eager default dump.
//   Typing     bool / qint64 / quint64 / double / QString / null / QJsonArray
//              / QJsonObject plus raw JsonToken access. A type mismatch
//              returns the supplied default with ReadStatus::TypeMismatch
//              and leaves the raw token in place until that key is set.
//              Unknown enum integers are returned as-is (never coerced to 0).
//   Unknown    Every member not touched by a set/remove is written back with
//              its exact source bytes (keys and values).
//   Durability flush(): bounded QLockFile → re-read the on-disk file → apply
//              the pending changes on top (merge) → O_EXCL|O_NOFOLLOW 0600
//              sibling temp → full write → fsync(file) → rename(2) →
//              fsync(directory). Any failure removes only the temp file,
//              keeps the pending changes, and returns a structured error.
//   Recovery   Malformed JSON / non-object root / invalid schema version:
//              the exact bytes are copied to
//              `<config>/files/backups/<name>.corrupt-<UTC stamp>-<pid>.bak`
//              (fsync'd), the diagnostic is recorded, and the store continues
//              with in-memory defaults. The bad file is *not* replaced during
//              load; an explicit flush may write a new file only once the
//              backup succeeded. If the backup fails the store is read-only.
//              A v0 file gets a `pre-v1` backup before the first v1 write.
//   Failure    An injectable `FailureHook` lets tests force an errno at a
//   injection  named stage so every failure branch is exercised
//              deterministically without touching real paths.
//
// The store is not thread-safe as an object; each thread/process uses its
// own instance and the on-disk lock serializes read/modify/write cycles.

#pragma once

#include "settings/flat_json.h"
#include "settings/settings_roots.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace files::settings {

constexpr int kCurrentSchemaVersion = 1;
constexpr char kSchemaVersionKey[] = "$schemaVersion";

enum class SettingsErrorKind {
    None,
    InvalidRoots,          // SettingsRoots failed validation
    DirectoryUnavailable,  // could not create/open the store directory
    ReadFailed,            // existing file could not be read (not "missing")
    ParseError,            // malformed JSON
    NonObjectRoot,         // valid JSON but not an object
    InvalidSchemaVersion,  // $schemaVersion present but not a non-negative int
    UnsupportedNewerSchema,// $schemaVersion > kCurrentSchemaVersion
    BackupFailed,          // could not preserve the corrupt/pre-migration copy
    ReadOnly,              // write refused: newer schema or failed backup
    LockTimeout,           // another process/thread held the lock too long
    LockFailed,            // lock file could not be created
    TempCreateFailed,      // O_EXCL|O_NOFOLLOW sibling temp could not be made
    WriteFailed,
    FsyncFailed,
    RenameFailed,
    DirectoryFsyncFailed
};

QString settingsErrorKindName(SettingsErrorKind kind);

struct SettingsDiagnostic {
    SettingsErrorKind kind = SettingsErrorKind::None;
    int errnoValue = 0;
    qint64 offset = -1;      // byte offset for parse errors, else -1
    QString storePath;
    QString backupPath;      // set when a backup was created
    QString message;
    QString recoveryAction;  // what the caller/user can do

    bool isError() const { return kind != SettingsErrorKind::None; }
};

enum class ReadStatus {
    Default,       // key absent: the supplied default was returned
    Stored,        // value decoded from the file
    TypeMismatch   // key present but not decodable as the requested type
};

template <typename T>
struct SettingsRead {
    T value{};
    ReadStatus status = ReadStatus::Default;
    QString message;  // non-empty on TypeMismatch

    bool isStored() const { return status == ReadStatus::Stored; }
    bool isMismatch() const { return status == ReadStatus::TypeMismatch; }
};

// Stages at which a FailureHook may inject an errno (returns 0 for "proceed").
enum class WriteStage {
    EnsureDirectory,
    Lock,
    ReadForMerge,
    CreateTemp,
    Write,
    FsyncFile,
    Rename,
    FsyncDirectory,
    BackupCreate,
    BackupWrite,
    BackupFsync
};

enum class SettingsStoreArea {
    Config, // <XDG_CONFIG_HOME>/files/<name>
    Data    // <XDG_DATA_HOME>/files/<name>
};

QString writeStageName(WriteStage stage);

using FailureHook = std::function<int(WriteStage stage)>;

struct SettingsStoreOptions {
    int lockTimeoutMs = 5000;            // bounded; the reference used 5 s
    FailureHook failureHook;             // tests only
};

enum class LoadState {
    NotLoaded,
    Loaded,            // file parsed, members available
    Missing,           // no file: defaults only, first flush creates it
    Recovered,         // corrupt file backed up; defaults in memory
    ReadOnlyRecovery,  // corrupt file could NOT be backed up: no writes
    ReadOnlyNewer,     // newer schema: file preserved, no writes
    ReadOnlyUnreadable // existing file cannot be read (EACCES, EIO, ...): no writes
};

QString loadStateName(LoadState state);

struct FlushResult {
    // ok: the operation fully succeeded (including directory fsync).
    // wroteFile: the settings file was replaced. `ok == false &&
    // wroteFile == true` happens only for DirectoryFsyncFailed — the content
    // is in place but its durability is not guaranteed; never both false and
    // a damaged file.
    bool ok = false;
    bool wroteFile = false;
    SettingsDiagnostic error;
    QString backupPath;         // pre-migration backup, if one was created
};

class SettingsStore {
public:
    // `fileName` is a leaf inside `<configRoot>/files/` by default. The
    // SettingsStoreArea overload routes data-side stores through the same
    // lock/temp/fsync/rename/backup machinery under `<dataRoot>/files/`.
    // Nothing touches the disk until load().
    SettingsStore(const SettingsRoots &roots, const QString &fileName,
                  SettingsStoreOptions options = {});
    SettingsStore(const SettingsRoots &roots, const QString &fileName,
                  SettingsStoreArea area, SettingsStoreOptions options = {});

    const SettingsRoots &roots() const { return m_roots; }
    QString path() const { return m_path; }
    QString lockPath() const { return m_path + QStringLiteral(".lock"); }

    // Reads the on-disk file (or notes that it is missing). Always safe to
    // call again; pending in-memory changes survive a reload.
    SettingsDiagnostic load();
    LoadState loadState() const { return m_state; }
    bool isReadOnly() const;
    // On-disk schema version observed at load (0 for legacy, -1 if unknown).
    int diskSchemaVersion() const { return m_diskSchemaVersion; }
    const SettingsDiagnostic &lastDiagnostic() const { return m_lastDiagnostic; }

    // Typed reads: pending (unflushed) changes shadow the loaded values.
    SettingsRead<bool> getBool(const QString &key, bool defaultValue) const;
    SettingsRead<qint64> getInt(const QString &key, qint64 defaultValue) const;
    SettingsRead<quint64> getUInt(const QString &key, quint64 defaultValue) const;
    SettingsRead<double> getDouble(const QString &key, double defaultValue) const;
    SettingsRead<QString> getString(const QString &key, const QString &defaultValue) const;
    SettingsRead<QJsonArray> getArray(const QString &key, const QJsonArray &defaultValue) const;
    SettingsRead<QJsonObject> getObject(const QString &key, const QJsonObject &defaultValue) const;
    // Presence/opaque access (unknown keys, JSON null, enum integers, ...).
    bool contains(const QString &key) const;
    bool isNull(const QString &key) const;
    std::optional<JsonToken> rawValue(const QString &key) const;
    QStringList keys() const;  // effective keys, excluding $schemaVersion

    // Pending changes (nothing is written until flush()). Setting
    // $schemaVersion directly is rejected (returns false).
    bool setBool(const QString &key, bool value);
    bool setInt(const QString &key, qint64 value);
    bool setUInt(const QString &key, quint64 value);
    bool setDouble(const QString &key, double value);  // false if non-finite
    bool setString(const QString &key, const QString &value);
    bool setNull(const QString &key);
    bool setArray(const QString &key, const QJsonArray &value);
    bool setObject(const QString &key, const QJsonObject &value);
    bool setRaw(const QString &key, const JsonToken &value);
    bool remove(const QString &key);
    bool hasPendingChanges() const { return !m_pending.isEmpty(); }
    int pendingChangeCount() const { return m_pending.size(); }
    void discardPendingChanges();

    // Lock → re-read → merge pending on top → atomic replace → unlock.
    // Returns ok with wroteFile=false when nothing is pending and the file is
    // already current. On failure the pending changes are retained.
    FlushResult flush();

    // Explicit, backed-up migration: writes the current schema even with no
    // pending change (v0 file → `pre-v1` backup, then v1 file). No-op when the
    // file is already at kCurrentSchemaVersion.
    FlushResult migrateToCurrent();

    // Read-modify-write under the lock: the callback sees freshly re-read
    // values and may call set*/remove; the result is flushed before the lock
    // is released. This is the primitive for counters and other
    // concurrency-sensitive updates.
    FlushResult update(const std::function<void(SettingsStore &)> &mutate);

    // The merged object that flush() would write right now (for tests).
    FlatJsonObject effectiveObject() const;

private:
    struct DiskRead {
        bool exists = false;
        QByteArray bytes;
        FlatJsonObject object;
        int schemaVersion = 0;
        SettingsDiagnostic error;  // parse/schema/read failures
    };

    DiskRead readDisk() const;
    bool applyDiskRead(const DiskRead &read);
    SettingsDiagnostic ensureDirectories() const;
    SettingsDiagnostic writeBackup(const QByteArray &bytes, const QString &tag, QString *backupPath) const;
    SettingsDiagnostic atomicReplace(const QByteArray &bytes) const;
    FlushResult flushLocked(bool forceWrite, const std::function<void(SettingsStore &)> *mutate);
    FlatJsonObject merge(const FlatJsonObject &base) const;
    int injected(WriteStage stage) const;
    SettingsDiagnostic makeDiagnostic(SettingsErrorKind kind, int errnoValue, const QString &message,
                                      const QString &recovery) const;
    bool setToken(const QString &key, const JsonToken &value);

    SettingsRoots m_roots;
    QString m_fileName;
    QString m_directory;
    QString m_path;
    SettingsStoreOptions m_options;

    LoadState m_state = LoadState::NotLoaded;
    int m_diskSchemaVersion = -1;
    // A pending operation: a value to set, or (nullopt) a key to remove.
    struct PendingOp {
        QString key;
        std::optional<JsonToken> value;
    };
    const PendingOp *pendingFor(const QString &key) const;

    FlatJsonObject m_loaded;      // the on-disk object as last read
    QVector<PendingOp> m_pending; // ordered, at most one op per key
    SettingsDiagnostic m_lastDiagnostic;
    bool m_backupConfirmed = false;      // corrupt bytes safely preserved
    QByteArray m_backedUpBytes;          // what the confirmed backup holds
    QString m_backupPath;
};

} // namespace files::settings
