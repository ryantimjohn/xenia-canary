/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// After MicrophoneWindowQueue by dcwestra
// (https://github.com/dcwestra/xenia-edge) and MMagTech
// (https://github.com/MMagTech/xenia-edge).

#ifndef XENIA_BASE_JITTER_QUEUE_H_
#define XENIA_BASE_JITTER_QUEUE_H_

#include <array>
#include <cstdint>

namespace xe {

// Blocks of sound between a writer and a reader that keep the same pace on
// different clocks. The first kPrime blocks are held back, so that a block that
// arrives a little late does not leave the reader without one, and a reader
// that has fallen more than kMaxBacklog blocks behind skips to the newest ones.
// Not synchronized: the owner holds its own lock.
template <typename T, uint64_t kCapacity, uint64_t kPrime, uint64_t kMaxBacklog>
class JitterQueue {
 public:
  static_assert(kPrime >= 1 && kPrime <= kMaxBacklog);
  static_assert(kMaxBacklog < kCapacity);

  void Push(const T& block) {
    blocks_[written_ % kCapacity] = block;
    ++written_;
    if (written_ - read_ > kMaxBacklog) {
      read_ = written_ - kPrime;
    }
  }

  // The next block, valid until the next Push; null while there is none.
  const T* Pop() {
    if (!primed_ && written_ - read_ < kPrime) {
      return nullptr;
    }
    primed_ = read_ != written_;
    if (!primed_) {
      return nullptr;
    }
    return &blocks_[read_++ % kCapacity];
  }

  void Clear() {
    read_ = written_;
    primed_ = false;
  }

 private:
  std::array<T, kCapacity> blocks_ = {};
  uint64_t written_ = 0;
  uint64_t read_ = 0;
  bool primed_ = false;
};

}  // namespace xe

#endif  // XENIA_BASE_JITTER_QUEUE_H_
