// Copyright (c) Files Community. Licensed under the MIT License.
// Advisory, read-only thumbnail cache layout inspection; no ambient state.
#pragma once

#include <QString>
#include <QVector>

namespace files::integrations {

enum class ThumbnailServiceObservation { Unknown, Available, Unavailable };
enum class ThumbnailAccess { Unknown, Yes, No };
enum class ThumbnailLocationState { NotChecked, Missing, Present, Unavailable };
enum class ThumbnailIssue { InvalidPath, Missing, NotDirectory, Symlink, PermissionDenied, Io };
struct ThumbnailDiagnostic {
    ThumbnailIssue issue;
    QString path;
    QString detail;
    int error = 0;
};
struct ThumbnailLocation {
    QString path;
    ThumbnailLocationState state = ThumbnailLocationState::NotChecked;
    // Effective-process access checks on this directory; not a write probe.
    ThumbnailAccess read = ThumbnailAccess::Unknown;
    ThumbnailAccess search = ThumbnailAccess::Unknown;
    ThumbnailAccess write = ThumbnailAccess::Unknown;
    QVector<ThumbnailDiagnostic> diagnostics;
};
struct ThumbnailReport {
    // Caller-supplied claim, never independently verified.
    ThumbnailServiceObservation service = ThumbnailServiceObservation::Unknown;
    bool serviceObservationValid = true; // invalid enum input is reduced to unknown
    ThumbnailLocation cacheRoot;
    ThumbnailLocation thumbnails;
    ThumbnailLocation normal;
    ThumbnailLocation large;
    ThumbnailLocation xLarge;
    ThumbnailLocation xxLarge;
    ThumbnailLocation fail; // failure records, never successful thumbnails
    // No item lookup or image/metadata validation was performed. A caller may
    // use an icon-only fallback, but must not infer item/service absence.
    enum class ItemStatus { Unknown } itemStatus = ItemStatus::Unknown;
    enum class Fallback { IconOnlyThumbnailUnverified } fallback = Fallback::IconOnlyThumbnailUnverified;
};

// cacheRoot is the injected XDG cache home itself, not its thumbnails child.
// Rejects symlink components and non-clean, overlong, or non-absolute paths.
// Results are snapshots, never authorization for a future operation.
ThumbnailReport inspectThumbnailCapability(const QString &cacheRoot,
                                             ThumbnailServiceObservation service);
} // namespace files::integrations
