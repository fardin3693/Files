// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace files::core {
// Reference comparisons can contain cycles. Seed by exact name, then use a
// specified insertion procedure rather than passing that comparison to a sort
// algorithm, which requires strict weak ordering. Identical keys retain their
// input order. compareExact must itself be a strict weak ordering.
template<class CompareExact, class CompareName, class IsDirectory>
std::vector<std::size_t> deterministicNameOrder(std::size_t count,
    CompareExact compareExact, CompareName compareName, IsDirectory isDirectory,
    bool descending = false)
{
    std::vector<std::size_t> order(count);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        if (isDirectory(a) != isDirectory(b))
            return isDirectory(a); // directories first in both directions
        return compareExact(a, b) < 0;
    });
    // Sort within each directory/file group. On cycles, insertion order is the
    // deterministic resolution, not a promise to satisfy every comparison.
    for (std::size_t i = 1; i < count; ++i) {
        const auto item = order[i];
        std::size_t j = i;
        while (j > 0 && isDirectory(item) == isDirectory(order[j - 1])) {
            int result = compareName(item, order[j - 1]);
            if (result == 0)
                result = compareExact(item, order[j - 1]);
            if (descending ? result <= 0 : result >= 0)
                break;
            order[j] = order[j - 1];
            --j;
        }
        order[j] = item;
    }
    return order;
}
}
