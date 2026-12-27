#include <gtest/gtest.h>

#include <vector>

#include <matchengine/OrderBook.hpp>
#include <matchengine/OrderProtocol.hpp>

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

TEST(Reject, DuplicateRestingIdLeavesTheBookUnchanged) {
    OrderBook book;
    book.submit_limit(limit(3, Side::Buy, 100, 5));     // the original order
    book.submit_limit(limit(3, Side::Buy, 100, 7));     // same id again: must be ignored

    ASSERT_NE(book.level_at(Side::Buy, 100), nullptr);
    EXPECT_EQ(book.level_at(Side::Buy, 100)->total_quantity(), 5);

    EXPECT_TRUE(book.cancel(3));
    EXPECT_TRUE(book.empty());                          // no ghost order left behind
}

TEST(Reject, DuplicateIdDoesNotTradeEvenIfItWouldCross) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Sell, 101, 5));
    book.submit_limit(limit(2, Side::Buy, 100, 5));

    auto trades = book.submit_limit(limit(2, Side::Buy, 101, 5));   // would hit the ask

    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.level_at(Side::Sell, 101)->total_quantity(), 5);
    EXPECT_EQ(book.best_bid().value(), 100);
}

TEST(Reject, IdCanBeReusedOnceTheOrderIsGone) {
    OrderBook book;
    book.submit_limit(limit(1, Side::Buy, 100, 5));
    ASSERT_TRUE(book.cancel(1));
    book.submit_limit(limit(1, Side::Buy, 99, 4));      // cancelled id is free again
    EXPECT_EQ(book.best_bid().value(), 99);

    book.submit_limit(limit(2, Side::Sell, 99, 4));     // fully fills order 1
    book.submit_limit(limit(1, Side::Buy, 98, 3));      // filled id is free again
    EXPECT_EQ(book.best_bid().value(), 98);
    EXPECT_EQ(book.resting_order_count(), 1u);
}

TEST(Reject, SubmitLimitReportsWhyItRefused) {
    OrderBook book;
    std::vector<Trade> out;
    EXPECT_EQ(book.submit_limit(limit(3, Side::Buy, 100, 5), out), RejectReason::None);
    EXPECT_EQ(book.submit_limit(limit(3, Side::Buy, 100, 7), out), RejectReason::DuplicateId);
    EXPECT_TRUE(out.empty());
}

TEST(Reject, ApplyPassesTheReasonThrough) {
    OrderBook book;
    std::vector<Trade> out;
    const Command c = parse_command("LIMIT,3,B,100,5").value();
    EXPECT_EQ(apply(book, c, out), RejectReason::None);
    EXPECT_EQ(apply(book, c, out), RejectReason::DuplicateId);
}

TEST(Reject, LimitPriceOutsideTheBandLeavesTheBookUnchanged) {
    OrderBook book(100, 200);
    std::vector<Trade> out;
    EXPECT_EQ(book.submit_limit(limit(1, Side::Buy,  99, 5), out), RejectReason::PriceOutOfBand);
    EXPECT_EQ(book.submit_limit(limit(2, Side::Sell, 201, 5), out), RejectReason::PriceOutOfBand);
    EXPECT_TRUE(book.empty());
    EXPECT_EQ(book.resting_order_count(), 0u);
}

TEST(Reject, BandEdgesAreAccepted) {
    OrderBook book(100, 200);
    std::vector<Trade> out;
    EXPECT_EQ(book.submit_limit(limit(1, Side::Buy, 100, 5), out), RejectReason::None);
    EXPECT_EQ(book.submit_limit(limit(2, Side::Sell, 200, 5), out), RejectReason::None);
    EXPECT_EQ(book.best_bid().value(), 100);
    EXPECT_EQ(book.best_ask().value(), 200);
}

TEST(Reject, OutOfBandLimitDoesNotTradeEvenIfItWouldCross) {
    OrderBook book(100, 200);
    std::vector<Trade> out;
    book.submit_limit(limit(1, Side::Sell, 150, 5), out);
    EXPECT_EQ(book.submit_limit(limit(2, Side::Buy, 201, 5), out), RejectReason::PriceOutOfBand);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(book.level_at(Side::Sell, 150)->total_quantity(), 5);
}

TEST(Reject, OutOfBandModifyKeepsTheOriginalOrder) {
    OrderBook book(100, 200);
    book.submit_limit(limit(1, Side::Buy, 150, 5));

    EXPECT_FALSE(book.modify(1, 201, 9).has_value());   // refused before the cancel

    EXPECT_EQ(book.best_bid().value(), 150);
    EXPECT_EQ(book.level_at(Side::Buy, 150)->total_quantity(), 5);
}

TEST(Reject, ModifyReportsWhyItRefused) {
    OrderBook book(100, 200);
    std::vector<Trade> out;
    book.submit_limit(limit(1, Side::Buy, 150, 5), out);

    EXPECT_EQ(book.modify(9, 150, 5, out), RejectReason::UnknownId);
    EXPECT_EQ(book.modify(1, 201, 5, out), RejectReason::PriceOutOfBand);
    EXPECT_EQ(book.modify(1, 160, 5, out), RejectReason::None);
    EXPECT_EQ(book.best_bid().value(), 160);
}
