// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

#include <QCollator>
#include <QLocale>
#include <QStringView>

namespace files::core {
// Pairwise reference-derived comparison only: not a strict weak ordering.
// Use deterministicNameOrder rather than passing this to a sorting algorithm.
class NameComparison {
public:
    explicit NameComparison(const QLocale &locale = QLocale());
    int compare(QStringView left, QStringView right) const;

private:
    int compareWithoutExtension(QStringView left, QStringView right) const;
    QCollator collator;
};
}
