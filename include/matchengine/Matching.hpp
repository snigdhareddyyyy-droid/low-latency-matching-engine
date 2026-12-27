#pragma once

#include <algorithm>
#include <vector>

#include "PriceLevel.hpp"
#include "Types.hpp"

namespace matchengine {

// Does an incoming order cross a resting order at `resting_price`?
//   - incoming BUY  crosses a resting ASK  when ask <= buy_limit
//   - incoming SELL crosses a resting BID  when bid >= sell_limit
// (Limit orders only for now; Market orders — which cross any price — arrive in
// a later Phase 2 increment.)
inline bool crosses(Side incoming_side, Price incoming_price, Price resting_price) noexcept {
    return incoming_side == Side::Buy ? (resting_price <= incoming_price)
                                      : (resting_price >= incoming_price);
}

// Match an incoming order against ONE price level holding resting orders on the
// OPPOSITE side, consuming from the front (oldest first == time priority).
// Appends one Trade per fill and mutates both `incoming.quantity` and the level.
//
// `on_resting_filled(OrderId)` is invoked at the moment a resting order is FULLY
// filled and removed. The OrderBook uses this hook to keep its order_id ->
// location index in sync as matching eats resting orders. A PARTIAL fill leaves
// the order in place (same list node, same iterator), so no hook fires. Because
// the callable is a template parameter rather than a std::function, the no-op
// case (see the 3-argument overload) compiles away to nothing.
//
// `last_sequence` is the number of the most recent trade. Each fill increments it
// and stamps the new value on the Trade. The caller owns the counter, so numbering
// carries on from one level, and one order, to the next.
template <typename OnRestingFilled>
inline void match_at_level(Order& incoming, PriceLevel& level,
                           std::vector<Trade>& trades, SeqNum& last_sequence,
                           OnRestingFilled on_resting_filled) {
    if (level.empty() || !crosses(incoming.side, incoming.price, level.price())) {
        return;
    }

    while (incoming.quantity > 0 && !level.empty()) {
        const Order& resting = level.front();           // oldest resting order
        const Quantity fill   = std::min(incoming.quantity, resting.quantity);

        Trade t;
        t.price    = level.price();                     // execute at the resting price
        t.quantity = fill;
        t.sequence = ++last_sequence;
        if (incoming.side == Side::Buy) {
            t.buy_order_id  = incoming.id;
            t.sell_order_id = resting.id;
        } else {
            t.buy_order_id  = resting.id;
            t.sell_order_id = incoming.id;
        }
        trades.push_back(t);

        incoming.quantity -= fill;
        if (fill == resting.quantity) {
            on_resting_filled(resting.id);              // notify BEFORE pop (id still valid)
            level.pop_front();                          // resting fully filled
        } else {
            level.reduce_front(fill);                   // resting partially filled, stays
        }
    }
}

// Convenience overload with no hook — used by tests and any matching that does
// not maintain an external index. Trades are numbered from 1 within the call.
inline void match_at_level(Order& incoming, PriceLevel& level, std::vector<Trade>& trades) {
    SeqNum last_sequence = 0;
    match_at_level(incoming, level, trades, last_sequence, [](OrderId) noexcept {});
}

} // namespace matchengine
