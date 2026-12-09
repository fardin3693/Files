// Copyright (c) Files Community. Licensed under the MIT License.
//
// Durable roll-forward coordinator for a fully validated archive import.
// Call recovery before constructing consumers of the affected stores.

#pragma once

#include "settings/settings_archive.h"
#include "settings/settings_store.h"

#include <functional>

namespace files::settings {

enum class ArchiveImportStage { AfterBackups, AfterJournal, AfterStoreWrite };

struct ArchiveImportOptions {
    SettingsStoreOptions storeOptions;
    // Deterministic interruption hook used by fixture tests. Returning true
    // leaves the journal/staged ZIP for the next recovery pass.
    std::function<bool(ArchiveImportStage stage, int completedStoreWrites)> interrupt;
};

struct ArchiveImportResult {
    bool ok = false;
    bool recoveryRequired = false;
    QString transactionId;
    QString error;
    QStringList committedStores;
    QStringList backupPaths;
    QStringList diagnostics;
};

// Imports only after every archive member has passed archive and JSON
// validation. Default behavior merges represented keys/records; no replace
// mode is exposed. Store commit order is stable and every JSON write goes
// through SettingsStore.
ArchiveImportResult importSettingsArchive(const SettingsRoots &roots,
                                          const ArchiveReadResult &archive,
                                          ArchiveImportOptions options = {});

// Deterministically roll forward all journaled imports. Invoke before reading
// affected stores at startup. Completed transactions retain pre-import backups.
QVector<ArchiveImportResult> recoverSettingsArchiveTransactions(
    const SettingsRoots &roots, ArchiveImportOptions options = {});

} // namespace files::settings
