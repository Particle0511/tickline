// Usage: itch_replay <itch-file> <SYMBOL>
// Replays an uncompressed ITCH 5.0 file into one stock's order book.

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "tickline/book_handler.hpp"
#include "tickline/itch.hpp"
#include "tickline/order_book.hpp"

namespace {

class SymbolReplay : public tickline::BookApplier {
 public:
  SymbolReplay(tickline::OrderBook& book, std::string symbol)
      : BookApplier(book), symbol_(std::move(symbol)) {}

  void on_directory(const tickline::itch::StockDirectory& m) {
    if (tickline::itch::trim_symbol(m.symbol) == symbol_) {
      set_locate(m.locate);
      found_ = true;
    }
  }
  bool found() const noexcept { return found_; }

 private:
  std::string symbol_;
  bool found_ = false;
};

void print_side(const char* name, const std::vector<tickline::Level>& levels) {
  std::cout << name << ":\n";
  for (const auto& l : levels) {
    std::cout << "  " << std::fixed << std::setprecision(4) << tickline::price_to_dollars(l.price)
              << "  x " << l.qty << "\n";
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: itch_replay <itch-file> <SYMBOL>\n";
    return 2;
  }
  const int fd = open(argv[1], O_RDONLY);
  if (fd < 0) {
    std::perror("open");
    return 1;
  }
  struct stat sb {};
  if (fstat(fd, &sb) != 0 || sb.st_size <= 0) {
    std::cerr << "cannot read file size (empty file?)\n";
    close(fd);
    return 1;
  }
  const auto size = static_cast<std::size_t>(sb.st_size);
  void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if (map == MAP_FAILED) {
    std::perror("mmap");
    close(fd);
    return 1;
  }
  madvise(map, size, MADV_SEQUENTIAL);

  tickline::OrderBook book(1u << 20);
  SymbolReplay handler(book, argv[2]);

  const auto t0 = std::chrono::steady_clock::now();
  const auto st =
      tickline::itch::parse_stream(static_cast<const std::uint8_t*>(map), size, handler);
  const auto t1 = std::chrono::steady_clock::now();
  const double secs = std::chrono::duration<double>(t1 - t0).count();

  munmap(map, size);
  close(fd);

  std::cout << "file bytes      : " << size << "\n"
            << "frames          : " << st.messages << "\n"
            << "decoded         : " << st.handled << "\n"
            << "skipped (types) : " << st.skipped << "\n"
            << "malformed       : " << st.malformed << "\n"
            << "truncated       : " << (st.truncated ? "yes" : "no") << "\n";
  if (!handler.found()) {
    std::cout << "symbol " << argv[2] << " not found in stock directory\n";
  }
  std::cout << "applied to book : " << handler.applied() << "\n"
            << "rejected by book: " << handler.rejected() << "\n"
            << "open orders     : " << book.order_count() << "\n";
  print_side("bids (top 5)", book.bids(5));
  print_side("asks (top 5)", book.asks(5));
  std::cout << std::fixed << std::setprecision(3) << "elapsed         : " << secs << " s\n"
            << std::setprecision(2) << "throughput      : "
            << static_cast<double>(st.messages) / secs / 1e6 << " M frames/s, "
            << static_cast<double>(st.bytes) / secs / 1e6 << " MB/s\n";
  return 0;
}