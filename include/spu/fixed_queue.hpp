#pragma once

#include <array>
#include <cassert>
#include <cstddef>

namespace spu {

// A small bounded queue, oldest entry first, with no heap allocation. Unused
// slots are always value-initialised, so equality compares logical contents.
template <typename T, std::size_t N>
class FixedQueue {
 public:
  static constexpr std::size_t capacity() { return N; }
  std::size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }
  bool full() const { return size_ == N; }

  // Returns false, changing nothing, when full.
  bool push(const T& value) {
    if (full()) return false;
    items_[size_++] = value;
    return true;
  }

  const T& at(std::size_t i) const {
    assert(i < size_);
    return items_[i];
  }
  T& at(std::size_t i) {
    assert(i < size_);
    return items_[i];
  }

  // Removes entry i, keeping the order of the others (commands can complete out
  // of order).
  void erase(std::size_t i) {
    assert(i < size_);
    for (std::size_t k = i + 1; k < size_; ++k) items_[k - 1] = items_[k];
    items_[--size_] = T{};
  }

  friend bool operator==(const FixedQueue&, const FixedQueue&) = default;

 private:
  std::array<T, N> items_{};
  std::size_t size_ = 0;
};

}  // namespace spu
