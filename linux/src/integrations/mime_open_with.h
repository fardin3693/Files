// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 6, slice 1 — headless MIME/open-with capability detection.
//
// What this module is: a detection and reporting boundary for the
// freedesktop open-with machinery. It answers two questions without launching
// anything:
//
//   1. Which desktop tools are on offer? probeDesktopTools() checks a
//      caller-injected list of executable search directories for `xdg-mime`
//      and `gio`. It never runs either command.
//   2. Which application (if any) would open a given MIME type?
//      resolveDefaultHandler() reads caller-injected synthetic
//      `mimeapps.list` files and desktop-entry roots to resolve a default
//      handler association. It never opens, executes, or activates anything.
//
// What this module is not: there is no handler launching, no shell wiring, no
// portal calls, no UI, no MIME service installation, and no writes to any
// configuration. `installHint` strings are advisory text for a human; they are
// never executed.
//
// Trust boundary (both inputs are untrusted):
//
//   - The MIME type string is validated against the RFC 2045 token grammar,
//     lowercased, and length-capped before it reaches any file or key
//     comparison. Anything else is MimeResolutionKind::InvalidMimeType.
//   - Desktop file IDs referenced by mimeapps.list are validated against a
//     strict component grammar ([A-Za-z0-9._-], no '.' or '..', no leading
//     slash, no backslashes, no control bytes, ".desktop" suffix, bounded
//     component count and total size). A resolution root can therefore never
//     be escaped lexically. Every filesystem component of an id is then
//     opened descriptor-relative (O_PATH|O_DIRECTORY|O_NOFOLLOW for directory
//     components, O_RDONLY|O_NOFOLLOW for the leaf) so a symlinked component
//     fails closed instead of escaping the injected root; a final symlink
//     must additionally realpath() into the same root. See readDesktopEntry()
//     for the residual TOCTOU window.
//   - Desktop-entry Exec lines are carried as bounded raw strings purely so a
//     caller can display or log them. Field codes are never expanded and the
//     value is never used to spawn a process anywhere in this module.
//   - mimeapps.list and desktop entries are size-capped and line-bounded;
//     malformed entries are skipped with diagnostics, never fatal.
//
// No ambient state is consulted: no $HOME, no XDG_* variables, no host
// desktop configuration, no PATH. Callers (tests today, the shell later)
// inject the search paths and the configuration roots explicitly. That is the
// same boundary style used by SettingsRoots in the persistence layer.

#pragma once

#include <QString>
#include <QStringList>

#include <QtGlobal>

namespace files::integrations {

inline constexpr qint64 kMaxMimeTypeBytes = 255;            // RFC 2045 total cap
inline constexpr int kMaxDesktopFileIdBytes = 512;          // whole id incl. subdirs
inline constexpr int kMaxDesktopFileIdComponentBytes = 255; // one path component
inline constexpr int kMaxDesktopFileIdComponents = 64;      // path components per id
inline constexpr int kMaxDesktopEntryRootBytes = 4096;      // one injected root path
inline constexpr qint64 kMaxDesktopEntryBytes = 512 * 1024; // one .desktop file
inline constexpr qint64 kMaxMimeAppsFileBytes = 4 * 1024 * 1024; // one mimeapps.list
inline constexpr int kMaxAssociationCandidates = 64;        // ids per association value
inline constexpr int kMaxStoredFieldBytes = 1024;           // Name/Exec/Icon kept verbatim, capped

// ---------------------------------------------------------------------------
// MIME type validation (untrusted input)
// ---------------------------------------------------------------------------

enum class MimeTypeError {
    None = 0,
    Empty,
    MissingSeparator,   // no '/' at all
    EmptyType,          // "/plain"
    EmptySubtype,       // "text/"
    TooManySeparators,  // "a/b/c"
    InvalidCharacter,   // outside the RFC 2045 tchar set, or non-ASCII
    TooLong,            // more than kMaxMimeTypeBytes
};

// Validates `mimeType` against the RFC 2045 token grammar
// (tchar = A-Za-z0-9 and ! # $ % & ' * + - . ^ _ ` | ~) and a single '/'
// separator. When `normalized` is non-null it receives the lowercased form
// (MIME types are case-insensitive). When `diagnostic` is non-null it receives
// a short human-readable reason. Returns MimeTypeError::None on success.
MimeTypeError validateMimeType(const QString &mimeType,
                               QString *normalized = nullptr,
                               QString *diagnostic = nullptr);

// ---------------------------------------------------------------------------
// Desktop file ID validation (untrusted input)
// ---------------------------------------------------------------------------

enum class DesktopIdError {
    None = 0,
    Empty,
    NotDesktopFile,      // must end in ".desktop"
    AbsolutePath,        // leading '/'
    TraversalComponent,  // a component is "." or ".."
    EmptyComponent,      // "//", trailing '/'
    InvalidCharacter,    // outside [A-Za-z0-9._-] or control byte
    TooLong,             // id longer than kMaxDesktopFileIdBytes, or a component longer than 255
};

// Validates a desktop-entry reference such as "org.gnome.TextEditor.desktop"
// or "kde/org.kde.dolphin.desktop". The grammar makes path traversal and
// absolute paths impossible by construction (NULs, empty components,
// '.'/'..', and more than kMaxDesktopFileIdComponents components are all
// rejected); roots are additionally containment-checked when an entry is
// opened (descriptor-relative no-follow walk, plus realpath() for a final
// symlink).
DesktopIdError validateDesktopFileId(const QString &desktopFileId,
                                     QString *diagnostic = nullptr);

// ---------------------------------------------------------------------------
// Desktop tool probing (xdg-mime / gio)
// ---------------------------------------------------------------------------

struct ToolProbe {
    QString toolName;        // "xdg-mime"
    bool found = false;
    QString resolvedPath{};  // absolute path of the selected candidate
    QString diagnostic{};    // why a candidate was rejected; empty when clean
};

struct DesktopToolReport {
    ToolProbe xdgMime{QStringLiteral("xdg-mime")};
    ToolProbe gio{QStringLiteral("gio")};
    QStringList searchedRoots;  // the injected roots, echoed for diagnostics
    QStringList diagnostics;    // unreadable roots, rejected candidates
    QString installHint;        // advisory text; NEVER executed or auto-installed

    bool anyAvailable() const { return xdgMime.found || gio.found; }
};

// Searches `executableSearchPaths` (the caller's PATH equivalent) in order for
// the two tools. Relative or empty roots are recorded as diagnostics and
// skipped; a missing root is a diagnostic, not a crash. The first root that
// provides a regular, executable candidate wins. Candidates that exist as
// dangling symlinks or non-regular files are rejected with diagnostics.
// Nothing here invokes the tools or reads their content.
DesktopToolReport probeDesktopTools(const QStringList &executableSearchPaths);

// ---------------------------------------------------------------------------
// Desktop entry reading (synthetic roots, untrusted content)
// ---------------------------------------------------------------------------

struct DesktopEntryInfo {
    QString desktopFileId;  // validated id as referenced
    QString path;           // absolute path of the entry that was parsed
    QString name;           // `Name=` value, unescaped
    QString exec;           // raw `Exec=` value. NEVER executed anywhere.
    QString tryExec;        // raw `TryExec=` value; not validated this slice
    QString icon;           // raw `Icon=` value
    bool noDisplay = false; // `NoDisplay=true` (usable as a handler, hidden from menus)
    QString sourceAssociationFile; // the mimeapps.list that referenced this entry
};

enum class DesktopEntryReadKind {
    Found,     // parsed and valid (Type=Application, Name non-empty, not Hidden)
    NotFound,  // no injected root holds the referenced id
    Hidden,    // `Hidden=true` — the entry is treated as uninstalled
    Malformed, // unreadable, oversized, missing group/Type/Name, wrong Type
    EscapedRoot, // a path component is a symlink, or the final symlink
                  // resolves outside its root (containment rejected)
};

struct DesktopEntryRead {
    DesktopEntryReadKind kind = DesktopEntryReadKind::NotFound;
    DesktopEntryInfo info{};      // valid only when kind == Found
    QString diagnostic{};         // short reason, set unless kind == Found
    QStringList diagnostics{};    // parse-level notes (e.g. duplicate keys, bad escapes)
};

// Resolves `desktopFileId` (already validated or validated here) against the
// injected desktop-entry roots in order. The first root that holds a valid
// entry wins; every root is probed independently, so one bad root never
// suppresses another.
//
// Containment is fail-closed for every component of the id: each directory
// component is opened relative to the previous descriptor with
// O_PATH|O_DIRECTORY|O_NOFOLLOW (symlinked components are rejected), the
// leaf is opened O_RDONLY|O_NOFOLLOW and re-checked with fstat (regular
// file, size cap, single hard link) before a bounded read. A final symlink
// must realpath() into the same root, and its target path is then walked
// descriptor-relative exactly like the id itself. The root path is trusted
// caller input: it may contain symlinks, and wherever it resolves *is* the
// boundary. O_PATH is Linux-specific (acceptable for the Omarchy target).
//
// Residual TOCTOU (documented, not closed): O_NOFOLLOW prevents symlink
// swaps at every step, but a privileged process can still replace a
// directory between the realpath check and the walk, or between
// classification and open. Consumers must revalidate at use time; this
// result is detection data, never an authorization token.
// `sourceAssociationFile` is copied into the info for diagnostics.
DesktopEntryRead readDesktopEntry(const QString &desktopFileId,
                                  const QStringList &desktopEntryRoots,
                                  const QString &sourceAssociationFile = QString());

// ---------------------------------------------------------------------------
// mimeapps.list association resolution
// ---------------------------------------------------------------------------

struct MimeAssociationRoots {
    // In precedence order, highest first. Each file that cannot be opened is
    // recorded as a diagnostic and skipped; the resolver reports whether at
    // least one file was read.
    QStringList mimeAppsListFiles;
    // Absolute directories that may contain desktop files ("applications"
    // roots). Looked up in order for every referenced id.
    QStringList desktopEntryRoots;
};

enum class MimeResolutionKind {
    InvalidMimeType,     // the supplied MIME type failed validation
    NoAssociationFiles,  // no caller-injected mimeapps.list could be read
    UnknownMimeType,     // valid type, absent from Default/Added in every readable file
    MissingHandler,      // type present, but no candidate desktop entry validates
    Resolved             // a default handler was resolved
};

struct MimeOpenWithResult {
    MimeResolutionKind kind = MimeResolutionKind::UnknownMimeType;
    QString mimeType;           // normalized (lowercased); empty when InvalidMimeType
    DesktopEntryInfo handler;   // valid only when kind == Resolved
    QString installHint;        // advisory text; empty when Resolved
    QStringList diagnostics;    // per-file and per-candidate detail
    bool usedAddedAssociations = false;  // resolved/used the Added fallback
    int associationFilesRead = 0;
};

// Resolves the default handler for `mimeType` from the injected
// configuration. Precedence:
//
//   1. `[Default Applications]` of the highest-precedence file that defines
//      the type wins; candidates are tried in list order.
//   2. If every default candidate fails validation, resolution falls back to
//      `[Added Associations]` (all readable files, in precedence order), with
//      `[Removed Associations]` filtered out of the added list.
//   3. Otherwise the result is MissingHandler with per-candidate diagnostics.
//
// A file whose lines are malformed is skipped line-by-line with diagnostics;
// it does not abort resolution. Nothing here launches or installs anything.
MimeOpenWithResult resolveDefaultHandler(const QString &mimeType,
                                         const MimeAssociationRoots &roots);

} // namespace files::integrations
