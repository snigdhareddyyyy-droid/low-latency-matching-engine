// Proves the "no heap allocation on the hot path" claim instead of just stating it.
//
// This file replaces the global operator new with one that counts, so it is built as
// its own executable (alloc_tests) and cannot affect the other tests.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <new>
#include <vector>

#include <matchengine/OrderBook.hpp>

namespace {
std::size_t g_allocations = 0;
} // namespace

void* operator new(std::size_t size) {
    ++g_allocations;
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {   // std::stable_sort
    ++g_allocations;                                                     // in GoogleTest uses it
    return std::malloc(size == 0 ? 1 : size);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }

using namespace matchengine;

namespace {

constexpr OrderId kOrders = 5'000;

Order limit(OrderId id, Side side, Price price, Quantity qty) {
    Order o;
    o.id       = id;
    o.side     = side;
    o.type     = OrderType::Limit;
    o.price    = price;
    o.quantity = qty;
    return o;
}

// Rest kOrders bids and cancel them all, so that every buffer (node pool, id-index,
// trade buffer) has already grown to its working size.
void warm_up(OrderBook& book, std::vector<Trade>& out) {
    out.reserve(kOrders);
    for (OrderId id = 1; id <= kOrders; ++id) {
        book.submit_limit(limit(id, Side::Buy, 100 + static_cast<Price>(id % 50), 5), out);
    }
    for (OrderId id = 1; id <= kOrders; ++id) book.cancel(id);
}

} // namespace

TEST(Allocations, RestAndCancelAllocateNothingOnceWarm) {
    OrderBook book;
    std::vector<Trade> out;
    warm_up(book, out);

    const std::size_t before = g_allocations;
    for (OrderId id = kOrders + 1; id <= 2 * kOrders; ++id) {       // new ids
        book.submit_limit(limit(id, Side::Buy, 100 + static_cast<Price>(id % 50), 5), out);
    }
    for (OrderId id = kOrders + 1; id <= 2 * kOrders; ++id) book.cancel(id);
    const std::size_t after = g_allocations;

    EXPECT_EQ(after - before, 0u);
    EXPECT_TRUE(book.empty());
}

TEST(Allocations, RestAndFillAllocateNothingOnceWarm) {
    OrderBook book;
    std::vector<Trade> out;
    warm_up(book, out);

    const std::size_t before = g_allocations;
    for (OrderId id = kOrders + 1; id <= 2 * kOrders; id += 2) {
        out.clear();
        book.submit_limit(limit(id, Side::Buy, 100, 5), out);
        book.submit_limit(limit(id + 1, Side::Sell, 100, 5), out);  // fills it
    }
    const std::size_t after = g_allocations;

    EXPECT_EQ(after - before, 0u);
    EXPECT_TRUE(book.empty());
}

TEST(Allocations, MarketIocFokAndModifyAllocateNothingOnceWarm) {
    OrderBook book;
    std::vector<Trade> out;
    warm_up(book, out);
    book.submit_limit(limit(1, Side::Sell, 100, 1'000'000), out);
    book.submit_limit(limit(2, Side::Buy, 50, 5), out);

    const std::size_t before = g_allocations;
    for (OrderId id = 10; id < 1'010; ++id) {
        out.clear();
        book.submit_market(id, Side::Buy, 1, out);
        book.submit_ioc(limit(id, Side::Buy, 100, 1), out);
        book.submit_fok(limit(id, Side::Buy, 100, 1), out);
        book.modify(2, 50 + static_cast<Price>(id % 10), 5, out);
    }
    const std::size_t after = g_allocations;

    EXPECT_EQ(after - before, 0u);
    EXPECT_EQ(out.size(), 3u);             // one trade each from market, IOC and FOK
}
