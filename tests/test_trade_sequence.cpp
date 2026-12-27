#include <gtest/gtest.h>

#include <vector>

#include <matchengine/OrderBook.hpp>

using namespace matchengine;

namespace {

Order limit(OrderId id, Side side, Price price, Quantity qty) {
    Order o;
    o.id       = id;
    o.side     = side;
    o.type     = OrderType::Limit;
    o.price    = price;
    o.quantity = qty;
    return o;
}

} // namespace

TEST(TradeSequence, CountsUpFromOneWithinASweep) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 100, 5));
    book.submit_limit(limit(2, Side::Sell, 101, 5));
    book.submit_limit(limit(3, Side::Sell, 102, 5));

    const auto trades = book.submit_limit(limit(4, Side::Buy, 102, 15));

    ASSERT_EQ(trades.size(), 3u);
    EXPECT_EQ(trades[0].sequence, 1u);
    EXPECT_EQ(trades[1].sequence, 2u);
    EXPECT_EQ(trades[2].sequence, 3u);
}

TEST(TradeSequence, ContinuesAcrossEveryKindOfOrder) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 100, 50));

    EXPECT_EQ(book.submit_limit(limit(2, Side::Buy, 100, 5)).at(0).sequence, 1u);
    EXPECT_EQ(book.submit_market(3, Side::Buy, 5).at(0).sequence, 2u);
    EXPECT_EQ(book.submit_ioc(limit(4, Side::Buy, 100, 5)).at(0).sequence, 3u);
    EXPECT_EQ(book.submit_fok(limit(5, Side::Buy, 100, 5)).at(0).sequence, 4u);

    book.submit_limit(limit(6, Side::Buy, 99, 5));                 // rests: no number used
    EXPECT_EQ(book.modify(6, 100, 5).value().at(0).sequence, 5u);
}

TEST(TradeSequence, EachBookHasItsOwnCounter) {
    OrderBook a, b;
    for (OrderBook* book : {&a, &b}) {
        book->submit_limit(limit(1, Side::Sell, 100, 5));
        EXPECT_EQ(book->submit_market(2, Side::Buy, 5).at(0).sequence, 1u);
    }
}
