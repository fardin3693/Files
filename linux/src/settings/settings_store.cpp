// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/settings_store.h"

#include <QDateTime>
#include <QFile>
#include <QLockFile>
#include <QStringList>
#include <QRandomGenerator>

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace files::settings {

namespace {

const QString &schemaKey()
{
    static const QString key = QString::fromLatin1(kSchemaVersionKey);
    return key;
}

QString errnoText(int errnoValue)
{
    return errnoValue == 0 ? QString() : QString::fromLocal8Bit(std::strerror(errnoValue));
}

// Open an absolute directory one component at a time. O_NOFOLLOW on each
// openat prevents a store-controlled config/data path from traversing a
// symlink (including an existing intermediate component).
int openDirectoryNoFollow(const QString &path, int *error)
{
    if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null)) {
        *error = EINVAL;
        return -1;
    }
    int directoryFd = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directoryFd < 0) {
        *error = errno;
        return -1;
    }
    const QStringList components = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &component : components) {
        const QByteArray nativeComponent = QFile::encodeName(component);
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
    *error = 0;
    return directoryFd;
}

// mkdir -p with owner-only permissions (subject to umask), refusing to follow
// symlinks in every component. Existing ordinary directories are accepted
// whatever their mode; a non-directory in the way is an error.
int makeDirectoryTreeNoFollow(const QString &path)
{
    if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null))
        return EINVAL;
    int directoryFd = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directoryFd < 0)
        return errno;
    const QStringList components = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &component : components) {
        const QByteArray nativeComponent = QFile::encodeName(component);
        int nextFd = ::openat(directoryFd, nativeComponent.constData(),
                              O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (nextFd < 0 && errno == ENOENT) {
            if (::mkdirat(directoryFd, nativeComponent.constData(), 0700) != 0 && errno != EEXIST) {
                const int result = errno;
                ::close(directoryFd);
                return result;
            }
            nextFd = ::openat(directoryFd, nativeComponent.constData(),
                              O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        }
        if (nextFd < 0) {
            const int result = errno;
            ::close(directoryFd);
            return result;
        }
        ::close(directoryFd);
        directoryFd = nextFd;
    }
    ::close(directoryFd);
    return 0;
}

int writeAll(int fd, const QByteArray &bytes)
{
    const char *data = bytes.constData();
    qint64 remaining = bytes.size();
    while (remaining > 0) {
        const ssize_t written = ::write(fd, data, static_cast<size_t>(remaining));
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return errno;
        }
        if (written == 0)
            return EIO;
        data += written;
        remaining -= written;
    }
    return 0;
}

QString utcStamp()
{
    return QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'"));
}

bool isSafeLeafName(const QString &fileName)
{
    return !fileName.isEmpty() && fileName != QStringLiteral(".")
           && fileName != QStringLiteral("..") && !fileName.contains(QLatin1Char('/'))
           && !fileName.contains(QChar::Null);
}

// Parses the schema member. Returns false (with *version untouched) when the
// member is present but not a non-negative integer.
bool parseSchemaVersion(const FlatJsonObject &object, int *version)
{
    const JsonToken *token = object.find(schemaKey());
    if (!token) {
        *version = 0;
        return true;
    }
    bool ok = false;
    const qint64 value = token->toInt(&ok);
    if (!ok || value < 0 || value > 1000000)
        return false;
    *version = static_cast<int>(value);
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Names for diagnostics
// ---------------------------------------------------------------------------

QString settingsErrorKindName(SettingsErrorKind kind)
{
    switch (kind) {
    case SettingsErrorKind::None: return QStringLiteral("None");
    case SettingsErrorKind::InvalidRoots: return QStringLiteral("InvalidRoots");
    case SettingsErrorKind::DirectoryUnavailable: return QStringLiteral("DirectoryUnavailable");
    case SettingsErrorKind::ReadFailed: return QStringLiteral("ReadFailed");
    case SettingsErrorKind::ParseError: return QStringLiteral("ParseError");
    case SettingsErrorKind::NonObjectRoot: return QStringLiteral("NonObjectRoot");
    case SettingsErrorKind::InvalidSchemaVersion: return QStringLiteral("InvalidSchemaVersion");
    case SettingsErrorKind::UnsupportedNewerSchema: return QStringLiteral("UnsupportedNewerSchema");
    case SettingsErrorKind::BackupFailed: return QStringLiteral("BackupFailed");
    case SettingsErrorKind::ReadOnly: return QStringLiteral("ReadOnly");
    case SettingsErrorKind::LockTimeout: return QStringLiteral("LockTimeout");
    case SettingsErrorKind::LockFailed: return QStringLiteral("LockFailed");
    case SettingsErrorKind::TempCreateFailed: return QStringLiteral("TempCreateFailed");
    case SettingsErrorKind::WriteFailed: return QStringLiteral("WriteFailed");
    case SettingsErrorKind::FsyncFailed: return QStringLiteral("FsyncFailed");
    case SettingsErrorKind::RenameFailed: return QStringLiteral("RenameFailed");
    case SettingsErrorKind::DirectoryFsyncFailed: return QStringLiteral("DirectoryFsyncFailed");
    }
    return QStringLiteral("Unknown");
}

QString writeStageName(WriteStage stage)
{
    switch (stage) {
    case WriteStage::EnsureDirectory: return QStringLiteral("EnsureDirectory");
    case WriteStage::Lock: return QStringLiteral("Lock");
    case WriteStage::ReadForMerge: return QStringLiteral("ReadForMerge");
    case WriteStage::CreateTemp: return QStringLiteral("CreateTemp");
    case WriteStage::Write: return QStringLiteral("Write");
    case WriteStage::FsyncFile: return QStringLiteral("FsyncFile");
    case WriteStage::Rename: return QStringLiteral("Rename");
    case WriteStage::FsyncDirectory: return QStringLiteral("FsyncDirectory");
    case WriteStage::BackupCreate: return QStringLiteral("BackupCreate");
    case WriteStage::BackupWrite: return QStringLiteral("BackupWrite");
    case WriteStage::BackupFsync: return QStringLiteral("BackupFsync");
    }
    return QStringLiteral("Unknown");
}

QString loadStateName(LoadState state)
{
    switch (state) {
    case LoadState::NotLoaded: return QStringLiteral("NotLoaded");
    case LoadState::Loaded: return QStringLiteral("Loaded");
    case LoadState::Missing: return QStringLiteral("Missing");
    case LoadState::Recovered: return QStringLiteral("Recovered");
    case LoadState::ReadOnlyRecovery: return QStringLiteral("ReadOnlyRecovery");
    case LoadState::ReadOnlyNewer: return QStringLiteral("ReadOnlyNewer");
    case LoadState::ReadOnlyUnreadable: return QStringLiteral("ReadOnlyUnreadable");
    }
    return QStringLiteral("Unknown");
}

// ---------------------------------------------------------------------------
// Construction and diagnostics
// ---------------------------------------------------------------------------

SettingsStore::SettingsStore(const SettingsRoots &roots, const QString &fileName,
                             SettingsStoreOptions options)
    : SettingsStore(roots, fileName, SettingsStoreArea::Config, std::move(options))
{
}

SettingsStore::SettingsStore(const SettingsRoots &roots, const QString &fileName,
                             SettingsStoreArea area, SettingsStoreOptions options)
    : m_roots(roots)
    , m_fileName(fileName)
    , m_directory(area == SettingsStoreArea::Data ? roots.appDataDir() : roots.appConfigDir())
    , m_path(m_directory + QLatin1Char('/') + fileName)
    , m_options(std::move(options))
{
}

int SettingsStore::injected(WriteStage stage) const
{
    return m_options.failureHook ? m_options.failureHook(stage) : 0;
}

SettingsDiagnostic SettingsStore::makeDiagnostic(SettingsErrorKind kind, int errnoValue,
                                                 const QString &message,
                                                 const QString &recovery) const
{
    SettingsDiagnostic diagnostic;
    diagnostic.kind = kind;
    diagnostic.errnoValue = errnoValue;
    diagnostic.storePath = m_path;
    diagnostic.message = message;
    if (errnoValue != 0)
        diagnostic.message += QStringLiteral(" (") + errnoText(errnoValue) + QLatin1Char(')');
    diagnostic.recoveryAction = recovery;
    return diagnostic;
}

bool SettingsStore::isReadOnly() const
{
    return m_state == LoadState::ReadOnlyRecovery || m_state == LoadState::ReadOnlyNewer
           || m_state == LoadState::ReadOnlyUnreadable;
}

// ---------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------

SettingsStore::DiskRead SettingsStore::readDisk() const
{
    DiskRead read;
    if (!m_roots.isValid() || !isSafeLeafName(m_fileName)) {
        read.error = makeDiagnostic(SettingsErrorKind::InvalidRoots, 0,
                                    QStringLiteral("settings roots or store file name are invalid"),
                                    QStringLiteral("construct the store with explicitRoots() or a valid XDG environment and a leaf file name"));
        return read;
    }
    int directoryError = 0;
    const int directoryFd = openDirectoryNoFollow(m_directory, &directoryError);
    if (directoryFd < 0) {
        if (directoryError == ENOENT)
            return read; // no directory means the store is missing
        read.error = makeDiagnostic(SettingsErrorKind::ReadFailed, directoryError,
                                    QStringLiteral("cannot open settings directory without following symlinks"),
                                    QStringLiteral("fix the directory path or permissions; the store stays read-only"));
        return read;
    }
    const QByteArray nativeName = QFile::encodeName(m_fileName);
    // Settings are regular files. O_NONBLOCK prevents a malicious or
    // accidental FIFO at this path from hanging startup before fstat can
    // reject it; the flag has no effect on ordinary files.
    const int fd = ::openat(directoryFd, nativeName.constData(),
                            O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    const int openError = errno;
    ::close(directoryFd);
    if (fd < 0) {
        if (openError == ENOENT)
            return read; // missing is not an error
        read.error = makeDiagnostic(SettingsErrorKind::ReadFailed, openError,
                                    QStringLiteral("cannot open settings file without following symlinks"),
                                    QStringLiteral("fix the file's permissions or replace the symlink; the store stays read-only"));
        return read;
    }
    struct stat fileStatus {};
    if (::fstat(fd, &fileStatus) != 0) {
        const int statError = errno;
        ::close(fd);
        read.error = makeDiagnostic(SettingsErrorKind::ReadFailed, statError,
                                    QStringLiteral("cannot inspect settings file"),
                                    QStringLiteral("check the storage device; the store stays read-only"));
        return read;
    }
    if (!S_ISREG(fileStatus.st_mode)) {
        ::close(fd);
        read.error = makeDiagnostic(SettingsErrorKind::ReadFailed, EINVAL,
                                    QStringLiteral("settings path is not a regular file"),
                                    QStringLiteral("replace it with a regular JSON file; the store stays read-only"));
        return read;
    }
    read.exists = true;
    QByteArray bytes;
    char buffer[16384];
    for (;;) {
        const ssize_t got = ::read(fd, buffer, sizeof buffer);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            read.error = makeDiagnostic(SettingsErrorKind::ReadFailed, errno,
                                        QStringLiteral("cannot read settings file"),
                                        QStringLiteral("check the storage device; the store stays read-only"));
            ::close(fd);
            return read;
        }
        if (got == 0)
            break;
        bytes.append(buffer, static_cast<int>(got));
    }
    ::close(fd);
    read.bytes = bytes;

    // The reference treats a zero-length file as an empty object; so do we
    // (whitespace-only counts as empty too).
    if (bytes.trimmed().isEmpty()) {
        read.schemaVersion = 0;
        return read;
    }

    FlatJsonError parseError;
    read.object = FlatJsonObject::parse(bytes, &parseError);
    if (parseError.isError()) {
        const SettingsErrorKind kind = parseError.kind == FlatJsonErrorKind::NonObjectRoot
                                           ? SettingsErrorKind::NonObjectRoot
                                           : SettingsErrorKind::ParseError;
        read.error = makeDiagnostic(kind, 0,
                                    QStringLiteral("settings file is not a valid JSON object: ")
                                        + parseError.message,
                                    QStringLiteral("the corrupt bytes are preserved as a backup; defaults are used until a setting is changed"));
        read.error.offset = parseError.offset;
        return read;
    }
    if (!parseSchemaVersion(read.object, &read.schemaVersion)) {
        read.error = makeDiagnostic(SettingsErrorKind::InvalidSchemaVersion, 0,
                                    QStringLiteral("$schemaVersion is not a non-negative integer: ")
                                        + QString::fromUtf8(read.object.find(schemaKey())->raw),
                                    QStringLiteral("the file is preserved as a backup; the other members are kept and the version is rewritten on the next explicit change"));
        read.schemaVersion = -1;
        return read;
    }
    if (read.schemaVersion > kCurrentSchemaVersion) {
        read.error = makeDiagnostic(SettingsErrorKind::UnsupportedNewerSchema, 0,
                                    QStringLiteral("settings file declares schema version %1; this build supports %2")
                                        .arg(read.schemaVersion).arg(kCurrentSchemaVersion),
                                    QStringLiteral("the file is left untouched and the store is read-only; upgrade the application"));
    }
    return read;
}

bool SettingsStore::applyDiskRead(const DiskRead &read)
{
    m_lastDiagnostic = read.error;
    switch (read.error.kind) {
    case SettingsErrorKind::None:
        m_loaded = read.object;
        m_diskSchemaVersion = read.schemaVersion;
        m_state = read.exists ? LoadState::Loaded : LoadState::Missing;
        return true;

    case SettingsErrorKind::UnsupportedNewerSchema:
        m_loaded = read.object; // reads are still allowed
        m_diskSchemaVersion = read.schemaVersion;
        m_state = LoadState::ReadOnlyNewer;
        return false;

    case SettingsErrorKind::ParseError:
    case SettingsErrorKind::NonObjectRoot:
    case SettingsErrorKind::InvalidSchemaVersion: {
        // Keep whatever parsed (nothing for malformed JSON; the sibling
        // members for a bad version). Defaults fill in the rest.
        m_loaded = read.error.kind == SettingsErrorKind::InvalidSchemaVersion ? read.object
                                                                               : FlatJsonObject();
        m_loaded.remove(schemaKey());
        m_diskSchemaVersion = -1;
        if (m_backupConfirmed && m_backedUpBytes == read.bytes) {
            // Same corrupt bytes already preserved (e.g. load() then flush()).
            m_state = LoadState::Recovered;
            m_lastDiagnostic.backupPath = m_backupPath;
            return false;
        }
        QString backupPath;
        const SettingsDiagnostic backupError = writeBackup(read.bytes, QStringLiteral("corrupt"), &backupPath);
        if (backupError.isError()) {
            m_backupConfirmed = false;
            m_state = LoadState::ReadOnlyRecovery;
            m_lastDiagnostic = backupError;
            m_lastDiagnostic.offset = read.error.offset;
            m_lastDiagnostic.message = read.error.message + QStringLiteral("; additionally the backup failed: ")
                                       + backupError.message;
            m_lastDiagnostic.recoveryAction =
                QStringLiteral("the store is read-only to avoid overwriting the only copy; free space or fix permissions under ")
                + m_roots.backupsDir();
            return false;
        }
        m_backupConfirmed = true;
        m_backedUpBytes = read.bytes;
        m_backupPath = backupPath;
        m_state = LoadState::Recovered;
        m_lastDiagnostic.backupPath = backupPath;
        return false;
    }

    default:
        // ReadFailed / InvalidRoots: nothing trustworthy was read. Keep the
        // previous in-memory view but refuse to write over the unknown file.
        m_state = LoadState::ReadOnlyUnreadable;
        return false;
    }
}

SettingsDiagnostic SettingsStore::load()
{
    const DiskRead read = readDisk();
    applyDiskRead(read);
    return m_lastDiagnostic;
}

// ---------------------------------------------------------------------------
// Typed access
// ---------------------------------------------------------------------------

const SettingsStore::PendingOp *SettingsStore::pendingFor(const QString &key) const
{
    for (const PendingOp &op : m_pending) {
        if (op.key == key)
            return &op;
    }
    return nullptr;
}

std::optional<JsonToken> SettingsStore::rawValue(const QString &key) const
{
    if (const PendingOp *op = pendingFor(key))
        return op->value;
    if (const JsonToken *token = m_loaded.find(key))
        return *token;
    return std::nullopt;
}

bool SettingsStore::contains(const QString &key) const
{
    return rawValue(key).has_value();
}

bool SettingsStore::isNull(const QString &key) const
{
    const std::optional<JsonToken> token = rawValue(key);
    return token.has_value() && token->kind == JsonKind::Null;
}

QStringList SettingsStore::keys() const
{
    QStringList result;
    const FlatJsonObject effective = effectiveObject();
    for (const JsonMember &member : effective.members()) {
        if (member.key != schemaKey())
            result.append(member.key);
    }
    return result;
}

namespace {

template <typename T, typename Decode>
SettingsRead<T> typedRead(const std::optional<JsonToken> &token, const T &defaultValue,
                          const char *typeName, const QString &key, Decode decode)
{
    SettingsRead<T> result;
    result.value = defaultValue;
    if (!token.has_value()) {
        result.status = ReadStatus::Default;
        return result;
    }
    bool ok = false;
    T decoded = decode(*token, &ok);
    if (!ok) {
        result.status = ReadStatus::TypeMismatch;
        result.message = QStringLiteral("\"%1\" holds %2, not %3; returning the default and keeping the stored value")
                             .arg(key, QString::fromUtf8(token->raw.left(64)), QString::fromLatin1(typeName));
        return result;
    }
    result.status = ReadStatus::Stored;
    result.value = std::move(decoded);
    return result;
}

} // namespace

SettingsRead<bool> SettingsStore::getBool(const QString &key, bool defaultValue) const
{
    return typedRead<bool>(rawValue(key), defaultValue, "a boolean", key,
                           [](const JsonToken &t, bool *ok) { return t.toBool(ok); });
}

SettingsRead<qint64> SettingsStore::getInt(const QString &key, qint64 defaultValue) const
{
    return typedRead<qint64>(rawValue(key), defaultValue, "a signed integer", key,
                             [](const JsonToken &t, bool *ok) { return t.toInt(ok); });
}

SettingsRead<quint64> SettingsStore::getUInt(const QString &key, quint64 defaultValue) const
{
    return typedRead<quint64>(rawValue(key), defaultValue, "an unsigned integer", key,
                              [](const JsonToken &t, bool *ok) { return t.toUInt(ok); });
}

SettingsRead<double> SettingsStore::getDouble(const QString &key, double defaultValue) const
{
    return typedRead<double>(rawValue(key), defaultValue, "a number", key,
                             [](const JsonToken &t, bool *ok) { return t.toDouble(ok); });
}

SettingsRead<QString> SettingsStore::getString(const QString &key, const QString &defaultValue) const
{
    return typedRead<QString>(rawValue(key), defaultValue, "a string", key,
                              [](const JsonToken &t, bool *ok) { return t.toString(ok); });
}

SettingsRead<QJsonArray> SettingsStore::getArray(const QString &key, const QJsonArray &defaultValue) const
{
    return typedRead<QJsonArray>(rawValue(key), defaultValue, "an array", key,
                                 [](const JsonToken &t, bool *ok) { return t.toArray(ok); });
}

SettingsRead<QJsonObject> SettingsStore::getObject(const QString &key, const QJsonObject &defaultValue) const
{
    return typedRead<QJsonObject>(rawValue(key), defaultValue, "an object", key,
                                  [](const JsonToken &t, bool *ok) { return t.toObject(ok); });
}

// ---------------------------------------------------------------------------
// Pending changes
// ---------------------------------------------------------------------------

bool SettingsStore::setToken(const QString &key, const JsonToken &value)
{
    if (key.isEmpty() || key == schemaKey())
        return false;
    for (int i = 0; i < m_pending.size(); ++i) {
        if (m_pending[i].key == key) {
            m_pending.remove(i);
            break;
        }
    }
    m_pending.append(PendingOp{ key, value });
    return true;
}

bool SettingsStore::setBool(const QString &key, bool value) { return setToken(key, JsonToken::fromBool(value)); }
bool SettingsStore::setInt(const QString &key, qint64 value) { return setToken(key, JsonToken::fromInt(value)); }
bool SettingsStore::setUInt(const QString &key, quint64 value) { return setToken(key, JsonToken::fromUInt(value)); }
bool SettingsStore::setString(const QString &key, const QString &value) { return setToken(key, JsonToken::fromString(value)); }
bool SettingsStore::setNull(const QString &key) { return setToken(key, JsonToken::null()); }
bool SettingsStore::setArray(const QString &key, const QJsonArray &value) { return setToken(key, JsonToken::fromArray(value)); }
bool SettingsStore::setObject(const QString &key, const QJsonObject &value) { return setToken(key, JsonToken::fromObject(value)); }
bool SettingsStore::setRaw(const QString &key, const JsonToken &value)
{
    // Only accept tokens that are themselves valid JSON.
    const std::optional<JsonToken> validated = JsonToken::parse(value.raw);
    if (!validated.has_value())
        return false;
    return setToken(key, *validated);
}

bool SettingsStore::setDouble(const QString &key, double value)
{
    const std::optional<JsonToken> token = JsonToken::fromDouble(value);
    return token.has_value() && setToken(key, *token);
}

bool SettingsStore::remove(const QString &key)
{
    if (key.isEmpty() || key == schemaKey())
        return false;
    for (int i = 0; i < m_pending.size(); ++i) {
        if (m_pending[i].key == key) {
            m_pending.remove(i);
            break;
        }
    }
    m_pending.append(PendingOp{ key, std::nullopt });
    return true;
}

void SettingsStore::discardPendingChanges()
{
    m_pending.clear();
}

FlatJsonObject SettingsStore::merge(const FlatJsonObject &base) const
{
    FlatJsonObject merged = base;
    for (const PendingOp &op : m_pending) {
        if (op.value.has_value())
            merged.set(op.key, *op.value);
        else
            merged.remove(op.key);
    }
    merged.insertFront(schemaKey(), JsonToken::fromInt(kCurrentSchemaVersion));
    return merged;
}

FlatJsonObject SettingsStore::effectiveObject() const
{
    return merge(m_loaded);
}

// ---------------------------------------------------------------------------
// Durable writes
// ---------------------------------------------------------------------------

SettingsDiagnostic SettingsStore::ensureDirectories() const
{
    if (!m_roots.isValid()) {
        return makeDiagnostic(SettingsErrorKind::InvalidRoots, 0,
                              QStringLiteral("settings roots are not absolute paths"),
                              QStringLiteral("construct the store with explicitRoots() or a valid XDG environment"));
    }
    if (!isSafeLeafName(m_fileName)) {
        return makeDiagnostic(SettingsErrorKind::InvalidRoots, 0,
                              QStringLiteral("settings file name must be one safe path component"),
                              QStringLiteral("construct the store with a leaf file name"));
    }
    int result = injected(WriteStage::EnsureDirectory);
    if (result == 0)
        result = makeDirectoryTreeNoFollow(m_directory);
    if (result != 0) {
        return makeDiagnostic(SettingsErrorKind::DirectoryUnavailable, result,
                              QStringLiteral("cannot create settings directory without following symlinks: ") + m_directory,
                              QStringLiteral("check permissions and free space under the selected XDG root"));
    }
    return SettingsDiagnostic();
}

SettingsDiagnostic SettingsStore::writeBackup(const QByteArray &bytes, const QString &tag,
                                              QString *backupPath) const
{
    const QString directory = m_roots.backupsDir();
    int result = injected(WriteStage::EnsureDirectory);
    if (result == 0)
        result = makeDirectoryTreeNoFollow(directory);
    if (result != 0) {
        return makeDiagnostic(SettingsErrorKind::BackupFailed, result,
                              QStringLiteral("cannot create backup directory without following symlinks: ") + directory,
                              QStringLiteral("free space or fix permissions under the config root"));
    }

    int directoryFd = openDirectoryNoFollow(directory, &result);
    if (directoryFd < 0) {
        return makeDiagnostic(SettingsErrorKind::BackupFailed, result,
                              QStringLiteral("cannot open backup directory without following symlinks: ") + directory,
                              QStringLiteral("free space or fix permissions under the config root"));
    }

    const QString base = m_fileName + QLatin1Char('.') + tag + QLatin1Char('-') + utcStamp()
                         + QLatin1Char('-') + QString::number(static_cast<qint64>(::getpid()));
    int fd = -1;
    QString candidateName;
    result = injected(WriteStage::BackupCreate);
    if (result == 0) {
        for (int attempt = 0; attempt < 1000; ++attempt) {
            candidateName = attempt == 0 ? base + QStringLiteral(".bak")
                                         : base + QLatin1Char('-') + QString::number(attempt) + QStringLiteral(".bak");
            const QByteArray nativeName = QFile::encodeName(candidateName);
            fd = ::openat(directoryFd, nativeName.constData(),
                          O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (fd >= 0)
                break;
            if (errno != EEXIST) {
                result = errno;
                break;
            }
        }
        if (fd < 0 && result == 0)
            result = EEXIST;
    }
    if (result != 0) {
        ::close(directoryFd);
        return makeDiagnostic(SettingsErrorKind::BackupFailed, result,
                              QStringLiteral("cannot create backup file in ") + directory,
                              QStringLiteral("free space or fix permissions under the config root"));
    }

    result = injected(WriteStage::BackupWrite);
    if (result == 0)
        result = writeAll(fd, bytes);
    if (result == 0) {
        result = injected(WriteStage::BackupFsync);
        if (result == 0 && ::fsync(fd) != 0)
            result = errno;
    }
    if (::close(fd) != 0 && result == 0)
        result = errno;
    if (result == 0 && ::fsync(directoryFd) != 0)
        result = errno;
    if (result != 0) {
        const QByteArray nativeName = QFile::encodeName(candidateName);
        ::unlinkat(directoryFd, nativeName.constData(), 0);
        ::close(directoryFd);
        return makeDiagnostic(SettingsErrorKind::BackupFailed, result,
                              QStringLiteral("cannot write backup file ") + directory + QLatin1Char('/') + candidateName,
                              QStringLiteral("free space or fix permissions under the config root"));
    }
    ::close(directoryFd);
    if (backupPath)
        *backupPath = directory + QLatin1Char('/') + candidateName;
    return SettingsDiagnostic();
}

SettingsDiagnostic SettingsStore::atomicReplace(const QByteArray &bytes) const
{
    int openError = 0;
    const int directoryFd = openDirectoryNoFollow(m_directory, &openError);
    if (directoryFd < 0) {
        return makeDiagnostic(SettingsErrorKind::DirectoryUnavailable, openError,
                              QStringLiteral("cannot reopen settings directory without following symlinks"),
                              QStringLiteral("pending changes are retained; fix the directory path and retry"));
    }

    const QString tempName = m_fileName + QLatin1Char('.') + QString::number(static_cast<qint64>(::getpid()))
                             + QLatin1Char('.')
                             + QString::number(QRandomGenerator::global()->generate64(), 36)
                             + QStringLiteral(".tmp");
    const QString tempPath = m_directory + QLatin1Char('/') + tempName;
    const QByteArray nativeTempName = QFile::encodeName(tempName);
    const QByteArray nativeFileName = QFile::encodeName(m_fileName);

    int result = injected(WriteStage::CreateTemp);
    int fd = -1;
    if (result == 0) {
        fd = ::openat(directoryFd, nativeTempName.constData(),
                      O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0)
            result = errno;
    }
    if (result != 0) {
        ::close(directoryFd);
        return makeDiagnostic(SettingsErrorKind::TempCreateFailed, result,
                              QStringLiteral("cannot create temporary file ") + tempPath,
                              QStringLiteral("pending changes are retained; retry after fixing permissions or space"));
    }

    auto fail = [&](SettingsErrorKind kind, int errnoValue, const QString &message) {
        if (fd >= 0)
            ::close(fd);
        ::unlinkat(directoryFd, nativeTempName.constData(), 0);
        ::close(directoryFd);
        return makeDiagnostic(kind, errnoValue, message,
                              QStringLiteral("pending changes are retained and the previous file is intact; retry"));
    };

    result = injected(WriteStage::Write);
    if (result == 0)
        result = writeAll(fd, bytes);
    if (result != 0)
        return fail(SettingsErrorKind::WriteFailed, result, QStringLiteral("cannot write temporary file"));

    result = injected(WriteStage::FsyncFile);
    if (result == 0 && ::fsync(fd) != 0)
        result = errno;
    if (result != 0)
        return fail(SettingsErrorKind::FsyncFailed, result, QStringLiteral("cannot fsync temporary file"));

    if (::close(fd) != 0) {
        result = errno;
        fd = -1;
        return fail(SettingsErrorKind::WriteFailed, result, QStringLiteral("cannot close temporary file"));
    }
    fd = -1;

    result = injected(WriteStage::Rename);
    if (result == 0 && ::renameat(directoryFd, nativeTempName.constData(),
                                  directoryFd, nativeFileName.constData()) != 0)
        result = errno;
    if (result != 0)
        return fail(SettingsErrorKind::RenameFailed, result, QStringLiteral("cannot replace settings file"));

    result = injected(WriteStage::FsyncDirectory);
    if (result == 0 && ::fsync(directoryFd) != 0)
        result = errno;
    ::close(directoryFd);
    if (result != 0) {
        // The rename already happened; the data is correct but durability of
        // the directory entry is not guaranteed. Report it honestly without
        // pretending the write did not happen (the temp no longer exists).
        return makeDiagnostic(SettingsErrorKind::DirectoryFsyncFailed, result,
                              QStringLiteral("settings file replaced but the directory could not be fsynced"),
                              QStringLiteral("the new content is in place; a crash before the next successful fsync may revert it"));
    }
    return SettingsDiagnostic();
}

FlushResult SettingsStore::flushLocked(bool forceWrite,
                                       const std::function<void(SettingsStore &)> *mutate)
{
    FlushResult result;

    result.error = ensureDirectories();
    if (result.error.isError()) {
        m_lastDiagnostic = result.error;
        return result;
    }

    const int lockFailure = injected(WriteStage::Lock);
    QLockFile lock(lockPath());
    if (lockFailure != 0 || !lock.tryLock(m_options.lockTimeoutMs)) {
        const QLockFile::LockError lockError = lock.error();
        const bool timeout = lockFailure == ETIMEDOUT || lockFailure == EAGAIN
                             || (lockFailure == 0 && lockError == QLockFile::LockFailedError);
        result.error = makeDiagnostic(timeout ? SettingsErrorKind::LockTimeout : SettingsErrorKind::LockFailed,
                                      lockFailure,
                                      timeout ? QStringLiteral("another Files instance holds the settings lock")
                                              : QStringLiteral("cannot create the settings lock file ") + lockPath(),
                                      QStringLiteral("pending changes are retained; retry"));
        m_lastDiagnostic = result.error;
        return result;
    }

    // Re-read under the lock so concurrent writers' keys are merged, not
    // overwritten. Corruption introduced since load() is backed up here too.
    const int readFailure = injected(WriteStage::ReadForMerge);
    DiskRead read;
    if (readFailure != 0) {
        read.error = makeDiagnostic(SettingsErrorKind::ReadFailed, readFailure,
                                    QStringLiteral("cannot re-read settings file before merging"),
                                    QStringLiteral("pending changes are retained; retry"));
    } else {
        read = readDisk();
    }
    applyDiskRead(read);

    if (read.error.kind == SettingsErrorKind::ReadFailed || read.error.kind == SettingsErrorKind::InvalidRoots) {
        result.error = m_lastDiagnostic;
        return result;
    }
    if (isReadOnly()) {
        result.error = makeDiagnostic(SettingsErrorKind::ReadOnly, 0,
                                      QStringLiteral("settings store is read-only (") + loadStateName(m_state)
                                          + QStringLiteral("): ") + m_lastDiagnostic.message,
                                      m_lastDiagnostic.recoveryAction);
        m_lastDiagnostic = result.error;
        return result;
    }

    if (mutate)
        (*mutate)(*this);

    const bool fileCurrent = m_state == LoadState::Loaded && m_diskSchemaVersion == kCurrentSchemaVersion;
    if (!hasPendingChanges() && (!forceWrite || fileCurrent)) {
        result.ok = true;
        return result;
    }

    // Pre-migration backup of a legacy v0 file before its first v1 write.
    if (m_state == LoadState::Loaded && m_diskSchemaVersion < kCurrentSchemaVersion
        && !read.bytes.trimmed().isEmpty()) {
        QString backupPath;
        const SettingsDiagnostic backupError =
            writeBackup(read.bytes, QStringLiteral("pre-v%1").arg(kCurrentSchemaVersion), &backupPath);
        if (backupError.isError()) {
            result.error = backupError;
            result.error.recoveryAction = QStringLiteral("pending changes are retained; the legacy file is untouched");
            m_lastDiagnostic = result.error;
            return result;
        }
        result.backupPath = backupPath;
    }

    const FlatJsonObject merged = merge(m_loaded);
    const SettingsDiagnostic writeError = atomicReplace(merged.serialize());
    if (writeError.isError() && writeError.kind != SettingsErrorKind::DirectoryFsyncFailed) {
        result.error = writeError;
        m_lastDiagnostic = writeError;
        return result;
    }

    // The file is replaced: the pending changes are on disk. A failed
    // directory fsync is still reported as not-ok (durability unproven), but
    // the pending set is cleared because retrying would write identical data.
    m_loaded = merged;
    m_pending.clear();
    m_diskSchemaVersion = kCurrentSchemaVersion;
    m_state = LoadState::Loaded;
    m_backupConfirmed = false;
    m_backedUpBytes.clear();
    m_backupPath.clear();
    m_lastDiagnostic = writeError;
    result.ok = !writeError.isError();
    result.wroteFile = true;
    result.error = writeError;
    return result;
}

FlushResult SettingsStore::flush()
{
    return flushLocked(false, nullptr);
}

FlushResult SettingsStore::migrateToCurrent()
{
    return flushLocked(true, nullptr);
}

FlushResult SettingsStore::update(const std::function<void(SettingsStore &)> &mutate)
{
    return flushLocked(false, &mutate);
}

} // namespace files::settings
