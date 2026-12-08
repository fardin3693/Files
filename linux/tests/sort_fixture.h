// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

// Disposable fixtures shared by the sort-parity tests. Everything is created
// inside a caller-owned QTemporaryDir; no user files are read or written.

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QVector>

#include <algorithm>

// One entry as the filesystem reports it: raw size in bytes and raw
// modification time, never a display string.
struct SortFixtureEntry {
    QString name;
    bool directory = false;
    qint64 size = 0;
    QDateTime modified;
};

// Creates the ordering fixture: two directories and four files with known
// sizes and modification times. Symlinks are intentionally absent here — the
// size of a symlink depends on what it points at — classification symlinks
// live in createClassificationFixture(). Returns false and fills *error on
// failure.
inline bool createSortFixture(const QString &rootPath, QString *error)
{
    QDir root(rootPath);
    for (const QString &name : {QStringLiteral("DirA"), QStringLiteral("DirB")}) {
        if (!root.mkpath(name)) {
            *error = QStringLiteral("could not create fixture folder: %1").arg(name);
            return false;
        }
    }

    // A fixed base time in the past keeps the timestamps stable regardless of
    // when the test runs. big.txt and mid.txt deliberately share a timestamp
    // (and a size) so the name tie-break is exercised against a real model.
    const QDateTime base = QDateTime::currentDateTimeUtc().addDays(-2);
    struct Spec {
        const char *name;
        int bytes;
        int seconds;
    };
    const Spec specs[] = {
        {"small.txt", 3, 3},
        {"big.txt", 100, 0},
        {"mid.txt", 100, 0},
        {"zero.txt", 0, 1},
    };
    for (const Spec &spec : specs) {
        QFile file(root.filePath(QLatin1String(spec.name)));
        if (!file.open(QIODevice::WriteOnly)) {
            *error = QStringLiteral("could not create fixture file: %1").arg(file.fileName());
            return false;
        }
        const QByteArray contents(spec.bytes, 'x');
        if (spec.bytes > 0 && file.write(contents) != contents.size()) {
            *error = QStringLiteral("could not write fixture file: %1").arg(file.fileName());
            return false;
        }
        // Flush before setting the time: a buffered write reaches the kernel
        // at close(), which would overwrite the timestamp just set. (Verified
        // in this environment: without the flush, close() restores "now".)
        if (spec.bytes > 0 && !file.flush()) {
            *error = QStringLiteral("could not flush fixture file: %1").arg(file.fileName());
            return false;
        }
        if (!file.setFileTime(base.addSecs(spec.seconds), QFileDevice::FileModificationTime)) {
            *error = QStringLiteral("could not set fixture timestamp: %1").arg(file.fileName());
            return false;
        }
        file.close();
    }
    return true;
}

// Creates the classification fixture: a directory, a file, a symlink to the
// directory, a symlink to the file, and a broken symlink. This is what pins
// down the documented Linux mapping of the reference's grouping predicate.
inline bool createClassificationFixture(const QString &rootPath, QString *error)
{
    QDir root(rootPath);
    if (!root.mkpath(QStringLiteral("real-dir"))) {
        *error = QStringLiteral("could not create classification folder");
        return false;
    }
    QFile plain(root.filePath(QStringLiteral("plain.txt")));
    if (!plain.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("could not create classification file");
        return false;
    }
    plain.write("x");
    plain.close();

    // QFile::link creates a symbolic link on Unix; the target of a link to a
    // directory may be a directory, and a link to a missing target is allowed.
    if (!QFile::link(root.filePath(QStringLiteral("real-dir")),
                     root.filePath(QStringLiteral("link-to-dir")))) {
        *error = QStringLiteral("could not create symlink to directory");
        return false;
    }
    if (!QFile::link(root.filePath(QStringLiteral("plain.txt")),
                     root.filePath(QStringLiteral("link-to-plain")))) {
        *error = QStringLiteral("could not create symlink to file");
        return false;
    }
    if (!QFile::link(root.filePath(QStringLiteral("missing-target")),
                     root.filePath(QStringLiteral("broken-link")))) {
        *error = QStringLiteral("could not create broken symlink");
        return false;
    }
    return true;
}

// Reads the sort fixture back the way the reference would: directories have
// size 0 (FileSizeBytes = 0 for folders), files carry their raw byte size,
// everything carries its raw modification time.
inline QVector<SortFixtureEntry> readSortFixture(const QString &rootPath)
{
    const QDir root(rootPath);
    QVector<SortFixtureEntry> entries;
    const QFileInfoList infos = root.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot,
                                                   QDir::Unsorted);
    entries.reserve(infos.size());
    for (const QFileInfo &info : infos) {
        SortFixtureEntry entry;
        entry.name = info.fileName();
        entry.directory = info.isDir();
        entry.size = entry.directory ? 0 : info.size();
        entry.modified = info.lastModified();
        entries.append(entry);
    }
    return entries;
}

// Independent oracle for the reference's ordering of the sort fixture:
// grouping first (never reversed for descending), then the column value
// (reversed for descending), then the name. The fixture's names are chosen so
// that the natural name comparison and the exact comparison agree inside each
// group, which keeps this oracle independent of the active locale collation.
// column: 0 = Name, 1 = Size, 3 = Date modified.
inline QStringList expectedFixtureOrder(QVector<SortFixtureEntry> entries, int column,
                                        bool descending)
{
    std::stable_sort(entries.begin(), entries.end(),
                     [column, descending](const SortFixtureEntry &a, const SortFixtureEntry &b) {
                         if (a.directory != b.directory)
                             return a.directory; // folders lead in both directions
                         int cmp = 0;
                         if (column == 1)
                             cmp = a.size < b.size ? -1 : (a.size > b.size ? 1 : 0);
                         else if (column == 3)
                             cmp = a.modified < b.modified ? -1 : (a.modified > b.modified ? 1 : 0);
                         if (cmp == 0)
                             cmp = a.name < b.name ? -1 : (a.name > b.name ? 1 : 0);
                         return descending ? cmp > 0 : cmp < 0;
                     });
    QStringList names;
    names.reserve(entries.size());
    for (const SortFixtureEntry &entry : entries)
        names.append(entry.name);
    return names;
}
