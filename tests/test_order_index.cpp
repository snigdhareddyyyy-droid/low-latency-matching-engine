#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <unordered_map>
#include <vector>

#include <matchengine/OrderIndex.hpp>

using namespace matchengine;

TEST(OrderIndex, InsertFindErase) {
    OrderIndex index;
    OrderNode a, b;
    index.insert(0, &a);                       // 0 is an ordinary id, not "empty"
    index.insert(7, &b);

    EXPECT_EQ(index.size(), 2u);
    EXPECT_EQ(index.find(0), &a);
    EXPECT_EQ(index.find(7), &b);
    EXPECT_EQ(index.find(8), nullptr);

    EXPECT_EQ(index.erase(0), &a);
    EXPECT_EQ(index.erase(0), nullptr);        // already gone
    EXPECT_FALSE(index.contains(0));
    EXPECT_EQ(index.find(7), &b);
    EXPECT_EQ(index.size(), 1u);
}

TEST(OrderIndex, KeepsEveryEntryWhenItGrows) {
    constexpr OrderId n = 20'000;              // forces several doublings
    std::vector<OrderNode> nodes(n);
    OrderIndex index;
    for (OrderId id = 0; id < n; ++id) index.insert(id, &nodes[id]);

    EXPECT_EQ(index.size(), n);
    for (OrderId id = 0; id < n; ++id) ASSERT_EQ(index.find(id), &nodes[id]);
}

// Random inserts and erases, checked against std::unordered_map after every step.
// About 350 of 1024 slots are in use at a time, which gives plenty of collisions and
// exercises the shift-back logic in erase(), including runs that wrap around.
TEST(OrderIndex, MatchesUnorderedMapUnderRandomChurn) {
    constexpr std::size_t kIds = 700;
    std::mt19937_64 rng(42);
    std::vector<OrderId> ids(kIds);
    for (OrderId& id : ids) id = rng();
    std::vector<OrderNode> nodes(kIds);

    OrderIndex index;
    std::unordered_map<OrderId, OrderNode*> expected;
    for (int step = 0; step < 200'000; ++step) {
        const std::size_t k = rng() % kIds;
        const auto it = expected.find(ids[k]);
        if (it == expected.end()) {
            index.insert(ids[k], &nodes[k]);
            expected.emplace(ids[k], &nodes[k]);
        } else {
            ASSERT_EQ(index.erase(ids[k]), it->second);
            expected.erase(it);
        }
        ASSERT_EQ(index.size(), expected.size());

        const std::size_t probe = rng() % kIds;
        const auto want = expected.find(ids[probe]);
        ASSERT_EQ(index.find(ids[probe]), want == expected.end() ? nullptr : want->second);

        if (step % 1'000 == 0) {
            for (std::size_t i = 0; i < kIds; ++i) {
                const auto e = expected.find(ids[i]);
                ASSERT_EQ(index.find(ids[i]), e == expected.end() ? nullptr : e->second);
            }
        }
    }
}
