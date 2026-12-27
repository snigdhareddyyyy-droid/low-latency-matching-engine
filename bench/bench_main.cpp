// Single-thread benchmark for the matching engine.
//
// Honest-measurement methodology:
//   * The order stream is generated UP FRONT and excluded from timing.
//   * Throughput times the whole batch with ONE clock pair (per-call clock cost
//     amortized to ~0).
//   * Latency is per-submit with steady_clock. On Windows steady_clock resolves
//     via QueryPerformanceCounter (~100 ns), so sub-µs latencies sit at the
//     resolution floor; rdtsc would be the finer-grained refinement.
//   * A trade checksum is printed so the optimizer cannot elide the work.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include <matchengine/OrderBook.hpp>

#include "workload.hpp"

using namespace matchengine;
using Clock = std::chrono::steady_clock;

namespace {

std::uint64_t pct(const std::vector<std::uint64_t>& sorted, double p) {
    return sorted[static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1))];
}

inline void run_one(OrderBook& book, const Order& o, std::vector<Trade>& buf) {
    book.submit_limit(o, buf);
}

inline void run_one(OrderBook& book, const bench::Op& op, std::vector<Trade>& buf) {
    const Order& o = op.order;
    switch (op.type) {
        case bench::OpType::Limit:
            book.submit_limit(o, buf);
            break;
        case bench::OpType::Market:
            buf = book.submit_market(o.id, o.side, o.quantity);
            break;
        case bench::OpType::Cancel:
            book.cancel(o.id);
            break;
        case bench::OpType::Modify:
            if (auto trades = book.modify(o.id, o.price, o.quantity)) buf = std::move(*trades);
            break;
    }
}

// Run one pre-generated stream twice: once for throughput, once for latency.
template <typename Event>
void run(const char* name, const std::vector<Event>& events) {
    const std::size_t n = events.size();
    std::uint64_t total_trades = 0;
    std::vector<Trade> buf;                 // reused across submits: no per-call allocation
    buf.reserve(64);

    // --- Throughput: one clock pair around the whole batch -----------------
    {
        OrderBook book(9900, 10100);        // tight tick band — the ticked array's premise
        const auto t0 = Clock::now();
        for (const Event& e : events) {
            buf.clear();
            run_one(book, e, buf);
            total_trades += buf.size();
        }
        const auto t1 = Clock::now();
        const double secs = std::chrono::duration<double>(t1 - t0).count();
        std::printf("%-10s Throughput : %.2f M orders/sec  (%llu orders, %.3f s, %llu trades, "
                    "%llu resting at end)\n",
                    name, static_cast<double>(n) / secs / 1e6,
                    static_cast<unsigned long long>(n), secs,
                    static_cast<unsigned long long>(total_trades),
                    static_cast<unsigned long long>(book.resting_order_count()));
    }

    // --- Latency: per-submit timing, exact percentiles from a sorted vector -
    {
        OrderBook book(9900, 10100);
        std::vector<std::uint64_t> lat;
        lat.reserve(n);
        for (const Event& e : events) {
            buf.clear();
            const auto t0 = Clock::now();
            run_one(book, e, buf);
            const auto t1 = Clock::now();
            lat.push_back(static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
            total_trades += buf.size();
        }
        std::sort(lat.begin(), lat.end());
        std::printf("%-10s Latency ns : p50=%llu  p90=%llu  p99=%llu  p999=%llu  max=%llu\n",
                    name,
                    static_cast<unsigned long long>(pct(lat, 0.50)),
                    static_cast<unsigned long long>(pct(lat, 0.90)),
                    static_cast<unsigned long long>(pct(lat, 0.99)),
                    static_cast<unsigned long long>(pct(lat, 0.999)),
                    static_cast<unsigned long long>(lat.back()));
    }

    std::printf("%-10s (checksum trades=%llu)\n", name, static_cast<unsigned long long>(total_trades));
}

} // namespace

int main() {
    constexpr std::size_t N = 1'000'000;
    run("limit-only", bench::make_orders(N, 9900, 10100));
    run("mixed",      bench::make_mixed_ops(N, 9900, 10100));   // 60/25/10/5 limit/cancel/market/modify
    return 0;
}
