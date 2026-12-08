// Copyright (c) Files Community. Licensed under the MIT License.
#include "../src/core/name_comparison.h"
#include "../src/core/deterministic_order.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <vector>

int main()
{
    files::core::NameComparison compare(QLocale(QLocale::English, QLocale::UnitedStates));
    auto cmp = [&](const QString &x, const QString &y) { return compare.compare(x, y); };
    assert(cmp(QStringLiteral("file2"), QStringLiteral("file10")) < 0);
    assert(cmp(QStringLiteral("file033"), QStringLiteral("file33")) < 0);
    assert(cmp(QStringLiteral("file2.txt"), QStringLiteral("file10.txt")) < 0);
    assert(cmp(QStringLiteral("x.10"), QStringLiteral("x.2")) < 0); // extensions aren't natural
    assert(cmp(QStringLiteral("a-b"), QStringLiteral("a_b")) == 0);
    assert(cmp(QStringLiteral(".file2"), QStringLiteral(".file10")) < 0);
    assert(cmp(QStringLiteral("same"), QStringLiteral("same")) == 0);
    assert(cmp(QStringLiteral("A"), QStringLiteral("a")) == 0);
    assert(cmp(QStringLiteral("é"), QStringLiteral("é")) == 0);
    assert(cmp(QStringLiteral("é2"), QStringLiteral("é10")) < 0);
    assert(cmp(QStringLiteral("a-"), QStringLiteral("a_")) == 0);
    assert(cmp(QStringLiteral(""), QStringLiteral("a")) < 0);
    assert(cmp(QStringLiteral(".a2.txt"), QStringLiteral(".a10.txt")) < 0);
    assert(cmp(QStringLiteral("x999999999999999999999999"), QStringLiteral("x1000000000000000000000000")) < 0);
    const std::vector<QString> names = {QStringLiteral("a"), QStringLiteral("A"), QStringLiteral("b")};
    auto exact = [&](auto a, auto b) { return QString::compare(names[a], names[b], Qt::CaseSensitive); };
    auto natural = [&](auto a, auto b) { return cmp(names[a], names[b]); };
    const auto order = files::core::deterministicNameOrder(names.size(), exact, natural, [](auto) { return false; });
    assert((order == std::vector<std::size_t>{1, 0, 2}));
    for (const auto &a : names) for (const auto &b : names) {
        const int ab = cmp(a, b), ba = cmp(b, a);
        assert((ab == 0 && ba == 0) || (ab < 0 && ba > 0) || (ab > 0 && ba < 0));
    }
}
