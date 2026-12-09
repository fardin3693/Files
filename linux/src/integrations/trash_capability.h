// Copyright (c) Files Community. Licensed under the MIT License.
// Read-only freedesktop Trash capability inspection; no ambient XDG or mounts.
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>
#include <QtGlobal>

namespace files::integrations {

enum class TrashIssue {
    InvalidInput, Missing, NotDirectory, Symlink, PermissionDenied, Io,
    WrongOwner, UnsafePermissions, MissingStickyBit, ReadOnly, Full,
    CrossDevice, StorageUnknown, FsckUnavailable, InvalidInfo
};
struct TrashDiagnostic {
    TrashIssue issue;
    QString path;
    QString detail;
    int error = 0;
};
enum class TrashState { Available, Missing, Unavailable };
struct TrashLocation {
    QString path;
    TrashState state = TrashState::Unavailable;
    // Missing paths are never created; potential creation is only a hint.
    bool creationCandidate = false;
    QVector<TrashDiagnostic> diagnostics;
};
enum class Knowledge { Unknown, No, Yes };
struct StorageFacts {
    Knowledge readOnly = Knowledge::Unknown;
    Knowledge full = Knowledge::Unknown;
    Knowledge fsckCapable = Knowledge::Unknown;
};
struct TrashItem {
    // Lexical path only. The module never reads the source or probes mounts.
    QString path;
    QString topDirectory;
    Knowledge sameDeviceAsHome = Knowledge::Unknown;
    StorageFacts sourceStorage;
    StorageFacts homeStorage;
};
struct TrashItemReport {
    QString path;
    TrashLocation home;
    TrashLocation shared;
    TrashLocation privateRoot;
    QVector<TrashDiagnostic> diagnostics;
};
struct TrashRequest {
    QString dataRoot; // absolute injected XDG data root; no fallback to HOME
    quint32 uid;      // current caller's numeric uid
    QVector<TrashItem> items;
};
struct TrashReport {
    TrashLocation home;
    QVector<TrashItemReport> items;
};
TrashReport inspectTrash(const TrashRequest &request);

// Validates one existing info/<name>.trashinfo inside the injected Trash root.
// The caller supplies a single stored filename, never a path. No files/ entry
// is opened. Original bytes are returned for display only, never for restore.
struct TrashInfoResult {
    bool valid = false;
    QByteArray originalPath;
    QString deletionDate;
    QVector<TrashDiagnostic> diagnostics;
};
TrashInfoResult readTrashInfo(const QString &trashRoot, const QString &storedName);

} // namespace files::integrations
