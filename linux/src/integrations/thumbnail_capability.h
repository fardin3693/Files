// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 6, slice 3 — headless freedesktop thumbnail capability detection.
//
// What this module is: a read-only, detection-only boundary for the freedesktop
// Thumbnail Managing Standard (specification version 0.9.0, the current text at
// specifications.freedesktop.org/thumbnail/latest-single/, fetched 2026-12-09).
// It answers three questions without generating, decoding, or writing anything:
//
//   1. What does the caller-injected thumbnail cache root look like? Is it a
//      readable cache a thumbnail lookup could search, and could it also store
//      new thumbnails (or is only reading possible)?
//   2. What is the caller's *supplied* thumbnailer-service observation?
//      available / unavailable / unknown, reported as supplied, never verified.
//   3. Given those facts, what should a future consumer do for an item?
//      Use a cached thumbnail (only after a future PNG + `Thumb::URI`/
//      `Thumb::MTime` validation), use the icon-only fallback, or stay unknown?
//
// What this module is not:
//
//   - It never reads image bytes, never decodes PNGs, never generates or deletes
//     thumbnails, and never writes to the cache, a fixture, or anywhere else.
//   - It never launches a thumbnailer, helper, or process; it never installs,
//     fetches, or executes any content.
//   - It never connects to D-Bus and never treats a supplied service claim as a
//     verified live service. `org.freedesktop.thumbnails.Thumbnailer1` and the
//     Tumbler service are only *names* in advisory diagnostics.
//   - It never reads $HOME, $XDG_CACHE_HOME, or any ambient environment. The
//     cache root is an injected absolute path. Callers are expected to supply it
//     from `SettingsRoots`-style explicit resolution, the same boundary used by
//     the settings, MIME, and Trash boundaries.
//   - It does not wire the shell, add UI, or change MIME/Trash behavior. Its
//     results are a snapshot and advisory; they are never authorization for a
//     later read or write of the cache.
//
// Trust boundary (all inputs untrusted):
//
//   - The cache root must be a bounded, clean, absolute path. Set-but-relative,
//     empty, control-character, over-long, `..`, `.`-component, `.sh_thumbnails`
//     at the top, and non-UTF-8 paths are rejected with diagnostics.
//   - The root and the size buckets below it are walked with directory
//     descriptors and `openat(2)` + `O_NOFOLLOW`, exactly like the Trash
//     boundary: symlinked root components or symlinked buckets are refused, never
//     followed, so a lexical or symlink escape fails closed.
//   - A candidate file name is a strict freedesktop name: 32 lowercase hex
//     digits and a 64-bit `-<n>` suffix, one `.png` extension. (The specification
//     text names only the canonical 32-hex form; generators append an optional
//     64-bit number after a dash to avoid hash collisions, a de-facto extension
//     recorded in this slice's report.) Directory/file type, link count,
//     ownership-independent non-world-writability (the spec wants 0600/0700 but
//     only flags deviations here), and bounded size are *candidate* observations.
//     None of them makes a thumbnail valid: decoding and metadata validation are
//     future work, so a candidate is never reported as valid, fresh, decodable,
//     or displayable.
//   - `fail/` and `fail/<program>-<version>/` records are evidence that some
//     thumbnailer failed; they are never success evidence, and this module does
//     not infer that a failure applies to a specific caller program.
//   - Descriptor-relative checks narrow path races but do not freeze an
//     attacker-controlled cache. Results are snapshots, not a substitute for
//     atomic descriptor-relative mutation and revalidation by a future writer.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace files::integrations {

// ---------------------------------------------------------------------------
// Bounds (untrusted input)
// ---------------------------------------------------------------------------

inline constexpr int kMaxThumbnailRootBytes = 4096;     // one absolute cache root
inline constexpr int kMaxThumbnailNameBytes = 255;      // one cache entry name
inline constexpr qint64 kMaxThumbnailCandidateBytes = 16 * 1024 * 1024; // one PNG
inline constexpr int kMaxThumbnailDiagnostics = 256;    // one report
inline constexpr int kMaxThumbnailBuckets = 8;          // normal..xx-large + fail
inline constexpr int kMaxThumbnailFailPrograms = 64;    // fail/<program> dirs

// ---------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------

enum class ThumbnailIssue {
    InvalidInput,          // rejected injected path or service fact
    Missing,               // a required path does not exist
    NotDirectory,          // a required path exists but is not a directory
    NotAFile,              // a candidate exists but is not a regular file
    Symlink,               // symlink refused (root component or bucket/candidate)
    PermissionDenied,      // access(2)/open(2) denied for this process
    Io,                    // any other errno-level failure
    UnsafePermissions,     // group/world-writable directory or file (advisory)
    WrongOwner,            // directory not owned by the injected uid (advisory)
    TooLarge,              // candidate beyond the bounded size
    HardLink,              // candidate with more than one hard link
    ReadOnly,              // the cache filesystem reports read-only
    FailRecord,            // a fail/ record exists for some thumbnailer
    InvalidEntryName,      // malformed bucket/fail-program name
    InvalidRecord,         // malformed fail/<program> content (e.g. not a dir)
    NotVerifiable,         // service facts unverified/incomplete
    NotImplemented,        // PNG decode / metadata validation not in this slice
    Truncated,             // a bounded scan stopped early
};

struct ThumbnailDiagnostic {
    ThumbnailIssue issue = ThumbnailIssue::Io;
    QString path;          // injected or derived path the issue refers to
    QString detail;        // short human-readable reason
    int error = 0;         // errno when the issue maps to one, else 0
};

// ---------------------------------------------------------------------------
// Tri-state service observation
// ---------------------------------------------------------------------------

enum class ServiceObservation {
    Unknown = 0, // not supplied, or supplied without evidence
    Available,
    Unavailable,
};

enum class ServiceKind {
    ThumbnailService,    // org.freedesktop.thumbnails.Thumbnailer1 (D-Bus)
    ExternalThumbnailer, // e.g. Tumbler by another provider (no D-Bus check done)
};

struct ServiceFacts {
    // Defaults are Unknown: a caller that supplies nothing never receives an
    // implied "available". The module reports `observation` verbatim and labels
    // it as caller-supplied; it performs no independent verification.
    ServiceObservation observation = ServiceObservation::Unknown;
    ServiceKind kind = ServiceKind::ThumbnailService;
    QString evidence;    // optional, inert, caller-supplied text (bounded)
};

// ---------------------------------------------------------------------------
// Cache layout and states
// ---------------------------------------------------------------------------

// Injected failure seam. This module performs no mutation, so a "write denial"
// cannot be discovered by probe; tests therefore drive the capability branches
// deterministically through this seam instead of claiming an untested denial.
// Production callers leave it at `None`.
enum class ThumbnailFailureSeam {
    None = 0,
    WriteDenied, // report write capability as denied without probing
    Unsearchable, // report the root as not searchable/readable for this process
    StatIoError,  // report an injected I/O error instead of bucket/root metadata
};

enum class ThumbnailBucket {
    Normal = 0, // 128x128
    Large,      // 256x256
    XLarge,     // 512x512
    XXLarge,    // 1024x1024
    Fail,       // failure records; never a success cache
};

QString thumbnailBucketDirectoryName(ThumbnailBucket bucket);
QString thumbnailBucketDisplaySize(ThumbnailBucket bucket); // "128x128" etc.

enum class ThumbnailLocationState {
    // The bucket directory exists, is a real directory, is readable+searchable,
    // and the candidate check (when requested) did not refute it. This is a
    // *layout* observation only: it does not mean any candidate is valid.
    Present = 0,
    // The bucket does not exist yet. For a cache root this means the cache is
    // missing/not-yet-initialized, which is distinct from a definite failure.
    Missing,
    // The bucket is present but unusable for the requested purpose: not a
    // directory, a symlink, unreadable, inaccessible, or a candidate whose type
    // refutes it. Per-bucket diagnostics say which.
    Unusable,
};

struct ThumbnailCandidate {
    QString bucket;          // "normal", "large", ...
    QString relativePath;    // "<bucket>/<name>.png" — display/inspection data
    QString fileName;        // "<32 hex>.png"
    QStringList diagnostics; // why this candidate may not be usable
    bool regularFile = false;
    bool symlink = false;
    bool directory = false;
    bool singleLink = true;
    bool worldWritable = false;
    bool groupWritable = false;
    bool ownerMatchesUid = false;
    qint64 sizeBytes = -1;
};

struct ThumbnailLocation {
    ThumbnailBucket bucket = ThumbnailBucket::Normal;
    QString path;                               // absolute injected/derived path
    ThumbnailLocationState state = ThumbnailLocationState::Missing;
    bool exists = false;                        // lstat succeeded on the bucket
    bool isDirectory = false;
    bool isSymlink = false;
    bool readable = false;                      // R_OK|X_OK for this process
    bool searchable = false;                    // X_OK for this process
    bool writable = false;                      // W_OK for this process
    bool writableVerified = false;              // false => write capability denied without probing
    bool creatable = false;                     // missing bucket under a writable readable root (hint only)
    int entryCount = -1;                        // names seen, -1 when not scanned
    int pngCandidates = 0;                      // names matching the candidate grammar
    bool scanTruncated = false;
    bool fileNameListed = false;                // bucket listing included the candidate name
    ThumbnailCandidate candidate;               // filled only on the queried bucket
    QVector<ThumbnailDiagnostic> diagnostics;
};

struct FailEvidence {
    QString path;               // the fail/ or fail/<program>/ directory inspected
    QString programDirectory;   // sanitized name, or empty for the fail/ root
    int recordCount = -1;       // names seen, -1 when not scanned
    bool scanTruncated = false;
    QStringList diagnostics;
};

// ---------------------------------------------------------------------------
// Report
// ---------------------------------------------------------------------------

enum class ThumbnailAvailability {
    Unknown = 0,        // cannot tell: no injected root, incomplete facts, invalid input
    // The cache (or every size bucket) simply does not exist yet. This is not a
    // thumbnailer failure: it is the normal state before the first thumbnail is
    // ever generated. It has no usable cached thumbnail today.
    NotInitialized,
    ReadAvailable,      // the cache root is searchable; cached thumbnails *might* be read
    ReadWriteAvailable, // searchable and writable; generation *might* store thumbnails
    // A cache that exists but cannot be searched, or whose layout is structurally
    // broken (non-directory/symlinked buckets, permission denial). Deliberately
    // separate from NotInitialized.
    Unavailable,
};

enum class ThumbnailAdvice {
    UseCachedThumbnailOnly = 0, // a future lookup may inspect a validated candidate
    IconOnlyFallback,           // show the icon-only / "Thumbnail unavailable" state
    Unknown,                    // cannot decide yet
};

struct ThumbnailReport {
    QString cacheRoot;               // echoed normalized injected root ("" when rejected)
    ThumbnailAvailability availability = ThumbnailAvailability::Unknown;
    ThumbnailAdvice advice = ThumbnailAdvice::Unknown;
    bool serviceAvailable = false;   // supplied observation == Available
    ServiceObservation serviceObservation = ServiceObservation::Unknown;
    ServiceKind serviceKind = ServiceKind::ThumbnailService;
    bool serviceVerified = false;    // always false: no live-service verification
    bool generatedOrWrote = false;   // always false: this module never writes
    // Echo of an applied test seam (diagnostics only; production stays None).
    ThumbnailFailureSeam failureSeamApplied = ThumbnailFailureSeam::None;
    ThumbnailLocation star;          // root-level cache state (path = cache root)
    QVector<ThumbnailLocation> buckets;
    QVector<ThumbnailLocation> sharedRepositories; // .sh_thumbnails hints
    QVector<FailEvidence> failEvidence;
    QVector<ThumbnailDiagnostic> diagnostics;
    QStringList notes;               // bounded, human-readable caveats
    bool truncated = false;          // any bounded scan stopped early
};

struct ThumbnailCacheRequest {
    // Absolute injected cache root. The spec's default is
    // $XDG_CACHE_HOME/thumbnails (or $HOME/.cache/thumbnails); this module
    // neither resolves nor reads either variable.
    QString cacheRoot;
    // Optional uid for advisory ownership notes. Negative means "not supplied"
    // (no ownership diagnostics are produced).
    qint64 uid = -1;
    // Which buckets to scan for candidate names. Unknown bucket values are
    // ignored. `Fail` is always included as evidence, never as success cache.
    QVector<ThumbnailBucket> scanBuckets;
    // If non-empty, a single canonical candidate name to report on its bucket.
    // Must be a bare name (no '/'); an invalid name is an InvalidInput
    // diagnostic and is never turned into a path.
    QString candidateName;
    // Optional injected, caller-observed facts. Never treated as authoritative.
    ServiceFacts service;
    // Report `.sh_thumbnails` shared repositories under the injected root. The
    // spec keeps these read-only and relative to their directory, so this slice
    // only reports them as hints and never treats them as global cache.
    bool reportSharedRepositories = false;
    // Tests only. Never set by the shell; see ThumbnailFailureSeam.
    ThumbnailFailureSeam failureSeam = ThumbnailFailureSeam::None;
};

// Inspects the injected cache root and returns a snapshot report. Never creates,
// deletes, or writes anything; never decodes an image; never launches anything.
ThumbnailReport inspectThumbnailCache(const ThumbnailCacheRequest &request);

// ---------------------------------------------------------------------------
// Candidate name grammar (freedesktop cache file names)
// ---------------------------------------------------------------------------

enum class ThumbnailNameError {
    None = 0,
    Empty,
    AbsolutePath,       // contains '/'
    Traversal,          // "." or ".."
    NotPng,             // missing the single ".png" suffix
    BadHash,            // not 32 lowercase hex digits
    BadSuffix,          // '-' present but not a valid 64-bit number
    TooLong,            // beyond kMaxThumbnailNameBytes
};

// Validates one cache file name ("<32 lowercase hex>[ -<64-bit>].png").
// The grammar is intentionally stricter than the spec text: it accepts only the
// canonical lowercase hex form (MD5 output) and the de-facto `-<digits>`
// collision suffix, so a name can never escape a bucket or masquerade as
// something else. Returns ThumbnailNameError::None for an accepted name.
ThumbnailNameError validateThumbnailName(const QString &name,
                                         QString *normalized = nullptr,
                                         QString *diagnostic = nullptr);

// ---------------------------------------------------------------------------
// Advisory fallback surface (no presentation)
// ---------------------------------------------------------------------------

enum class ThumbnailFallbackKind {
    CachedCandidate = 0, // cache layout looks readable; validation still pending
    IconOnly,            // show icon-only ("Thumbnail unavailable") state
    Unknown,             // preserve unknown; do not claim an icon-only state
};

struct ThumbnailFallback {
    ThumbnailFallbackKind kind = ThumbnailFallbackKind::Unknown;
    bool imageContentDecoded = false;   // always false in this slice
    bool metadataVerified = false;      // always false in this slice
    QString reason;                    // short reason for diagnostics/logging
};

// Maps a report to the fallback a future presentation layer may render. It is
// intentionally conservative: even ReadWriteAvailable never yields
// CachedCandidate from a bare directory or candidate existence; it only says a
// cache *lookup* is possible later. There is no UI here.
ThumbnailFallback fallbackFor(const ThumbnailReport &report);

} // namespace files::integrations
