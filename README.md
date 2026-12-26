# Tickline

[![CI](https://github.com/Particle0511/tickline/actions/workflows/ci.yml/badge.svg)](https://github.com/Particle0511/tickline/actions/workflows/ci.yml)

A C++20 market-data pipeline built to study low-latency systems: a NASDAQ ITCH 5.0 decoder,
a limit order book with per-price queue priority, a lock-free SPSC queue, a symbol-sharded
multi-threaded replay pipeline, a queue-position fill simulator and a backtester. Verified with
differential fuzzing, coverage-guided fuzzing, sanitizers and real exchange data.

```mermaid
flowchart LR
  F["ITCH 5.0 file<br/>(mmap)"] --> P["Parser thread<br/>zero-copy decode"]
  P -->|"route by stock locate<br/>batches of 32 events"| Q1["SPSC queue"] --> B1["Book thread 1"]
  P --> Q2["SPSC queue"] --> B2["Book thread 2"]
  P --> Q3["SPSC queue"] --> B3["Book thread 3"]
  B1 & B2 & B3 --> R["Per-symbol order books"]
  R -.->|"single-symbol replay"| S["Signal + backtester<br/>passive fill simulator"]
```

## Results

Environment: Intel Core 5 120U (low-power laptop CPU), 12 logical CPUs as seen from WSL2
(Ubuntu 24.04) on Windows, g++ 13.3, `-O3`. Threads pinned with `taskset`. The environment has
millisecond-scale OS stalls (measured with `tools/jitter_probe`), so tail latencies are not
reported. Full methodology and raw numbers: [docs/benchmarks.md](docs/benchmarks.md).

Data: NASDAQ BX TotalView-ITCH 5.0 sample, 2019-01-30: 82.8M messages, 74.2M book events,
0 malformed, 0 rejected by the book.

| What | Result |
|---|---|
| Correctness | Fast book matches a simple reference book (including queue order) after every operation in differential fuzz tests; full-day replay applies every event with 0 rejects |
| Fuzzing | libFuzzer with ASan/UBSan: 10.9M executions on the ITCH decoder (2 min); differential book target 1.4M executions (2 min, before queues) and 0.8M executions (5 min, with queue-order checks); no failures |
| Order lookup | Flat open-addressing table replaced `std::unordered_map`: 1.37x to 1.59x higher single-book throughput (28.7 to 37 ns per event), measured before/after |
| Queue priority | Each price level keeps orders in arrival order; `qty_ahead(id)` gives the shares in front of an order. Costs about 7% to 11% of single-book throughput (2 to 4 ns per event), measured with interleaved A/B runs |
| SPSC queue | Lock-free ring buffer, clean under ThreadSanitizer; median queue transit about 116 to 149 ns (paced, measured from scheduled release time) |
| Full-day pipeline | Parser thread plus 3 symbol-sharded book threads: about 1.8x to 1.9x faster than a single thread (about 2.0 s vs 3.8 s), final books verified identical by checksum |
| Passive fill model | Post-only simulated orders join the real queue; differential-tested against a book where the order is actually inserted. On BX, a 100-share probe at the best price filled 5% to 14% of the time within 5 s on SMH, falling as the line ahead grew; details in [docs/queue_model.md](docs/queue_model.md) |

## What the measurements showed

- **Two threads alone do not help.** A parser thread plus one book thread is no faster than a
  single thread (1.02x): the book work dominates and each event pays a cross-core handoff.
  This is why the books are sharded by symbol across several threads.
- **Speedups that did not reproduce were discarded.** An early run showed 2.72x; three repeats could
  not confirm it. Sequential before/after runs on this laptop drifted by 10% or more, so changes
  that matter are compared with interleaved A/B runs (details in
  [docs/benchmarks.md](docs/benchmarks.md)).
- **The first trading strategy loses money.** An order-book-imbalance taker loses on every symbol and
  window tested, and a control run with the signal inverted loses too: gross PnL is negative before
  fees because every round trip pays the spread. Write-up: [docs/backtest.md](docs/backtest.md).
- **A suspected weakness in the fill model did not occur.** Trade-through fills could have fired
  while orders were still ahead of us; on SMH and SPY this happened 0 times, and the strict and
  lenient rules gave identical results.

## Build and test

Requires g++ 13+ (or clang 16+), CMake 3.20+, Ninja, Linux on x86-64.

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Sanitizer builds:

```bash
cmake -S . -B build-asan -G Ninja -DTICKLINE_SANITIZE=ON -DCMAKE_BUILD_TYPE=Debug
cmake -S . -B build-tsan -G Ninja -DTICKLINE_TSAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
# On kernels with high ASLR entropy ThreadSanitizer may need: setarch "$(uname -m)" -R <command>
```

Fuzzing (needs clang):

```bash
cmake -S . -B build-fuzz -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DTICKLINE_FUZZ=ON \
  -DTICKLINE_WERROR=OFF -DTICKLINE_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-fuzz
mkdir -p data/fuzz_itch data/fuzz_book
for i in 1 2 3 4 5; do ./build/tools/gen_feed data/fuzz_itch/seed$i 40 10 $i; done
./build-fuzz/fuzz/itch_fuzz data/fuzz_itch -max_len=4096 -max_total_time=120
./build-fuzz/fuzz/book_fuzz data/fuzz_book -max_len=2048 -max_total_time=120
```

## Run it

Download a sample file from NASDAQ's server (`https://emi.nasdaq.com/ITCH/`), for example
`Nasdaq BX ITCH/20190130.BX_ITCH_50.gz`, then `gunzip` it into `data/` (git-ignored).

```bash
./build/tools/itch_replay   data/20190130.BX_ITCH_50 SPY      # replay one symbol, print the book
./build/tools/book_bench    data/20190130.BX_ITCH_50 busiest  # throughput + per-event latency
./build/tools/pipeline_e2e  data/20190130.BX_ITCH_50 3 3      # runs, shards: single vs sharded
./build/tools/backtest      data/20190130.BX_ITCH_50 SMH      # signal + backtest with control run
./build/tools/queue_probe   data/20190130.BX_ITCH_50 SMH      # passive fill rate vs queue position
./build/tools/gen_feed      data/synth.itch 5000000 50000     # synthetic feed (NOT real data)
./build/tools/jitter_probe  10                                # how noisy is this core?
```

## Layout

```
include/tickline/   header-only library: itch decoder, order book with queues, flat order table,
                    SPSC queue, multi-book, event stream, fill simulator, backtester
tools/              replay, benchmark, profiling, pipeline, backtest and queue-probe executables
tests/              unit tests, fuzz tests (reference-book oracle), thread stress tests,
                    fill-simulator differential test
fuzz/               libFuzzer targets: ITCH decoder, differential book test
docs/               design notes, benchmark methodology and results, backtest and queue-model write-ups
```

Design decisions and trade-offs: [docs/design.md](docs/design.md).

## Limitations

- Passive order book for feed replay: it applies exchange events and does no matching.
- BX is a thin secondary venue; results do not transfer to the national best bid and offer.
- Sharding by symbol assumes symbols are independent; a cross-symbol strategy would need
  coordination between shards. Throughput stops improving at 3 to 4 shards and the cause has not
  been profiled.
- The backtester is a taker-only simulation with displayed-liquidity fills, no market impact and an
  assumed fee. It is not evidence of profitability.
- The passive fill model assumes no market impact, fills only at our limit price and a fixed
  latency, and was checked on one day and two symbols. It says nothing about adverse selection, so
  a fill rate is not a profitability result. SPY's fill rate is not monotone in queue size and that
  is not yet explained.
- This is a simulator: it never connects to a broker or sends real orders.
- x86-64 only (uses the TSC and `_mm_pause`); Linux only (uses `mmap`).
- Measured on one WSL2 laptop; quote the ratios, not the absolute numbers.

## License

MIT, see [LICENSE](LICENSE).