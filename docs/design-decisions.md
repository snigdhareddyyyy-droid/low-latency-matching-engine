# Design decisions — interview cheat-sheet

A revise-before-interviews summary of *why* the engine is built the way it is.
Every entry is a "why did you do it that way?" you should be able to defend.

## 1. Architecture at a glance

- **Single-threaded, deterministic matching core.** Matching is a *total order* of
  events; locks/parallelism would destroy determinism and add latency. Real
  exchanges shard **across** symbols and keep each book single-threaded **within**.
- **Header-only matching core** (`include/matchengine/`), so the hot path inlines into
  its callers. Only the text-protocol parser is compiled separately (`src/`).
- Pieces: `Order` → `PriceLevel` (one price, FIFO) → `OrderBook` (one array of levels
  per side + an order-id index). Matching logic is the free function `match_at_level`.

## 2. Numeric representation

| Choice | Why |
|---|---|
| **Price = `int64` ticks**, never `double` | Exactness (`0.1+0.2 != 0.3`), determinism, faster compares |
| **`Quantity` = *signed* `int64`** | An over-fill would show up as a negative number; unsigned would wrap to a huge one and hide the bug |
| **`SeqNum` monotonic counter** | Deterministic & replayable, unlike wall-clock. Numbers the trades (`Trade.sequence`). `Order.sequence` is only carried along: the matcher never reads it, queue position is what gives time priority |

## 3. Data structures & complexity

| Structure | Choice | Why |
|---|---|---|
| Price levels (per side) | Ticked array: `vector<PriceLevel>`, index = `price - min_price`, plus a running best index | O(1) to find any level or the best one; contiguous memory |
| Orders within a level | Intrusive doubly-linked FIFO of `OrderNode`s | O(1) push-back, pop-front and unlink from the middle |
| Node memory | `OrderPool`: `std::deque` + free-list | Nodes are recycled, and a deque never moves them, so an `OrderNode*` stays valid |
| Order-id index | `OrderIndex`: flat hash table, id → `OrderNode*` | O(1) locate for cancel/modify, no allocation per order |

| Operation | Cost | Notes |
|---|---|---|
| BBO | **O(1)** | read the best index |
| Submit limit | **O(1 + k)** | k fills, plus a re-scan for each best level emptied |
| Each fill | **O(1)** | front peek + pop/reduce |
| Cancel | **O(1)** | plus a re-scan if it empties the best level |
| Modify | cancel + submit | |
| Re-scan for the next best | O(gap), at most O(band) | usually one step; slow only when the book is sparse |
| Depth (top-k) | O(ticks walked) | cached `total_quantity` per level; empty ticks are skipped one by one |

The hash index is O(1) on average, and the pool and index occasionally allocate when
the number of resting orders reaches a new peak. The first version of the engine used
`std::map` + `std::list`; §8 has the measurements that led here.

## 4. Price-time priority — how it's enforced

- **Price:** matching always starts at the best level of the opposite side
  (`best_ask_idx_` / `best_bid_idx_`), moves to the next best when it empties, and
  stops at the first level that no longer crosses.
- **Time:** within a level, list order *is* arrival order — match from the front
  (oldest), append at the back (newest).
- **Execution price = the resting (passive) order's price.** Price improvement
  goes to the aggressor (buy @105 hitting an ask @100 trades at **100**).

## 5. O(1) cancel + the index-sync hook

- `cancel(id)`: hash lookup → `OrderNode*` → unlink from its level → return the node
  to the pool. The side and price come from the node itself. If that emptied the
  *best* level, scan for the next non-empty one. The pointer is safe to keep because
  `OrderPool` never moves a node.
- **The sync problem:** when matching *fully* fills a resting order it is popped,
  so its index entry must be erased at that instant — done via a **template hook**
  passed into `match_at_level` (zero overhead when unused; one matching
  implementation, no duplication). A *partial* fill leaves the order in place, so
  no hook fires. Skipping this would let a later `cancel` touch a recycled node,
  which may already hold a different order.

## 6. Order types — the one-line insight for each

- **LIMIT:** match, then rest the remainder. Matching *before* resting guarantees
  the book is **never crossed**.
- **MARKET:** an infinitely-aggressive limit (±∞ sentinel price) → reuses the same
  walk; the only difference is it **never rests** the remainder.
- **IOC:** a limit that refuses to rest — match what's available, cancel the rest.
- **FOK:** a non-mutating dry-run (`can_fully_fill`) sums crossable quantity
  best-first; only if it covers the full size do we execute (as IOC). Safe without
  a lock *because* the core is single-threaded.
- **MODIFY:** cancel + re-submit → **forfeits time priority** (re-enters at the
  back), so you can't amend your way to the front of the queue.

### Why a flat hash table and not `std::unordered_map`

`unordered_map` allocates a heap node for every entry, so each resting order cost a
`malloc` and each departing one a `free`. `OrderIndex` keeps `{id, node*}` slots in one
array: linear probing, at most half full, and erase shifts entries back instead of
leaving "deleted" markers. The side and price are read from the node itself, so a slot
is only 16 bytes (four per cache line). The array still allocates when it **doubles**,
so a new peak number of resting orders causes one slow call.

## 7. Deliberate simplifications (and how I'd extend them)

- **Ids are only checked against RESTING orders.** `submit_limit` rejects an id
  that is already in the book (`RejectReason::DuplicateId`), because a second index
  entry would overwrite the first and leave an order nobody could cancel. Ids of
  filled or cancelled orders may be reused: remembering every id ever seen would
  need unbounded memory. The check costs one hash lookup per submit.
- **A limit price outside the band is rejected** (`RejectReason::PriceOutOfBand`),
  even if the order could have traded first. It used to be only an `assert`, which
  a Release build removes, so a bad price indexed past the end of the level array.
  Rule of thumb: `assert` is for our own bugs, a returned error is for bad input.
- **`Trade.sequence` numbers trades only** — 1, 2, 3, ... per book, in execution
  order, so a consumer can sort trades and spot a missing one. Rests, cancels and
  rejects get no number; numbering every event belongs with execution reports.
- **Every order type has two forms.** One appends trades to the caller's buffer and
  allocates nothing once that buffer is big enough; `apply()`, the `Router`, the CLI
  and the benchmark all use it. The other returns a fresh `std::vector<Trade>` and is
  there for convenience in tests.
- **Levels: started as `std::map` (O(log L)), now a ticked array (O(1))** — see §8.
  The map remains the right choice for an unbounded / sparse price space.
- **Self-trade prevention, fees, multiple symbols** — out of scope; each is an
  additive layer on this core.

## 8. Performance (Phase 3) — measure first, then optimize

Started from a correct `std::map` + `std::list` engine and optimized against a
baseline. Single thread, 1M limit orders in a bounded tick band, GCC 16.1 `-O3`.
Each row is an independent, reproducible before/after:

| Stage | Throughput | p99 | p999 |
|---|---:|---:|---:|
| Baseline (`std::map` + `std::list`)   | 4.53 M/s      | 800 ns | 2.0 µs |
| + arena pool & intrusive list         | 5.57 M/s      | 700 ns | 1.9 µs |
| + trade-buffer reuse (out-param)      | 9.53 M/s      | 400 ns | 0.9 µs |
| + ticked-array book (O(1) levels)     | **12.99 M/s** | 400 ns | 1.0 µs |

Why each helped:
- **Arena pool + intrusive list** — one `malloc`/`free` per resting order
  vanishes; the hot path is allocation-free and recycled nodes stay cache-warm.
  (The O(1) cancel handle becomes an `OrderNode*` instead of a list iterator.)
- **Trade-buffer reuse** — the biggest single win. Returning `vector<Trade>` per
  call meant ~1M allocations; an out-parameter buffer reuses one block.
- **Ticked array** — O(log L)→O(1) level access, but with L≈201 the real win is
  cache locality: walking a contiguous array beats pointer-chasing a red-black
  tree. Caveat: it relies on a *bounded* band; a sparse/unbounded price space
  favours the map.

Measurement honesty: throughput is timed as one batch; per-op latency uses
`steady_clock` (~100 ns resolution floor → p50 is resolution-limited); the
multi-ms `max` is a Windows scheduler quantum, so we quote percentiles, not max.
