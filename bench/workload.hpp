#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include <matchengine/Order.hpp>
#include <matchengine/OrderBook.hpp>
#include <matchengine/Types.hpp>

namespace bench {

// Generate a deterministic stream of limit orders: random side, prices uniform
// across [lo, hi] ticks, quantities 1..100. Fixed PRNG seed so before/after runs
// (and the single-thread vs pipeline harnesses) use the identical stream.
inline std::vector<matchengine::Order>
make_orders(std::size_t n, matchengine::Price lo, matchengine::Price hi) {
    using namespace matchengine;

    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int>      side_d(0, 1);
    std::uniform_int_distribution<Price>    price_d(lo, hi);
    std::uniform_int_distribution<Quantity> qty_d(1, 100);

    std::vector<Order> orders;
    orders.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        Order o;
        o.id       = static_cast<OrderId>(i + 1);
        o.side     = side_d(rng) ? Side::Buy : Side::Sell;
        o.type     = OrderType::Limit;
        o.price    = price_d(rng);
        o.quantity = qty_d(rng);
        o.sequence = i + 1;
        orders.push_back(o);
    }
    return orders;
}

enum class OpType : std::uint8_t { Limit, Market, Cancel, Modify };

struct Op {
    OpType             type = OpType::Limit;
    matchengine::Order order;   // Cancel uses only id; Modify uses id, price, quantity
};

// Generate a deterministic mixed stream: 60% limit, 25% cancel, 10% market and 5%
// modify. Every cancel/modify targets a random order that is really resting at that
// point (we run the stream through a scratch book while generating it), so the
// id-index and the cancel path get real work. A limit order is generated instead
// when nothing is resting. Buys are priced from the bottom of the band to just above
// the middle and sells the other way round, so most orders rest and the book gets
// deep, as in a real market; uniform prices would leave it almost empty.
inline std::vector<Op>
make_mixed_ops(std::size_t n, matchengine::Price lo, matchengine::Price hi) {
    using namespace matchengine;

    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int>      kind_d(0, 99);
    std::uniform_int_distribution<int>      side_d(0, 1);
    const Price mid     = lo + (hi - lo) / 2;
    const Price overlap = (hi - lo) / 20;     // how far past the middle a price can reach
    std::uniform_int_distribution<Price>    buy_price_d(lo, mid + overlap);
    std::uniform_int_distribution<Price>    sell_price_d(mid - overlap, hi);
    std::uniform_int_distribution<Quantity> qty_d(1, 100);

    OrderBook sim(lo, hi);
    std::vector<OrderId> candidates;          // may hold filled ids; dropped lazily

    std::vector<Op> ops;
    ops.reserve(n);
    OrderId next_id = 1;
    while (ops.size() < n) {
        const int kind = kind_d(rng);
        Op op;
        op.order.side     = side_d(rng) ? Side::Buy : Side::Sell;
        op.order.price    = op.order.side == Side::Buy ? buy_price_d(rng) : sell_price_d(rng);
        op.order.quantity = qty_d(rng);

        if (kind >= 60 && kind < 90) {        // cancel or modify a live order
            op.type = kind < 85 ? OpType::Cancel : OpType::Modify;
            bool found = false;
            while (!found && !candidates.empty()) {
                std::uniform_int_distribution<std::size_t> pick(0, candidates.size() - 1);
                const std::size_t i = pick(rng);
                op.order.id = candidates[i];
                found = op.type == OpType::Cancel
                    ? sim.cancel(op.order.id)
                    : sim.modify(op.order.id, op.order.price, op.order.quantity).has_value();
                if (!found || op.type == OpType::Cancel) {
                    candidates[i] = candidates.back();
                    candidates.pop_back();
                }
            }
            if (found) {
                ops.push_back(op);
                continue;
            }
        }

        op.order.id = next_id++;
        if (kind >= 90) {
            op.type       = OpType::Market;
            op.order.type = OrderType::Market;
            sim.submit_market(op.order.id, op.order.side, op.order.quantity);
        } else {
            op.type = OpType::Limit;
            sim.submit_limit(op.order);
            candidates.push_back(op.order.id);
        }
        ops.push_back(op);
    }
    return ops;
}

} // namespace bench
