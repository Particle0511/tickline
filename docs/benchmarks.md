# Benchmarks

Hardware: Intel Core 5 120U (low-power laptop CPU), 12 logical CPUs as seen from WSL2 (Ubuntu 24.04) on Windows.
Compiler: g++ 13.3, -O3, C++20. Runs pinned with `taskset`; the mapping of WSL CPUs to physical cores is not verified.
Method: events decoded to memory first (single-book benchmarks) or parsed on the fly
(pipeline); throughput is the median of 3-5 runs. The environment has millisecond-scale OS
stalls (see `tools/jitter_probe`), so tail latencies (p99 and above, max) are NOT reported as
properties of Tickline. Per-event latency below p90 is reliable.

Synthetic feeds come from `tools/gen_feed` (never crossed) and are NOT real market data.
Real data: NASDAQ TotalView-ITCH 5.0 sample from the BX exchange, 2019-01-30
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
`std::unordered_map`, plus ASan/UBSan.

## 2. Lock-free SPSC queue

- Correctness: model test against `std::deque`, two-thread stress tests with sequence
  checking, clean under ThreadSanitizer.
- Median queue transit about 116-149 ns at 200k-1M events/s (`pipeline_bench`, paced,
  measured from scheduled release time to avoid coordinated omission).
- Handoff cost on a single book thread about 15-18 ns per event, so a plain two-stage pipeline
  is slower than one thread when the book work dominates (measured 0.78-0.85x).

## 3. Parser thread -> symbol-sharded book threads (full BX day)

| Configuration | Time | Throughput | vs single thread |
|---|---|---|---|
| Parse + decode only (floor) | 0.79-0.88 s | 95-106 M frames/s | n/a |
| Single thread, parse + books | 3.46-3.70 s | 22.4-23.9 M frames/s | 1.00x |
| 1 parser + 1 book thread | 3.39 s | 24.4 M frames/s | 1.02x |
| 1 parser + 2 book threads | 2.35 s | 35.2 M frames/s | 1.55x |
| 1 parser + 3 book threads | 1.91 s | 43.5 M frames/s | 1.94x |
| 1 parser + 4 book threads | 1.95 s | 42.6 M frames/s | 1.88x |

Events are routed by stock locate (so each book sees its events in order) in batches of
32 per queue slot. Final books are verified identical to the single-thread run by a checksum
over every book (and the applied, rejected and open-order counts). Clean under
ThreadSanitizer on a slice of the real file with 3 shards. Throughput plateaus at 3-4
shards; the cause of the plateau has not been profiled.
Limitation: sharding by symbol assumes symbols are independent.

## Retracted measurement
An early run showed a 2.72x two-thread speedup. Three repeats could not reproduce it (the
cold-cache run was an outlier), so it is not used anywhere. Reported numbers are medians of repeated runs.