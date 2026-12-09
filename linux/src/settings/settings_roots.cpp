// Copyright (c) Files Community. Licensed under the MIT License.

#include "settings/settings_roots.h"

#include <QDir>

namespace files::settings {

namespace {

bool isAbsolutePath(const QString &path)
{
    // A Linux absolute path starts with '/'. QDir::isAbsolutePath would also
    // accept resource paths (":/..."), which are never valid roots here.
    return !path.isEmpty() && path.startsWith(QLatin1Char('/'));
}

QString normalizeRoot(const QString &path)
{
    // Collapse "//" and trailing slashes; do not resolve symlinks (that is the
    // owner's business) and do not touch the filesystem.
    const QString cleaned = QDir::cleanPath(path);
    return cleaned.isEmpty() ? QStringLiteral("/") : cleaned;
}

RootsError relativeXdg(const QString &variable, const QString &value)
{
    RootsError error;
    error.kind = RootsErrorKind::RelativeXdgPath;
    error.variable = variable;
    error.value = value;
    error.message = variable + QStringLiteral(" is set but not an absolute path (\"") + value
                    + QStringLiteral("\"); refusing to resolve settings relative to the working directory");
    return error;
}

RootsError homeUnavailable(const QString &variable, const QString &home)
{
    RootsError error;
    error.kind = RootsErrorKind::HomeUnavailable;
    error.variable = variable;
    error.value = home;
    error.message = variable + QStringLiteral(" is unset and $HOME is ")
                    + (home.isEmpty() ? QStringLiteral("unset") : QStringLiteral("not absolute"))
                    + QStringLiteral("; cannot resolve a settings root");
    return error;
}

// One XDG variable with its $HOME fallback. Empty counts as unset.
bool resolveOne(const QProcessEnvironment &environment,
                const QString &variable,
                const QString &homeSuffix,
                QString *out,
                RootsError *error)
{
    const QString value = environment.value(variable);
    if (!value.isEmpty()) {
        if (!isAbsolutePath(value)) {
            *error = relativeXdg(variable, value);
            return false;
        }
        *out = normalizeRoot(value);
        return true;
    }
    const QString home = environment.value(QStringLiteral("HOME"));
    if (!isAbsolutePath(home)) {
        *error = homeUnavailable(variable, home);
        return false;
    }
    *out = normalizeRoot(home + QLatin1Char('/') + homeSuffix);
    return true;
}

} // namespace

QString SettingsRoots::applicationDirectoryName()
{
    return QStringLiteral("files");
}

QString SettingsRoots::appConfigDir() const
{
    return configRoot + QLatin1Char('/') + applicationDirectoryName();
}

QString SettingsRoots::appDataDir() const
{
    return dataRoot + QLatin1Char('/') + applicationDirectoryName();
}

QString SettingsRoots::appCacheDir() const
{
    return cacheRoot + QLatin1Char('/') + applicationDirectoryName();
}

QString SettingsRoots::backupsDir() const
{
    return appConfigDir() + QStringLiteral("/backups");
}

QString SettingsRoots::transactionsDir() const
{
    return appConfigDir() + QStringLiteral("/transactions");
}

bool SettingsRoots::isValid() const
{
    return isAbsolutePath(configRoot) && isAbsolutePath(dataRoot) && isAbsolutePath(cacheRoot);
}

RootsResult explicitRoots(const QString &configRoot,
                          const QString &dataRoot,
                          const QString &cacheRoot)
{
    RootsResult result;
    const struct { const char *name; const QString *value; } inputs[] = {
        { "configRoot", &configRoot },
        { "dataRoot", &dataRoot },
        { "cacheRoot", &cacheRoot },
    };
    for (const auto &input : inputs) {
        if (!isAbsolutePath(*input.value)) {
            result.error.kind = RootsErrorKind::EmptyRoot;
            result.error.variable = QString::fromLatin1(input.name);
            result.error.value = *input.value;
            result.error.message = QString::fromLatin1(input.name)
                                   + QStringLiteral(" must be a non-empty absolute path");
            return result;
        }
    }
    result.roots.configRoot = normalizeRoot(configRoot);
    result.roots.dataRoot = normalizeRoot(dataRoot);
    result.roots.cacheRoot = normalizeRoot(cacheRoot);
    return result;
}

RootsResult rootsFromEnvironment(const QProcessEnvironment &environment)
{
    RootsResult result;
    if (!resolveOne(environment, QStringLiteral("XDG_CONFIG_HOME"), QStringLiteral(".config"),
                    &result.roots.configRoot, &result.error))
        return result;
    if (!resolveOne(environment, QStringLiteral("XDG_DATA_HOME"), QStringLiteral(".local/share"),
                    &result.roots.dataRoot, &result.error))
        return result;
    if (!resolveOne(environment, QStringLiteral("XDG_CACHE_HOME"), QStringLiteral(".cache"),
                    &result.roots.cacheRoot, &result.error))
        return result;
    return result;
}

} // namespace files::settings
