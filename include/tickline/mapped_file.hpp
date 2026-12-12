#pragma once

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace tickline {

// Read-only memory-mapped file.
class MappedFile {
 public:
  explicit MappedFile(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) throw std::runtime_error("cannot open " + path);
    struct stat sb {};
    if (::fstat(fd, &sb) != 0 || sb.st_size <= 0) {
      ::close(fd);
      throw std::runtime_error("cannot stat (or empty): " + path);
    }
    size_ = static_cast<std::size_t>(sb.st_size);
    map_ = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (map_ == MAP_FAILED) throw std::runtime_error("mmap failed: " + path);
    ::madvise(map_, size_, MADV_SEQUENTIAL);
    data_ = static_cast<const std::uint8_t*>(map_);
  }

  ~MappedFile() { ::munmap(map_, size_); }

  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;

  const std::uint8_t* data() const noexcept { return data_; }
  std::size_t size() const noexcept { return size_; }

 private:
  void* map_ = nullptr;
  const std::uint8_t* data_ = nullptr;
  std::size_t size_ = 0;
};

}  // namespace tickline