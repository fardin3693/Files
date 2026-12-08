// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 2 — safe file operations (copy, move/rename, trash, and
// explicit permanent delete) with structured results, conflict policies,
// between-item cancellation, and root containment guards.
//
// Reference basis:
//   - src/Files.App/Utils/Storage/Operations/IFilesystemOperations.cs
//   - src/Files.App/Utils/Storage/Operations/FilesystemOperations.cs
//   - src/Files.App/Utils/Storage/Operations/ShellFilesystemOperations.cs
//   - src/Files.App/Utils/Storage/Operations/FileOperationsHelpers.cs
//   - src/Files.App/Utils/Storage/Operations/FilesystemHelpers.cs
//   - src/Files.App/Data/Enums/FileNameConflictResolveOptionType.cs
//   - src/Files.App/Data/Enums/FilesystemOperationType.cs
//   - src/Files.App/Data/Items/ShellOperationResult.cs
//   - src/Files.App/Services/Storage/StorageTrashBinService.cs
//
// Key reference-to-Linux mappings and design rules (documented in full in
// docs/OMARCHY-FS-OPERATIONS-SLICE.md):
//
//   1. Never silently overwrite. In the reference, UI conflict resolution
//      (`FilesystemHelpers.GetCollisions`) computes a per-item
//      `FileNameConflictResolveOptionType` (`None`, `Skip`, `ReplaceExisting`,
//      `GenerateNewName`) before passing items to the copy/move engine. In this
//      foundation layer (no UI), `ConflictPolicy::Fail` is the default: any
//      collision returns a typed `ConflictKind` (`DestinationExists`,
//      `SameItem`, `TypeMismatch`, `DestinationInsideSource`) without touching
//      existing files. `Skip`, `Overwrite`, and `Rename` are explicit caller
//      choices.
//   2. Rename-on-conflict naming matches `FileOperationsHelpers.GetIncrementalName`
//      ("stem (2).ext", "stem (3).ext", ...; a leading dot alone is not treated
//      as an extension, matching Module 3's extension rule).
//   3. Symlinks are operated on as symlinks (`lstat` / `readlink` / `symlink` /
//      `unlink`), never dereferenced during copy, move, or recursive delete:
//      copying a symlink recreates the link target string (even if broken), and
//      deleting a symlink-to-directory unlinks the link without descending into
//      the target directory.
//   4. Move uses `renameat2(..., RENAME_NOREPLACE)` / `rename(2)` when source
//      and destination share a filesystem (`MoveMethod::AtomicRename`), and
//      falls back to copy-then-delete on `EXDEV` (`MoveMethod::CopyAndDelete`),
//      reporting which path was taken. If the fallback copy or cleanup fails or
//      is cancelled, the source is never deleted.
//   5. Trash (`trashItems`) and permanent delete (`deleteItemsPermanently`) are
//      separate, explicitly named entry points. If `QFile::moveToTrash` is
//      unavailable or fails (including cross-device refusal or a missing trash
//      directory — guarding against Qt's QTBUG empty-`QDir("")` pitfall where
//      `freeDesktopTrashLocation()` returning `""` would resolve to `"."`),
//      `trashItems` reports the failure and leaves the source untouched. It
//      NEVER falls back to permanent deletion.
//   6. Containment guard: when `OperationOptions::sandboxRoot` is non-empty,
//      every source and destination must canonically resolve inside that root
//      (`isCanonicalPathInside`), and no symlink inside a copied/moved tree may
//      escape it. Empty `sandboxRoot` is rejected unless `allowUnboundedPaths`
//      is explicitly set, preventing accidental unsandboxed writes.
//   7. Cancellation is checked between items (both top-level batch items and
//      recursive child entries). Partial files written when an error occurs are
//      unlinked; the returned `OperationResult` and `ItemResult` record exact
//      tree state (`completedPaths`, `createdDirectories`, `partialCleanup`,
//      per-item `Outcome`). No bare booleans.

#pragma once

#include "entry_metadata.h"
#include "path_semantics.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

namespace files::fs {

// Mirrors the reference's `FileNameConflictResolveOptionType`, with `Fail`
// (`None` in the reference's dialog model) as the safe default so no caller can
// overwrite by omission.
enum class ConflictPolicy {
    Fail,      // Default: return a typed conflict and leave destination intact
    Skip,      // Leave destination intact; record Outcome::SkippedConflict
    Overwrite, // Replace compatible destination (never file<->non-empty-dir mismatch)
    Rename     // Generate "name (2).ext", "name (3).ext", ... in destination parent
};

// Classifies why a destination conflicted with a source.
enum class ConflictKind {
    None,
    SameItem,               // Source and resolved destination are the same path
    DestinationExists,      // Destination already exists with compatible entry kind
    TypeMismatch,           // File vs existing directory, or directory vs existing file
    DestinationInsideSource // Copying or moving a directory into itself or a child
};

// Reports how a move item was executed.
enum class MoveMethod {
    None,
    AtomicRename, // Kernel renameat2/rename on the same filesystem
    CopyAndDelete // EXDEV fallback: recursive/stream copy followed by source removal
};

// Describes any cleanup performed after an interrupted or failed item write.
enum class PartialCleanupState {
    NotApplicable,         // Item completed, skipped, or failed before writing
    PartialOutputRemoved,  // Partially written destination file was unlinked cleanly
    CompletedChildrenKept, // Directory tree stopped mid-way; completed children remain
    CleanupFailed          // Attempted to remove partial output, but unlink failed
};

// cancellation check invoked before each top-level item and before each
// recursive entry/chunk. Returning true stops further work cleanly.
struct OperationControl {
    const std::atomic<bool> *cancelFlag = nullptr;
    std::function<bool()> shouldCancel;

    bool isCancelled() const
    {
        if (cancelFlag && cancelFlag->load())
            return true;
        if (shouldCancel && shouldCancel())
            return true;
        return false;
    }
};

// Shared options for copy, move, rename, trash, and permanent delete.
struct OperationOptions {
    // Caller-supplied root directory. Every source and destination must resolve
    // canonically inside `sandboxRoot` (component-boundary check via
    // `isCanonicalPathInside`, rejecting `..` escapes and symlinks whose parent
    // or target escapes the root).
    QString sandboxRoot;

    // Must be set to true only when a caller intentionally operates without a
    // `sandboxRoot`. Keeping `false` as default makes forgetting `sandboxRoot`
    // fail closed (`ContainmentViolation`) instead of writing anywhere.
    bool allowUnboundedPaths = false;

    ConflictPolicy conflictPolicy = ConflictPolicy::Fail;
    OperationControl control;
};

// One source -> destination pair for batch copy or move.
//
// Destination resolution rules:
//   - Copy: if `destinationPath` names an existing directory (and `targetIsDirectory`
//     is true, see below), the item is placed inside it as
//     `joinPath(destinationPath, baseName(sourcePath))`, unless `source` is a
//     directory and `ConflictPolicy` is `Overwrite`/`Fail`/`Skip`/`Rename` on an
//     explicit target path. To keep caller intent unambiguous, `copyItems` and
//     `moveItems` offer both explicit-target (`CopyRequest`) and into-directory
//     helpers (`copyIntoDirectory`, `moveIntoDirectory`). When `intoExistingDirectory`
//     is true, an existing directory at `destinationPath` receives `baseName(source)`
//     as a child; when false, `destinationPath` is the exact target path.
struct TransferRequest {
    QString sourcePath;
    QString destinationPath;
    bool intoExistingDirectory = true;
};

// Per-item outcome in a batch or single-item operation.
struct ItemResult {
    enum class Outcome {
        Succeeded,            // Operation completed for this item
        SkippedConflict,      // Destination existed and ConflictPolicy::Skip was chosen
        ConflictAborted,      // Conflict reported under Fail, or unresolvable TypeMismatch
        ContainmentViolation, // Source or destination escaped `sandboxRoot`
        TrashUnavailable,     // Trash backend unavailable or refused (source untouched)
        Cancelled,            // Stopped before or during this item; see tree-state fields
        Failed                // Filesystem error; see `error` (EntryError::Kind + errno)
    };

    QString sourcePath;          // Normalized requested source path
    QString destinationPath;     // Final destination path (or trash path when trashed)
    Outcome outcome = Outcome::Failed;
    ConflictKind conflict = ConflictKind::None;
    MoveMethod moveMethod = MoveMethod::None;
    EntryError error;            // Reuses slice 1's taxonomy (NotFound, PermissionDenied, ...)

    // Exact tree-state accounting (populated especially for recursive trees,
    // partial failures, and mid-tree cancellation):
    QStringList completedPaths;     // Destination files/links created (or paths deleted)
    QStringList createdDirectories; // Destination directories created during this item
    QString partialPath;            // Path being written when failure/cancellation hit
    PartialCleanupState partialCleanup = PartialCleanupState::NotApplicable;
    EntryError cleanupError;        // Populated only when partialCleanup == CleanupFailed

    bool succeeded() const { return outcome == Outcome::Succeeded; }
};

// Structured batch result. A per-item failure never aborts remaining items in
// the batch; only cancellation stops subsequent items (recording them as
// `Outcome::Cancelled` so every input item is accounted for).
struct OperationResult {
    QVector<ItemResult> items;
    bool wasCancelled = false;

    int succeededCount = 0;
    int skippedCount = 0;
    int conflictCount = 0;
    int failedCount = 0;    // Includes Failed, ContainmentViolation, TrashUnavailable
    int cancelledCount = 0;

    bool allSucceeded() const
    {
        return !wasCancelled && failedCount == 0 && conflictCount == 0
               && cancelledCount == 0 && !items.isEmpty();
    }

    bool anyFailed() const { return failedCount > 0 || conflictCount > 0; }
};

// Generates the conflict-free sibling path that `ConflictPolicy::Rename` picks
// inside `parentDirectory` for `desiredName` ("name (2).ext", "name (3).ext",
// ...), matching `FileOperationsHelpers.GetIncrementalName` in the reference.
// Exposed for direct unit testing.
QString generateConflictRenamePath(const QString &parentDirectory, const QString &desiredName);

// Copy operations. Never overwrites silently; preserves symlinks as symlinks
// (never dereferences link targets into copies), preserves file permission bits
// and modification timestamps on copied files.
OperationResult copyItems(const QVector<TransferRequest> &requests,
                          const OperationOptions &options);
ItemResult copyItem(const QString &sourcePath,
                    const QString &destinationPath,
                    const OperationOptions &options,
                    bool intoExistingDirectory = true);

// Move and rename operations. Uses atomic `renameat2`/`rename(2)` on the same
// filesystem and falls back to copy-then-delete on `EXDEV`, recording which
// `MoveMethod` ran. Source is never removed unless the destination tree was
// completely written without error or cancellation.
OperationResult moveItems(const QVector<TransferRequest> &requests,
                          const OperationOptions &options);
ItemResult moveItem(const QString &sourcePath,
                    const QString &destinationPath,
                    const OperationOptions &options,
                    bool intoExistingDirectory = true);

// Renames one entry within its current parent directory (`newName` must be a
// single filename component with no '/' separator).
ItemResult renameItem(const QString &sourcePath,
                      const QString &newName,
                      const OperationOptions &options);

// Moves items to the freedesktop Trash via `QFile::moveToTrash` after verifying
// that a real writable trash target exists (guarding against Qt's empty-trash
// current-working-directory pitfall and cross-device silent failures).
// Standing project rule: if trash is unavailable or refuses an item, reports
// `Outcome::TrashUnavailable` (or `Failed` with errno) and NEVER deletes the
// item permanently.
OperationResult trashItems(const QStringList &sourcePaths,
                           const OperationOptions &options);
ItemResult trashItem(const QString &sourcePath,
                     const OperationOptions &options);

// Permanently deletes files, symlinks, and directory trees (recursive `unlink`
// + `rmdir`, never following symlinks into target directories). Separate entry
// point by design — never called by `trashItems` or `trashItem`.
OperationResult deleteItemsPermanently(const QStringList &sourcePaths,
                                       const OperationOptions &options);
ItemResult deleteItemPermanently(const QString &sourcePath,
                                 const OperationOptions &options);

} // namespace files::fs
