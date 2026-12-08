// Copyright (c) Files Community. Licensed under the MIT License.
#include "../src/core/deterministic_order.h"
#include <algorithm>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <string>
#include <vector>

struct Item { std::string name; bool directory; };

int main()
{
    // A deliberately cyclic relation: a < b, b < c, c < a.
    const auto run = [](const std::vector<Item> &items, bool descending) {
        return files::core::deterministicNameOrder(items.size(),
            [&](auto a, auto b) { return items[a].name.compare(items[b].name); },
            [&](auto a, auto b) {
                const auto &x = items[a].name, &y = items[b].name;
                if (x == y) return 0;
                if ((x == "a" && y == "b") || (x == "b" && y == "c") ||
                    (x == "c" && y == "a")) return -1;
                return 1;
            },
            [&](auto a) { return items[a].directory; }, descending);
    };
    std::vector<Item> items = {{"a", false}, {"b", false}, {"c", false}, {"z", true}};
    for (bool descending : {false, true}) {
        std::vector<std::string> expected;
        // Permute every position including the directory.
        std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.name < b.name; });
        do {
            auto indices = run(items, descending);
            std::vector<std::string> actual;
            for (auto i : indices) actual.push_back(items[i].name);
            assert(actual.front() == "z");
            if (expected.empty()) expected = actual;
            assert(actual == expected);
        } while (std::next_permutation(items.begin(), items.end(),
                    [](const Item &a, const Item &b) { return a.name < b.name; }));
        std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.name < b.name; });
    }
    std::vector<Item> empty;
    assert(run(empty, false).empty());
    std::vector<Item> same = {{"a", false}, {"a", false}};
    assert((run(same, false) == std::vector<std::size_t>{0, 1}));
}
