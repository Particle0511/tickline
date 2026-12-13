# Design notes

## Order book (include/tickline/order_book.hpp)
Passive book: it applies ITCH add, execute, cancel, delete and replace events; it never matches.
- Each side is one contiguous `std::vector<PriceLevel>` sorted so the best price is at the
  back. Feed activity clusters near the top of the book, so inserts and erases there move few
  elements, and scans stay cache-friendly. A binary search finds a level.
- Order lookup goes through `OrderTable`, a flat table (below).
- Invalid operations (unknown id, zero quantity, over-cancel, duplicate id) return false and
  change nothing. The replay must report 0 of them on clean data.
- A replace is a delete plus an add, so the order loses time priority.

## Flat order table (include/tickline/order_table.hpp)
Chosen after profiling: `std::unordered_map::find` and `erase` were about 47% of runtime.
- Open addressing, linear probing, power-of-two capacity, Fibonacci hashing (multiply, take the
  high bits), load factor at most 0.5, 24-byte entries.
- Deletion uses backward shift instead of tombstones, so probe lengths do not degrade over a
  long replay.
- Pre-sized to the expected number of open orders; growth exists but a mid-run rehash showed up
  as a 78 ms outlier in an early benchmark, which is why the benchmarks pre-size.
- `UINT64_MAX` is reserved as the empty-slot key.

## SPSC queue (include/tickline/spsc_queue.hpp)
Bounded ring buffer, one producer thread and one consumer thread.
- `head_` and `tail_` are free-running counters; the slot is `counter & mask`.
- Producer: relaxed load of its own `tail_`, writes the slot, then release-stores `tail_`.
  Consumer: acquire-loads `tail_`, reads the slot, then release-stores `head_`. The release/acquire
  pair guarantees the consumer sees the slot contents before it sees the new `tail_`.
- Each side caches the other side's counter and refreshes it only when the cache says full or
  empty, so the common path touches no shared cache line.
- `head_`, `tail_` and the read-only fields sit on separate 64-byte cache lines to avoid false sharing.
- Tested: a model test against `std::deque`, two-thread stress tests with sequence and
  integrity checks on a 2-slot and a 1024-slot queue, and ThreadSanitizer runs.

## Sharded pipeline (tools/pipeline_e2e.cpp)
One parser thread decodes ITCH and routes each event by `locate % shards` to a per-shard SPSC queue,
32 events per queue slot (batching cuts the per-event cross-core cost). Each shard thread owns a
disjoint set of books, so books need no locks and each book still sees its events in order.
Verification: every run's final state (checksum over all books, applied, rejected and open-order
counts) must equal the single-thread run. Throughput plateaus at 3 to 4 shards; the cause was
not profiled.

## Backtester (include/tickline/backtest.hpp)
- Signal: order-book imbalance over the top 3 levels. Taker orders arrive after a fixed latency and
  walk the displayed book; exit after a fixed hold.
- No look-ahead: a pending order fills against the book as it stood before the event that
  triggers its arrival.
- Safeguards: split by half-day, a control run with the signal inverted, and a trade count and
  t-statistic. Hand-computed unit tests cover fills, fees and the summary statistics.

## Verification strategy
1. A deliberately simple reference book (`tests/reference_book.hpp`) is the oracle.
2. Differential fuzz tests drive both books with millions of random valid and invalid
   operations, comparing best prices, depth and counts after every step.
3. ASan and UBSan on all tests; TSan on all tests including thread stress tests.
4. Full-day real-data replay must report 0 malformed messages and 0 rejects.
5. Benchmarks are compared against a baseline built from the same tools; results that could not
   be reproduced are discarded.

## Known gaps / future work
- Queue-position model and passive (market-making) simulation.
- Measure on bare metal or an isolated core to report tail latency.
- Profile the 3-to-4-shard plateau and rebalance shards by load instead of `locate % shards`.
- Fuzz the ITCH parser with libFuzzer/AFL++ on corrupted and truncated input.