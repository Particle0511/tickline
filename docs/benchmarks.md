# Benchmarks

Hardware: WSL2 (Ubuntu 24.04) on Windows. CPU: see `lscpu`. Compiler: g++ 13.3, `-O3`, C++20.
Method: events decoded to memory first, then replayed; book pre-sized to the observed peak
number of open orders; throughput is the median of 5 runs; latency is per event via the
TSC (timer overhead about 6 ns, not subtracted). Max latency is dominated by OS jitter and is
not reported as a book property.

Synthetic feeds come from `tools/gen_feed` (random-walk mid price, orders priced strictly
inside the opposite best, never crossed). They are NOT real market data.
Real data: NASDAQ BX TotalView-ITCH 5.0 sample, 2019-01-30, symbol SMH.

## Optimization 1: flat open-addressing order table (replaces std::unordered_map)

| Feed | Before | After | Throughput |
|---|---|---|---|
| Synthetic, 5k resting orders | 18.89 M events/s (52.9 ns) | 28.76 M events/s (34.8 ns) | 1.52x |
| Synthetic, 50k resting orders | 16.96 M events/s (59.0 ns) | 26.98 M events/s (37.1 ns) | 1.59x |
| Real BX, SMH | 25.50 M events/s (39.2 ns) | 34.90 M events/s (28.7 ns) | 1.37x |

p99 / p99.9 latency (ns):

| Feed | Before | After |
|---|---|---|
| Synthetic 5k | 152 / 511 | 108 / 333 |
| Synthetic 50k | 260 / 804 | 156 / 450 |
| Real BX, SMH | 110 / 232 | 122 / 375 (single run, tail inside noise) |

Why: the profile of the old build showed `unordered_map::find` and `erase` at about 47% of
runtime (node-based table: bucket read plus a pointer chase per lookup, and a malloc/free per
insert/erase). The replacement uses linear probing in one contiguous array, a
power-of-two capacity with Fibonacci hashing, backward-shift deletion (no tombstones) and
a load factor of at most 0.5. Correctness: differential fuzz tests against the reference book
and against `std::unordered_map`, plus ASan/UBSan.