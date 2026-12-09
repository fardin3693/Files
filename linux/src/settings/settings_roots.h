// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 5, slice 2 — injectable settings roots.
//
// Reference basis: the Windows app resolves `user_settings.json` and
// `filetags.json` under `ApplicationData.Current.LocalFolder.Path/settings/`
// (docs/OMARCHY-SETTINGS-INVENTORY.md §1.1). On Omarchy the equivalent is the
// XDG base-directory layout from inventory §5.1:
//
//   ${XDG_CONFIG_HOME}/files/   settings, backups, transactions
//   ${XDG_DATA_HOME}/files/     app-owned data (tags index, favorites, assets)
//   ${XDG_CACHE_HOME}/files/    rebuildable caches only
//
// Two ways to obtain roots, deliberately separate:
//
//   - `SettingsRoots::explicitRoots(config, data, cache)` bypasses every
//     environment lookup. Tests and the prototype shell must use this with
//     disposable QTemporaryDir paths. Nothing in `linux/` may construct a
//     store on the real home directory during tests.
//   - `SettingsRoots::fromEnvironment(env)` is the production resolution. It
//     takes the environment as a value (never reads `qgetenv` implicitly), so
//     it is testable with a synthetic QProcessEnvironment. A set-but-relative
//     `XDG_*` variable is an error (fail closed: never write relative to the
//     process CWD), an unset/relative `$HOME` when a fallback is needed is an
//     error, and an empty variable counts as unset (per the XDG spec).
//
// Resolution never creates directories; the store does that lazily with
// owner-only permissions when it first writes.

#pragma once

#include <QProcessEnvironment>
#include <QString>

namespace files::settings {

enum class RootsErrorKind {
    None,
    RelativeXdgPath,   // XDG_*_HOME is set but not absolute
    HomeUnavailable,   // a fallback needed $HOME, which is unset or not absolute
    EmptyRoot          // explicitRoots() received an empty or relative path
};

struct RootsError {
    RootsErrorKind kind = RootsErrorKind::None;
    QString variable;  // the environment variable (or parameter) at fault
    QString value;     // the offending value, for diagnostics
    QString message;

    bool isError() const { return kind != RootsErrorKind::None; }
};

struct SettingsRoots {
    QString configRoot;  // e.g. $XDG_CONFIG_HOME
    QString dataRoot;    // e.g. $XDG_DATA_HOME
    QString cacheRoot;   // e.g. $XDG_CACHE_HOME

    // The application directories below each root (inventory §5.1).
    static QString applicationDirectoryName();  // "files"
    QString appConfigDir() const;
    QString appDataDir() const;
    QString appCacheDir() const;
    QString backupsDir() const;        // <appConfigDir>/backups
    QString transactionsDir() const;   // <appConfigDir>/transactions

    bool isValid() const;
};

struct RootsResult {
    SettingsRoots roots;
    RootsError error;

    bool ok() const { return !error.isError(); }
};

// Explicit override: every path must be absolute and non-empty. Tests and the
// prototype always use this entry point with disposable directories.
RootsResult explicitRoots(const QString &configRoot,
                          const QString &dataRoot,
                          const QString &cacheRoot);

// Production XDG resolution from a caller-supplied environment snapshot.
// Order per variable: absolute `XDG_*_HOME` → `$HOME/<fallback>`; a
// set-but-relative XDG value or an unusable `$HOME` fails closed.
RootsResult rootsFromEnvironment(const QProcessEnvironment &environment);

} // namespace files::settings
