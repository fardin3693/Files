// Copyright (c) Files Community. Licensed under the MIT License.
#include "name_comparison.h"

#include <algorithm>

namespace files::core {
namespace {
qsizetype extensionPosition(QStringView text)
{
    for (qsizetype i = text.size(); i > 1; --i)
        if (text[i - 1] == QLatin1Char('.'))
            return i - 1;
    return -1;
}

bool ignorable(QStringView text, qsizetype i)
{
    if (text[i] != QLatin1Char('-') && text[i] != QLatin1Char('_'))
        return false;
    if (text.size() <= 1)
        return false;
    if (i == 0)
        return (text[1].isLetter() || text[1].isDigit());
    if (i == text.size() - 1)
        return (text[i - 1].isLetter() || text[i - 1].isDigit());
    return (text[i - 1].isLetter() || text[i - 1].isDigit()) && (text[i + 1].isLetter() || text[i + 1].isDigit());
}

int compareNumbers(QStringView x, QStringView y)
{
    const auto originalX = x.size();
    const auto originalY = y.size();
    while (!x.isEmpty() && x[0] == QLatin1Char('0')) x = x.mid(1);
    while (!y.isEmpty() && y[0] == QLatin1Char('0')) y = y.mid(1);
    if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
    const int ordinal = x.compare(y, Qt::CaseSensitive);
    if (ordinal != 0) return ordinal < 0 ? -1 : 1;
    if (originalX != originalY) return originalX > originalY ? -1 : 1;
    return 0;
}
}

NameComparison::NameComparison(const QLocale &locale) : collator(locale)
{
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(false);
    collator.setIgnorePunctuation(false);
}

int NameComparison::compare(QStringView left, QStringView right) const
{
    const auto x = extensionPosition(left);
    const auto y = extensionPosition(right);
    if (x >= 0 && y >= 0) {
        const int stem = compareWithoutExtension(left.left(x), right.left(y));
        if (stem != 0) return stem;
        return collator.compare(left.mid(x).toString(), right.mid(y).toString());
    }
    return compareWithoutExtension(left, right);
}

int NameComparison::compareWithoutExtension(QStringView x, QStringView y) const
{
    qsizetype i = 0;
    while (i < std::min(x.size(), y.size())) {
        while (i < x.size() && i < y.size() && ignorable(x, i) && ignorable(y, i)) ++i;
        if (i >= x.size() || i >= y.size()) break;
        if (x[i].isDigit() && y[i].isDigit()) {
            qsizetype xe = i, ye = i;
            while (xe < x.size() && x[xe].isDigit()) ++xe;
            while (ye < y.size() && y[ye].isDigit()) ++ye;
            const int number = compareNumbers(x.mid(i, xe - i), y.mid(i, ye - i));
            if (number != 0) return number;
            x = x.mid(xe);
            y = y.mid(ye);
            i = 0;
            continue;
        }
        if (x[i] != y[i]) {
            const int result = collator.compare(x.mid(i, 1).toString(), y.mid(i, 1).toString());
            if (result != 0) return result;
        }
        ++i;
    }
    return x.size() == y.size() ? 0 : (x.size() < y.size() ? -1 : 1);
}
}
