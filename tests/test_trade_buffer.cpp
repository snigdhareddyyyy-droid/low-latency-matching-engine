#include <gtest/gtest.h>

#include <vector>

#include <matchengine/OrderBook.hpp>

using namespace matchengine;

namespace {

Order limit(OrderId id, Side side, Price price, Quantity qty, SeqNum seq = 0) {
    Order o;
    o.id       = id;
    o.side     = side;
    o.type     = OrderType::Limit;
    o.price    = price;
    o.quantity = qty;
    o.sequence = seq;
    return o;
}

} // namespace

TEST(TradeBuffer, OutParamAppendsTrades) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 100, 5));

    std::vector<Trade> out;
    book.submit_limit(limit(2, Side::Buy, 100, 5), out);   // crosses the resting ask
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].price, 100);
    EXPECT_EQ(out[0].quantity, 5);
}

TEST(TradeBuffer, CallerClearsToGetPerSubmitTrades) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 100, 5));
    book.submit_limit(limit(2, Side::Sell, 101, 5));

    std::vector<Trade> out;
    book.submit_limit(limit(3, Side::Buy, 100, 5), out);   // 1 trade @100
    ASSERT_EQ(out.size(), 1u);

    out.clear();                                           // reuse the buffer
    book.submit_limit(limit(4, Side::Buy, 101, 5), out);   // 1 trade @101
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].price, 101);
}

TEST(TradeBuffer, WithoutClearTheBufferAccumulates) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 100, 5));
    book.submit_limit(limit(2, Side::Sell, 101, 5));

    std::vector<Trade> out;
    book.submit_limit(limit(3, Side::Buy, 100, 5), out);   // appends 1
    book.submit_limit(limit(4, Side::Buy, 101, 5), out);   // appends 1 more (no clear)
    EXPECT_EQ(out.size(), 2u);
}

TEST(TradeBuffer, ReturningOverloadStillWorks) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 100, 5));

    auto trades = book.submit_limit(limit(2, Side::Buy, 100, 5));   // convenience overload
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].quantity, 5);
}

TEST(TradeBuffer, EveryOrderTypeAppendsToTheSameBuffer) {
    OrderBook book;
    std::vector<Trade> out;
    book.submit_limit(limit(1, Side::Sell, 100, 20), out);
    book.submit_limit(limit(2, Side::Buy, 99, 5), out);

    book.submit_market(3, Side::Buy, 5, out);
    book.submit_ioc(limit(4, Side::Buy, 100, 5), out);
    EXPECT_TRUE(book.submit_fok(limit(5, Side::Buy, 100, 5), out));
    EXPECT_EQ(book.modify(2, 100, 5, out), RejectReason::None);

    ASSERT_EQ(out.size(), 4u);
    EXPECT_EQ(out[0].buy_order_id, 3u);
    EXPECT_EQ(out[1].buy_order_id, 4u);
    EXPECT_EQ(out[2].buy_order_id, 5u);
    EXPECT_EQ(out[3].buy_order_id, 2u);
    EXPECT_TRUE(book.empty());
}

TEST(TradeBuffer, KilledFokReturnsFalseAndAppendsNothing) {
    OrderBook book;
    std::vector<Trade> out;
    book.submit_limit(limit(1, Side::Sell, 100, 5), out);

    EXPECT_FALSE(book.submit_fok(limit(2, Side::Buy, 100, 6), out));
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(book.level_at(Side::Sell, 100)->total_quantity(), 5);
}
