// Read-only memory-mapped file. The parser walks the mapping as a plain byte pointer.
//
// Design: docs/DESIGN.md, section "ITCH 5.0 parser" (Input).
#pragma once
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace itchbook {

class MappedFile {
 public:
  MappedFile() = default;

  // Maps the whole file read-only. `populate` pre-faults every page (MAP_POPULATE), which moves
  // the page-in cost out of the timed region but needs the file to fit in RAM.
  // Throws std::runtime_error if the file cannot be opened, is empty, or cannot be mapped.
  explicit MappedFile(const std::string& path, bool populate = false) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
      throw std::runtime_error("open " + path + ": " + std::strerror(errno));
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0) {
      const int err = errno;
      ::close(fd);
      throw std::runtime_error("cannot map " + path + ": " +
                               (st.st_size <= 0 ? "file is empty" : std::strerror(err)));
    }
    const std::size_t size = static_cast<std::size_t>(st.st_size);
    int flags = MAP_PRIVATE;
    if (populate) {
      flags |= MAP_POPULATE;
    }
    void* addr = ::mmap(nullptr, size, PROT_READ, flags, fd, 0);
    const int map_err = errno;
    ::close(fd);  // the mapping stays valid after the descriptor is closed
    if (addr == MAP_FAILED) {
      throw std::runtime_error("mmap " + path + ": " + std::strerror(map_err));
    }
    ::madvise(addr, size, MADV_SEQUENTIAL);  // advisory only, so the result is ignored
    data_ = static_cast<const uint8_t*>(addr);
    size_ = size;
  }

  ~MappedFile() { reset(); }

  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;

  MappedFile(MappedFile&& other) noexcept
      : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}

  MappedFile& operator=(MappedFile&& other) noexcept {
    if (this != &other) {
      reset();
      data_ = std::exchange(other.data_, nullptr);
      size_ = std::exchange(other.size_, 0);
    }
    return *this;
  }

  const uint8_t* data() const { return data_; }
  std::size_t size() const { return size_; }

 private:
  void reset() {
    if (data_ != nullptr) {
      ::munmap(const_cast<uint8_t*>(data_), size_);
      data_ = nullptr;
      size_ = 0;
    }
  }

  const uint8_t* data_ = nullptr;
  std::size_t size_ = 0;
};

}  // namespace itchbook
