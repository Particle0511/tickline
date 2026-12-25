# Design notes

## Order book (include/tickline/order_book.hpp)
Passive book: it applies ITCH add, execute, cancel, delete and replace events; it never matches.
- Each side is one contiguous `std::vector<PriceLevel>` sorted so the best price is at the
  back. Feed activity clusters near the top of the book, so inserts and erases there move few
  elements, and scans stay cache-friendly. A binary search finds a level.
- Each level keeps its orders in a FIFO line: doubly linked nodes in a pool with a free list,
  and the level stores the head and tail. A new order joins the back, a partial cancel or
  execution keeps its place, a delete unlinks the node in O(1), and a replace is a delete plus
  an add, so the order goes to the back and loses priority. `qty_ahead(id)` walks the line
  from the head (O(orders at that price)); `queue_at(side, price)` returns the whole line.
- Order lookup goes through `OrderTable`, a flat table (below), whose entry holds the side,
  price and node index. The node holds the order's id and remaining quantity, so quantity has
  one source of truth.
- Invalid operations (unknown id, zero quantity, over-cancel, duplicate id) return false and
  change nothing. The replay must report 0 of them on clean data.
- `check_invariants()` audits level ordering, every link, counts and sums; tests and the
  fuzzers call it.

## Flat order table (include/tickline/order_table.hpp)
Chosen after profiling: `std::unordered_map::find` and `erase` were about 47% of runtime.
- Open addressing, linear probing, power-of-two capacity, Fibonacci hashing (multiply, take the
  high bits), load factor at most 0.5.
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
1. A deliberately simple reference book (`tests/reference_book.hpp`) is the oracle, including
   queue order and shares ahead.
2. Differential fuzz tests drive both books with millions of random valid and invalid
   operations, comparing best prices, depth, counts, queue contents and invariants.
3. libFuzzer targets (`fuzz/`): arbitrary bytes into the ITCH decoder and a book (counters must
   add up, nothing may crash), and byte-driven differential testing of the two books.
4. ASan and UBSan on all tests; TSan on all tests including thread stress tests.
5. Full-day real-data replay must report 0 malformed messages and 0 rejects.
6. Benchmarks that matter are compared with interleaved A/B runs from builds of the same tools;
   results that could not be reproduced are discarded.

## Known gaps / future work
- Passive-order fill simulation using the queue positions (the book now provides them).
- Measure on bare metal or an isolated core to report tail latency.
- Profile the 3-to-4-shard plateau and rebalance shards by load instead of `locate % shards`.
- Profile the per-event cost of the queue nodes.