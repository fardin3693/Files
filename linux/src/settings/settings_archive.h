// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 5, slice 4 — archive boundary and pure import mapping.
// ZIP bytes are parsed by libarchive; member names are never extraction paths.

#pragma once

#include "settings/flat_json.h"

#include <QByteArray>
#include <QHash>
#include <QStringList>
#include <QVector>

#include <optional>

namespace files::settings {

struct ArchiveLimits {
    qint64 maxArchiveBytes = 20 * 1024 * 1024;
    qint64 maxMemberBytes = 8 * 1024 * 1024;
    qint64 maxTotalMemberBytes = 16 * 1024 * 1024;
    int maxMembers = 64;
    qint64 maxThemeAssetBytes = 2 * 1024 * 1024;
};

struct ArchiveMember {
    QString name;
    QByteArray bytes;
};

struct ArchiveReadResult {
    bool ok = false;
    bool legacyWithoutManifest = false;
    QVector<ArchiveMember> members;
    QByteArray zipBytes; // populated only by writeSettingsArchive()
    QString error;
};

struct ThemeAsset {
    QString archiveName; // themes/<theme-id>/<asset-name>
    QByteArray bytes;
};

struct ArchiveExportOptions {
    QString appVersion;
    bool includePinnedFolders = false;
    QByteArray pinnedFoldersJson;
    QVector<ThemeAsset> selectedThemeAssets;
    ArchiveLimits limits;
};

struct ImportPlan {
    bool ok = false;
    FlatJsonObject userSettings;
    QVector<JsonToken> tagDefinitions;
    QVector<JsonToken> taggedFileRows; // exact source rows, including FRN and unknown values
    QVector<JsonToken> importableTagAssociations; // safe absolute-path records for FileTagAssociationStore
    QVector<JsonToken> layoutRows; // exact source rows, including Windows IDs and unknown values
    QVector<JsonToken> importableLayoutEntries; // normalized Linux-path entries for LayoutPreferencesStore
    std::optional<JsonToken> pinnedFolders;
    QVector<ArchiveMember> themeAssets;
    QHash<QString, FlatJsonObject> rawObjectDocuments; // full objects, including unknown members
    QStringList diagnostics;
    QString error;
};

// Accepts a strict legacy allowlist (the four Windows names, without a
// manifest) or a version-1 Files manifest. No member is ever extracted.
ArchiveReadResult readSettingsArchive(const QByteArray &zipBytes,
                                      const ArchiveLimits &limits = {});

// Produces a ZIP with a v1 manifest. user_settings.json is raw JSON and is
// copied with its number lexemes intact, except for the reference-defined
// six history/session keys that are excluded by default.
ArchiveReadResult writeSettingsArchive(const QVector<ArchiveMember> &members,
                                       const ArchiveExportOptions &options);

// Parses all supported JSON members and applies only deterministic legacy
// key transforms. It has no filesystem or store side effects.
ImportPlan makeImportPlan(const ArchiveReadResult &archive);

} // namespace files::settings
