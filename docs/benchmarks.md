# Benchmarks

Hardware: Intel Core 5 120U (low-power laptop CPU), 12 logical CPUs as seen from WSL2
(Ubuntu 24.04) on Windows. Compiler: g++ 13.3, -O3, C++20. Runs pinned with `taskset`; the
mapping of WSL CPUs to physical cores is not verified.

Method: events decoded to memory first (single-book benchmarks) or parsed on the fly
(pipeline); throughput is the median of 3 to 7 runs. The environment has millisecond-scale OS
stalls (see `tools/jitter_probe`), so tail latencies (p99 and above, max) are NOT reported as
properties of Tickline. Per-event latency below p90 is reliable.

Measurement lesson: back-to-back before/after runs on this machine drifted by 10% or more
between sessions, and one run (median 11.9 M events/s against a best of 21.3) was visibly
disturbed. Comparisons that matter use interleaved A/B runs (alternating the two builds, order
reversed each round, 20 s cool-down).

Synthetic feeds come from `tools/gen_feed` (never crossed) and are NOT real market data.
Real data: NASDAQ BX TotalView-ITCH 5.0 sample, 2019-01-30, symbol SMH
(82.8M messages, 74.2M book events, 0 malformed, 0 rejected by the book).

## 1. Flat open-addressing order table (replaces std::unordered_map)

| Feed | Before | After | Throughput |
|---|---|---|---|
| Synthetic, 5k resting orders | 18.89 M events/s (52.9 ns) | 28.76 M events/s (34.8 ns) | 1.52x |
| Synthetic, 50k resting orders | 16.96 M events/s (59.0 ns) | 26.98 M events/s (37.1 ns) | 1.59x |
| Real BX, SMH | 25.50 M events/s (39.2 ns) | 34.90 M events/s (28.7 ns) | 1.37x |

Why: the profile of the old build showed `unordered_map::find`/`erase` at about 47% of
runtime. The replacement uses linear probing in one contiguous array, power-of-two capacity
with Fibonacci hashing, backward-shift deletion and a load factor of at most 0.5.
Correctness: differential fuzz tests against a reference book and against
`std::unordered_map`, plus ASan/UBSan. (These were sequential before/after runs on the same
session, so treat the ratios as indicative.)

## 2. Lock-free SPSC queue

- Correctness: model test against `std::deque`, two-thread stress tests with sequence
  checking, clean under ThreadSanitizer.
- Median queue transit about 116-149 ns at 200k-1M events/s (`pipeline_bench`, paced,
  measured from scheduled release time to avoid coordinated omission).
- Handoff cost on a single book thread about 15-18 ns per event, so a plain two-stage pipeline
  is slower than one thread when the book work dominates (measured 0.78-0.85x).

## 3. Parser thread -> symbol-sharded book threads (full BX day)

Measured with the book before per-price queues:

| Configuration | Time | Throughput | vs single thread |
|---|---|---|---|
| Parse + decode only (floor) | 0.79-0.88 s | 95-106 M frames/s | n/a |
| Single thread, parse + books | 3.46-3.70 s | 22.4-23.9 M frames/s | 1.00x |
| 1 parser + 1 book thread | 3.39 s | 24.4 M frames/s | 1.02x |
| 1 parser + 2 book threads | 2.35 s | 35.2 M frames/s | 1.55x |
| 1 parser + 3 book threads | 1.91 s | 43.5 M frames/s | 1.94x |
| 1 parser + 4 book threads | 1.95 s | 42.6 M frames/s | 1.88x |

Re-measured later, 3 shards, run back to back: old book 3.35 s -> 1.89 s (1.78x); book with
per-price queues 3.77 s -> 2.00 s (1.89x). All runs gave identical final books. The honest
summary is a speedup of about 1.8x to 1.9x, and the first 1.94x measurement is at the top of
that range.

Events are routed by stock locate (so each book sees its events in order) in batches of
32 per queue slot. Final books are verified identical to the single-thread run by a checksum
over every book (and the applied, rejected and open-order counts). Clean under
ThreadSanitizer on a slice of the real file with 3 shards. Throughput plateaus at 3-4
shards; the cause of the plateau has not been profiled.
Limitation: sharding by symbol assumes symbols are independent.

## 4. Per-price FIFO queues in the book (cost of knowing your place in line)

Each price level keeps its orders in arrival order (partial cancels/executions keep their
place, deletes close the line, replaces go to the back), and `qty_ahead(id)` returns the
shares queued ahead of an order. Interleaved A/B, 4 rounds, throughput of `book_bench`:

| Feed | Old (median, range) | With queues (median, range) | Change | Per event |
|---|---|---|---|---|
| Synthetic 5k | 32.4 M/s (29.5-32.8) | 30.0 M/s (27.5-30.9) | -7% | +2.5 ns |
| Synthetic 50k | 27.5 M/s (26.1-28.2) | 24.5 M/s (22.4-26.5) | -11% | +4.4 ns |
| Real BX, SMH | 40.5 M/s (39.1-42.5) | 37.0 M/s (34.4-38.4) | -9% | +2.3 ns |

The queued version was slower in 11 of the 12 paired comparisons. The cause has not been
profiled; the extra node access per order and the unlinking on removal are the likely
contributors. Correctness: the reference book models queue order; differential fuzz tests
compare queue contents and `qty_ahead` after every operation, and an invariant checker audits
every link, count and sum. libFuzzer ran 811k executions in 5 minutes with the same checks.

## Retracted measurements
- An early run showed a 2.72x two-thread speedup. Three repeats could not reproduce it (the
  cold-cache run was an outlier), so it is not used anywhere.
- A sequential before/after for the queue change suggested a 10-17% cost, and a later one
  suggested up to 47% on one feed; both were distorted by machine drift. The interleaved
  comparison above replaced them.