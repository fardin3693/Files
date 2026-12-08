// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 1 — Linux path semantics.
//
// The reference app in src/ is a Windows app, and its path helpers
// (src/Files.App/Helpers/PathNormalization.cs) carry Windows assumptions that
// must not be reproduced on Linux:
//
//   Reference rule (Windows)                       | Linux rule (this file)
//   ---------------------------------------------- | --------------------------
//   Drive roots C:\ and UNC \\server\share        | a single root, "/"
//   Backslash as a separator (\ and / both work)  | "/" only; "\" is an ordinary
//                                                 | filename character
//   Paths compare case-insensitively               | byte-exact comparison; ext4 is
//     (NormalizePath uppercases the result)        | case-sensitive
//   Alternate data streams name:file.txt          | no ADS; ":" is an ordinary
//                                                 | filename character
//   Reserved names (CON, NUL, ...) and trailing   | valid filenames; rejected only
//     dots/spaces are invalid names               | by '/' and NUL
//   .lnk/.url launchers, Shell: / ::{GUID}        | none; documents are ordinary
//     virtual paths                               | files (see §8 of the baseline
//                                                 | inventory and this slice doc)
//
// Everything here operates on strings only (no filesystem access), so it is
// testable without fixtures and reusable by later layers. Absolute paths are
// kept lexically normalized: no trailing separator (except for the root "/"),
// no "." or ".." components, no duplicate separators. Symlinks are never
// resolved here — resolution is a filesystem operation with its own error
// cases and belongs to the metadata layer (entry_metadata.h).

#pragma once

#include <QString>
#include <QStringList>

namespace files::fs {

// The one root of a Linux path hierarchy.
inline constexpr QChar kPathSeparator = QLatin1Char('/');
inline constexpr char kPathSeparatorChar = '/';

// True when the path is absolute in the POSIX sense (its first character is
// '/'). An empty path is relative. A Windows drive path ("C:\Users") is a
// relative, single-component name on Linux — it never becomes absolute, which
// is the correct (and documented) Linux reading of such a string.
bool isAbsolutePath(const QString &path);

// Joins a base directory and a child name with exactly one '/' between them.
// A rooted child replaces the base (POSIX semantics), as in Qt and
// std::filesystem — unlike the reference's PathNormalization.Combine, which
// special-cases Windows drive roots. An empty base returns the child.
QString joinPath(const QString &base, const QString &child);

// Lexically normalizes an absolute or relative path:
//  - collapses repeated separators ("//a///b" -> "/a/b");
//  - removes "." components;
//  - resolves ".." components lexically (they never climb above the root);
//  - drops a trailing separator, except for the root itself;
//  - keeps the path relative if it came in relative, and empty stays empty.
// It never touches the filesystem: "a/../b" normalizes to "b" even when "a"
// does not exist. Use canonicalPath() when the real on-disk form matters.
QString normalizePath(const QString &path);

// The parent directory of a normalized path: "/a/b" -> "/a", "/a" -> "/",
// "/" -> "/" (the root is its own parent). A relative single component has no
// parent and yields ".". Empty yields ".".
QString parentPath(const QString &path);

// The final component: "/a/b.txt" -> "b.txt", "/" -> "/", "" -> "".
// This is the entry name the reference calls ItemNameRaw.
QString baseName(const QString &path);

// Everything before the final component: "/a/b.txt" -> "/a". Inverse of
// joinPath(dirName(p), baseName(p)) for normalized p.
QString dirName(const QString &path);

// Splits a normalized path into its components. "/a/b" -> ["a", "b"],
// "/" -> []. A relative path keeps its leading component.
QStringList pathComponents(const QString &path);

// True when both strings denote the same path lexically. Linux compares
// byte-exactly (case-sensitive), so "/Home/a" and "/home/a" are different
// paths — the opposite of the reference's NormalizePath().
bool samePath(const QString &left, const QString &right);

// True when `path` equals `ancestor` or lies beneath it (lexical containment
// on component boundaries: "/a/bc" is not inside "/a/b"). Both sides are
// normalized first. The root contains every absolute path.
bool isPathInside(const QString &path, const QString &ancestor);

// Percent-decodes a file:// URL into a local path, and returns an empty string
// for anything else. Used for paths that arrive from URI-based APIs (MIME
// handlers, drag-and-drop, portals) — this project only accepts local files.
QString localPathFromUrl(const QString &url);

// Inverse of localPathFromUrl(): a file:// URL for a local path.
QString urlFromLocalPath(const QString &path);

} // namespace files::fs
