# Low-Latency Matching Engine

[![License: MIT](https://img.shields.io/github/license/snigdhareddyyyy-droid/low-latency-matching-engine)](LICENSE)

A price-time-priority **limit-order-book matching engine** in C++20: about
**10 M orders/s** on one thread, with no heap allocation per order once warm, and 93
tests.

## What it does

The engine takes a stream of orders, keeps a two-sided order book, and turns crossing
orders into trades. The best price matches first, and at the same price the earliest
order matches first (**price-time priority**). Partial fills are supported.

| Order | Behaviour |
|---|---|
| LIMIT | matches what it can, the rest waits in the book |
| MARKET | matches at any price, the rest is discarded |
| IOC | matches what it can at its limit price, the rest is discarded |
| FOK | fills completely right now, or does nothing |
| CANCEL | removes a waiting order in O(1) |
| MODIFY | cancels and re-enters, so the order goes to the back of the queue |

## Architecture

```mermaid
flowchart LR
    subgraph feed["Feed thread (producer)"]
        SRC["order file / generator"] --> PARSE["protocol parser"]
    end

    PARSE -->|orders| RING["lock-free SPSC ring"]

    subgraph match["Matching thread (single-threaded, deterministic)"]
        ENGINE["OrderBook"]
        IDX["OrderIndex<br/>flat hash table, O(1) cancel"]
        BIDS["bids: ticked array<br/>+ best-bid index"]
        ASKS["asks: ticked array<br/>+ best-ask index"]
        LVL["PriceLevel<br/>intrusive FIFO list"]
        POOL["OrderPool<br/>object pool"]

        ENGINE --- IDX
        ENGINE --> BIDS
        ENGINE --> ASKS
        BIDS --> LVL
        ASKS --> LVL
        LVL --> POOL
    end

    RING -->|orders| ENGINE
    ENGINE -->|trades| TRADES["trades"]
    ENGINE -->|BBO / depth| QUERIES["queries"]
    STRAT["backtester + strategy"] -. observes .-> ENGINE
```

Matching is **single-threaded and deterministic**: the same input always gives the same
trades. The feed thread only produces orders and hands them over through the ring.
See [`docs/architecture.md`](docs/architecture.md) for each component and
[`docs/design-decisions.md`](docs/design-decisions.md) for the reasoning.

## Design highlights

- **Ticked-array book.** One price level per tick in a flat array, so finding a level is
  an array lookup. The book covers a fixed price band.
- **Intrusive FIFO list per level**, with nodes from an object pool, so an order can be
  removed from the middle of a queue in O(1).
- **Flat order-id index** (`OrderIndex.hpp`). An open-addressing hash table with 16-byte
  slots, linear probing and shift-back erase.
- **No heap allocation per order once warm**, for every order type. The pool, index and
  trade buffer grow only when they reach a new peak size.
  `tests/test_allocations.cpp` checks this by counting calls to `operator new`.
- **Bad ids and prices are rejected.** An id that is already waiting,
  an unknown id in a modify, or a price outside the band returns a `RejectReason` and
  leaves the book unchanged.
- **Numbered trades.** Each book stamps its trades 1, 2, 3, ... in execution order.
- **Integer-tick prices**, never floating point.
- **Lock-free single-producer/single-consumer ring** between the feed and matching threads.
- **Text protocol parser, file replay, and a small strategy backtester** with P&L.

## Build

You need a C++20 compiler (GCC, Clang or MSVC), CMake 3.20+ and Ninja. GoogleTest is
downloaded automatically.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

To hunt for memory errors, use a Debug build with sanitizers:

```bash
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

## Try it

```bash
./build/tools/match_cli examples/sample_orders.txt   # replay a script
./build/tools/match_cli                              # type orders yourself (HELP, BOOK, QUIT)
./build/bench/bench_engine                           # throughput and latency
./build/bench/feed_pipeline                          # two threads over the ring
./build/bench/backtest_demo                          # toy strategy with P&L
```

On Windows the programs end in `.exe`.

The end of the output for [`examples/sample_orders.txt`](examples/sample_orders.txt),
with notes added on the right:

```
  TRADE  5 @ 101   (buy #5 / sell #2)             <- sweeps the best ask first
  TRADE  5 @ 102   (buy #5 / sell #1)             <- then the next level
  TRADE  3 @ 99   (buy #3 / sell #6)              <- market sell hits the best bid
  cancelled #4
  rests  5 @ 100  (order #3, back of the queue)   <- modify loses its place

applied 8 commands, 3 trades

final   ------ book (top 5) ------
             BID  |  ASK
         5 @ 100  |  102 @ 3
  BBO: 100 / 102   (spread 2)
```

## Benchmarks

One thread, 1,000,000 orders in a 201-tick band, fixed random seed. "Original" is the
engine this project started from (see [Credits](#credits)), run on the same orders.
Both produce the same number of trades.

| Workload | Engine | Throughput | p50 | p99 |
|---|---|---:|---:|---:|
| limit-only | original | 6.90 M/s      | 96 ns  | 728 ns |
| limit-only | current  | **10.36 M/s** | 163 ns | 490 ns |
| mixed      | original | 5.41 M/s      | 161 ns | 1021 ns |
| mixed      | current  | **11.27 M/s** | 195 ns | 633 ns |

*Mixed* is 60% limit, 25% cancel, 10% market and 5% modify, with every cancel and modify
aimed at an order that is really waiting. Nearly all of the gain comes from replacing
`std::unordered_map` with the flat index. The trade-off is that the median single call
got slower, while throughput and p99 improved.

How it was measured: GCC 13.3 `-O3` on a shared 4-core Linux cloud VM, median of 25
interleaved runs. That machine is noisy (current limit-only runs ranged from 6.9 to
11.9 M/s), so measure on your own before comparing. Orders are generated before the
clock starts, throughput times the whole batch once, and latency times each call with
`steady_clock`. The maximum is left out of the table because it mostly reflects the
operating system.

`feed_pipeline` reaches about 6.1 M orders/s on the same machine. That is slower than one
thread because the orders are already generated, so the ring is pure overhead. A real
feed would use that thread to parse incoming data.

## Known limits

- One symbol per book, and prices must fit inside a fixed band.
- Ids are checked against waiting orders only, so the id of a filled or cancelled order
  can be used again.
- No execution reports, self-trade prevention, fees, or stop and iceberg orders yet.
- The backtester ignores fees, latency and market impact, and its demo uses random
  orders, so its P&L means nothing.

## Layout

| Path | Contents |
|---|---|
| `include/matchengine/` | the engine (header-only matching core) |
| `src/` | text protocol parser |
| `tests/` | GoogleTest unit tests |
| `bench/` | benchmark, feed pipeline and backtest demo |
| `tools/` | `match_cli` |
| `examples/` | sample order script |
| `docs/` | architecture and design notes |

## License

MIT, see [LICENSE](LICENSE).

## Credits

This project extends [Match_Engine](https://github.com/Hridye5h/Match_Engine) by
**Hridyesh Kumar** ([@Hridye5h](https://github.com/Hridye5h)), who wrote the original
engine: the order book, object pool, SPSC ring, protocol parser, backtester and command-line
tool. Added here: order rejection, the flat order-id index, trade numbering, allocation-free
calls for every order type, the mixed benchmark, and the tests for them.
