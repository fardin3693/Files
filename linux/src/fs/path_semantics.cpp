// Copyright (c) Files Community. Licensed under the MIT License.
//
// Linux path semantics; see path_semantics.h for the reference mapping.

#include "path_semantics.h"

#include <QUrl>

namespace files::fs {

namespace {

// Splits on '/' only. Backslash is a legal filename character on Linux and is
// deliberately not treated as a separator (the reference's PathNormalization
// accepts both, which is a Windows rule).
QStringList splitSegments(const QString &path)
{
    QStringList raw = path.split(kPathSeparator);
    QStringList segments;
    segments.reserve(raw.size());
    for (const QString &segment : raw) {
        if (!segment.isEmpty())
            segments.append(segment);
    }
    return segments;
}

} // namespace

bool isAbsolutePath(const QString &path)
{
    return !path.isEmpty() && path.at(0) == kPathSeparator;
}

QString joinPath(const QString &base, const QString &child)
{
    if (base.isEmpty())
        return child;
    if (child.isEmpty())
        return base;
    if (isAbsolutePath(child))
        return child;

    QString result = base;
    // Exactly one separator between the parts, without touching a root base.
    while (result.size() > 1 && result.endsWith(kPathSeparator))
        result.chop(1);
    if (result.endsWith(kPathSeparator))
        return result + child;
    return result + kPathSeparator + child;
}

QString normalizePath(const QString &path)
{
    if (path.isEmpty())
        return path;

    const bool absolute = isAbsolutePath(path);
    const QStringList segments = splitSegments(path);

    QStringList resolved;
    resolved.reserve(segments.size());
    for (const QString &segment : segments) {
        if (segment == QLatin1String("."))
            continue;
        if (segment == QLatin1String("..")) {
            if (!resolved.isEmpty() && resolved.constLast() != QLatin1String(".."))
                resolved.removeLast();
            else if (!absolute)
                // A relative path keeps its leading ".." components: there is
                // no root to stop at, and dropping them would change meaning.
                resolved.append(segment);
            // Absolute paths stop at the root: "/../a" is "/a".
            continue;
        }
        resolved.append(segment);
    }

    if (absolute)
        return kPathSeparator + resolved.join(kPathSeparator);
    return resolved.join(kPathSeparator);
}

QString parentPath(const QString &path)
{
    const QString normalized = normalizePath(path);
    if (normalized.isEmpty())
        return QStringLiteral(".");
    if (normalized == QLatin1String("/"))
        return normalized;
    const int index = normalized.lastIndexOf(kPathSeparator);
    if (index < 0)
        return QStringLiteral("."); // relative single component
    if (index == 0)
        return QStringLiteral("/"); // "/a" -> root
    return normalized.left(index);
}

QString baseName(const QString &path)
{
    if (path.isEmpty())
        return path;
    if (path == QLatin1String("/"))
        return path;
    QString trimmed = path;
    while (trimmed.size() > 1 && trimmed.endsWith(kPathSeparator))
        trimmed.chop(1);
    const int index = trimmed.lastIndexOf(kPathSeparator);
    return index < 0 ? trimmed : trimmed.mid(index + 1);
}

QString dirName(const QString &path)
{
    return parentPath(path);
}

QStringList pathComponents(const QString &path)
{
    return splitSegments(normalizePath(path));
}

bool samePath(const QString &left, const QString &right)
{
    // Lexical, case-sensitive comparison — see the header's Windows mapping.
    return normalizePath(left) == normalizePath(right);
}

bool isPathInside(const QString &path, const QString &ancestor)
{
    const QString child = normalizePath(path);
    const QString parent = normalizePath(ancestor);
    if (child.isEmpty() || parent.isEmpty())
        return false;
    if (child == parent)
        return true;
    if (parent == QLatin1String("/"))
        return isAbsolutePath(child);
    // Component-boundary containment: "/a/b" contains "/a/b/c" but not "/a/bc".
    return child.startsWith(parent + kPathSeparator);
}

QString localPathFromUrl(const QString &url)
{
    const QUrl parsed(url, QUrl::StrictMode);
    if (!parsed.isValid() || !parsed.isLocalFile())
        return QString();
    // QUrl decodes percent-escapes and keeps non-ASCII as UTF-8 -> QString.
    return parsed.toLocalFile();
}

QString urlFromLocalPath(const QString &path)
{
    return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
}

} // namespace files::fs
