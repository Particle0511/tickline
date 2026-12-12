// Usage: gen_feed <out-file> <events> [target_orders=5000] [seed=1]
// Writes a synthetic single-stock ITCH 5.0 feed ("SYNTH", locate 1).
// The book is never crossed: new orders are priced strictly inside the opposite best.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <vector>

namespace {

constexpr std::int64_t kTick = 100;  // $0.01 in 1e-4 units
constexpr std::uint16_t kLocate = 1;

class Out {
 public:
  explicit Out(std::FILE* f) : f_(f) { buf_.reserve(1U << 21); }
  ~Out() { flush(); }
  Out(const Out&) = delete;
  Out& operator=(const Out&) = delete;

  void u8(std::uint8_t v) { buf_.push_back(v); }
  void u16(std::uint64_t v) { put(v, 2); }
  void u32(std::uint64_t v) { put(v, 4); }
  void u48(std::uint64_t v) { put(v, 6); }
  void u64(std::uint64_t v) { put(v, 8); }
  void pad(std::size_t n) { buf_.insert(buf_.end(), n, std::uint8_t{0}); }
  void sym() {
    for (const char c : {'S', 'Y', 'N', 'T', 'H', ' ', ' ', ' '}) u8(static_cast<std::uint8_t>(c));
  }
  void flush() {
    if (!buf_.empty()) std::fwrite(buf_.data(), 1, buf_.size(), f_);
    buf_.clear();
  }
  void maybe_flush() {
    if (buf_.size() >= (1U << 20)) flush();
  }

 private:
  void put(std::uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) buf_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
  std::FILE* f_;
  std::vector<std::uint8_t> buf_;
};

struct Live {
  std::uint64_t id;
  std::uint32_t price;
  std::uint32_t qty;
  bool buy;
};

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: gen_feed <out-file> <events> [target_orders] [seed]\n");
    return 2;
  }
  const std::uint64_t n_events = std::strtoull(argv[2], nullptr, 10);
  const std::size_t target =
      argc > 3 ? static_cast<std::size_t>(std::strtoull(argv[3], nullptr, 10)) : 5000;
  const std::uint64_t seed = argc > 4 ? std::strtoull(argv[4], nullptr, 10) : 1;

  std::FILE* f = std::fopen(argv[1], "wb");
  if (f == nullptr) {
    std::perror("fopen");
    return 1;
  }
  Out out(f);

  std::mt19937_64 rng(seed);
  auto rnd = [&rng](std::uint64_t lo, std::uint64_t hi) {
    return std::uniform_int_distribution<std::uint64_t>(lo, hi)(rng);
  };
  std::geometric_distribution<int> geo(0.15);

  std::int64_t mid = 1'000'000;  // $100.00
  std::uint64_t ts = 34'200'000'000'000ULL;
  std::uint64_t next_id = 1;
  std::uint64_t match = 1;
  std::vector<Live> live;
  live.reserve(target * 2);

  // Order counts per price, used only to know the best bid/ask.
  std::map<std::uint32_t, std::uint32_t> bids, asks;
  auto book_add = [&](bool buy, std::uint32_t p) { ++(buy ? bids : asks)[p]; };
  auto book_sub = [&](bool buy, std::uint32_t p) {
    auto& m = buy ? bids : asks;
    const auto it = m.find(p);
    if (--it->second == 0) m.erase(it);
  };

  auto header = [&](char type, std::size_t len) {
    out.u16(len);
    out.u8(static_cast<std::uint8_t>(type));
    out.u16(kLocate);
    out.u16(0);
    out.u48(ts);
  };

  // Near the mid, but never at or through the opposite best.
  auto price_for = [&](bool buy) {
    const std::int64_t off = (1 + geo(rng)) * kTick;
    std::int64_t p = buy ? mid - off : mid + off;
    if (buy && !asks.empty()) p = std::min<std::int64_t>(p, asks.begin()->first - kTick);
    if (!buy && !bids.empty()) p = std::max<std::int64_t>(p, bids.rbegin()->first + kTick);
    return static_cast<std::uint32_t>(std::max<std::int64_t>(p, kTick));
  };

  // Prefer stale orders far from the mid so the book stays near the target size.
  auto pick_victim = [&]() {
    auto dist = [&](const Live& o) {
      const std::int64_t d = static_cast<std::int64_t>(o.price) - mid;
      return d < 0 ? -d : d;
    };
    std::size_t best = static_cast<std::size_t>(rnd(0, live.size() - 1));
    for (int k = 0; k < 2; ++k) {
      const auto c = static_cast<std::size_t>(rnd(0, live.size() - 1));
      if (dist(live[c]) > dist(live[best])) best = c;
    }
    return best;
  };
  auto remove_at = [&](std::size_t i) {
    book_sub(live[i].buy, live[i].price);
    live[i] = live.back();
    live.pop_back();
  };

  header('R', 39);
  out.sym();
  out.pad(20);

  for (std::uint64_t e = 0; e < n_events; ++e) {
    ts += 1000;
    if (rnd(0, 49) == 0) {
      mid += rnd(0, 1) == 0 ? kTick : -kTick;
      mid = std::clamp<std::int64_t>(mid, 500'000, 2'000'000);
    }

    const std::uint64_t add_threshold = live.size() < target ? 45 : 32;
    if (live.empty() || rnd(0, 99) < add_threshold) {
      const bool buy = rnd(0, 1) == 0;
      const Live o{next_id++, price_for(buy), static_cast<std::uint32_t>(100 * rnd(1, 10)), buy};
      header('A', 36);
      out.u64(o.id);
      out.u8(static_cast<std::uint8_t>(o.buy ? 'B' : 'S'));
      out.u32(o.qty);
      out.sym();
      out.u32(o.price);
      live.push_back(o);
      book_add(o.buy, o.price);
    } else {
      const std::size_t i = pick_victim();
      Live& o = live[i];
      const std::uint64_t r = rnd(0, 99);
      if (r < 40) {  // delete
        header('D', 19);
        out.u64(o.id);
        remove_at(i);
      } else if (r < 85) {  // cancel (r<60) or execution; half of them take the full size
        const auto q = rnd(0, 1) == 0 ? o.qty : static_cast<std::uint32_t>(rnd(1, o.qty));
        if (r < 60) {
          header('X', 23);
          out.u64(o.id);
          out.u32(q);
        } else {
          header('E', 31);
          out.u64(o.id);
          out.u32(q);
          out.u64(match++);
        }
        o.qty -= q;
        if (o.qty == 0) remove_at(i);
      } else {  // replace: new id, new price, new qty
        const std::uint64_t new_id = next_id++;
        const std::uint32_t px = price_for(o.buy);
        const auto q = static_cast<std::uint32_t>(100 * rnd(1, 10));
        header('U', 35);
        out.u64(o.id);
        out.u64(new_id);
        out.u32(q);
        out.u32(px);
        book_sub(o.buy, o.price);
        book_add(o.buy, px);
        o.id = new_id;
        o.price = px;
        o.qty = q;
      }
    }
    out.maybe_flush();
  }

  out.flush();
  std::fclose(f);
  const bool crossed = !bids.empty() && !asks.empty() && bids.rbegin()->first >= asks.begin()->first;
  std::printf("wrote %llu events, %zu resting orders at end, bid levels %zu, ask levels %zu, crossed: %s\n",
              static_cast<unsigned long long>(n_events), live.size(), bids.size(), asks.size(),
              crossed ? "YES (bug)" : "no");
  return 0;
}