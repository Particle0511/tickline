// Usage: pipeline_e2e <itch-file> [runs=3] [shards=1] [queue_batches=1024]
// Compares parse only | single thread (parse + books) | sharded pipeline:
// one parser thread routes events by stock locate to `shards` book threads through
// SPSC queues, 32 events per queue slot.

#include <x86intrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/event_stream.hpp"
#include "tickline/itch.hpp"
#include "tickline/mapped_file.hpp"
#include "tickline/multi_book.hpp"
#include "tickline/spsc_queue.hpp"

using namespace tickline;

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kBatch = 32;

struct Routed {
  Event ev;
  std::uint16_t locate;
};

struct Batch {
  Routed items[kBatch];
  std::uint32_t count;
};

struct Out {
  double secs = 0;
  std::uint64_t checksum = 0;
  std::uint64_t applied = 0;
  std::uint64_t rejected = 0;
  std::uint64_t frames = 0;
  std::uint64_t bytes = 0;
  std::size_t open = 0;
};

double seconds(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double>(b - a).count();
}

Out run_parse_only(const MappedFile& f) {
  std::uint64_t acc = 0;
  auto sink = [&acc](std::uint16_t loc, const Event& e) {
    acc += e.id ^ (std::uint64_t{e.qty} << 20) ^ static_cast<std::uint64_t>(loc);
  };
  EventStream h(sink);
  const auto t0 = Clock::now();
  const itch::Stats st = itch::parse_stream(f.data(), f.size(), h);
  const auto t1 = Clock::now();
  Out o;
  o.secs = seconds(t0, t1);
  o.checksum = acc;
  o.frames = st.messages;
  o.bytes = st.bytes;
  return o;
}

Out run_fused(const MappedFile& f) {
  MultiBook mb;
  auto sink = [&mb](std::uint16_t loc, const Event& e) { mb.apply(loc, e); };
  EventStream h(sink);
  const auto t0 = Clock::now();
  const itch::Stats st = itch::parse_stream(f.data(), f.size(), h);
  const auto t1 = Clock::now();
  Out o;
  o.secs = seconds(t0, t1);
  o.checksum = mb.checksum();
  o.applied = mb.applied();
  o.rejected = mb.rejected();
  o.frames = st.messages;
  o.bytes = st.bytes;
  o.open = mb.open_orders();
  return o;
}

Out run_sharded(const MappedFile& f, std::size_t shards, std::size_t cap_batches) {
  std::vector<std::unique_ptr<SpscQueue<Batch>>> queues;
  queues.reserve(shards);
  for (std::size_t i = 0; i < shards; ++i) {
    queues.push_back(std::make_unique<SpscQueue<Batch>>(cap_batches));
  }
  std::vector<MultiBook> books(shards);
  std::atomic<bool> done{false};

  const auto t0 = Clock::now();
  std::vector<std::thread> workers;
  workers.reserve(shards);
  for (std::size_t i = 0; i < shards; ++i) {
    workers.emplace_back([&queues, &books, &done, i] {
      SpscQueue<Batch>& q = *queues[i];
      MultiBook& mb = books[i];
      Batch b{};
      auto drain = [&mb, &b] {
        for (std::uint32_t k = 0; k < b.count; ++k) mb.apply(b.items[k].locate, b.items[k].ev);
      };
      for (;;) {
        if (q.try_pop(b)) {
          drain();
          continue;
        }
        if (done.load(std::memory_order_acquire)) {
          while (q.try_pop(b)) drain();
          break;
        }
        _mm_pause();
      }
    });
  }

  std::vector<Batch> pending(shards);
  auto flush = [&queues, &pending](std::size_t idx) {
    while (!queues[idx]->try_push(pending[idx])) _mm_pause();
    pending[idx].count = 0;
  };
  auto sink = [&pending, &flush, shards](std::uint16_t loc, const Event& e) {
    const std::size_t idx = loc % shards;
    Batch& pb = pending[idx];
    pb.items[pb.count++] = Routed{e, loc};
    if (pb.count == kBatch) flush(idx);
  };
  EventStream h(sink);
  const itch::Stats st = itch::parse_stream(f.data(), f.size(), h);
  for (std::size_t i = 0; i < shards; ++i) {
    if (pending[i].count > 0) flush(i);
  }
  done.store(true, std::memory_order_release);
  for (std::thread& w : workers) w.join();
  const auto t1 = Clock::now();

  Out o;
  o.secs = seconds(t0, t1);
  o.frames = st.messages;
  o.bytes = st.bytes;
  for (const MultiBook& mb : books) {
    o.checksum += mb.checksum();
    o.applied += mb.applied();
    o.rejected += mb.rejected();
    o.open += mb.open_orders();
  }
  return o;
}

Out median(std::vector<Out> v) {
  std::sort(v.begin(), v.end(), [](const Out& a, const Out& b) { return a.secs < b.secs; });
  return v[v.size() / 2];
}

void print_line(const std::string& name, const Out& o) {
  std::cout << std::left << std::setw(34) << name << std::right << std::fixed
            << std::setprecision(3) << std::setw(8) << o.secs << " s  " << std::setprecision(2)
            << std::setw(7) << static_cast<double>(o.frames) / o.secs / 1e6 << " M frames/s  "
            << std::setprecision(0) << std::setw(6) << static_cast<double>(o.bytes) / o.secs / 1e6
            << " MB/s\n";
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: pipeline_e2e <itch-file> [runs] [shards] [queue_batches]\n";
    return 2;
  }
  const int runs = argc > 2 ? std::max(1, std::atoi(argv[2])) : 3;
  const std::size_t shards =
      argc > 3 ? std::max<std::size_t>(1, static_cast<std::size_t>(std::strtoull(argv[3], nullptr, 10)))
               : 1;
  const std::size_t cap =
      argc > 4 ? static_cast<std::size_t>(std::strtoull(argv[4], nullptr, 10)) : 1024;

  try {
    MappedFile file(argv[1]);

    run_parse_only(file);  // warm-up passes (file cache, code); not reported
    run_fused(file);

    std::vector<Out> parse, fused, sharded;
    for (int r = 0; r < runs; ++r) parse.push_back(run_parse_only(file));
    for (int r = 0; r < runs; ++r) fused.push_back(run_fused(file));
    for (int r = 0; r < runs; ++r) sharded.push_back(run_sharded(file, shards, cap));

    const Out& ref = fused.front();
    bool match = true;
    for (const auto* set : {&fused, &sharded}) {
      for (const Out& o : *set) {
        match = match && o.checksum == ref.checksum && o.applied == ref.applied &&
                o.rejected == ref.rejected && o.open == ref.open;
      }
    }

    const Out p = median(parse), s = median(fused), t = median(sharded);
    std::cout << "file: " << argv[1] << "\n"
              << "frames " << ref.frames << ", book events applied " << ref.applied
              << ", rejected " << ref.rejected << ", open orders at end " << ref.open << "\n"
              << "shards " << shards << ", queue slots " << cap << " (" << kBatch
              << " events each), median of " << runs << " runs\n\n";
    print_line("parse + decode only (no books)", p);
    print_line("single thread parse+books", s);
    print_line("parse | " + std::to_string(shards) + " book thread(s)", t);
    std::cout << std::fixed << std::setprecision(2) << "\nspeedup vs single thread: "
              << s.secs / t.secs << "x\n"
              << "results identical to single thread: " << (match ? "yes" : "NO (BUG)")
              << "   (decode checksum " << p.checksum << ")\n";
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}