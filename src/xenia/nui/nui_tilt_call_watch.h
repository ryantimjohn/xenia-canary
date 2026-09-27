/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_NUI_TILT_CALL_WATCH_H_
#define XENIA_NUI_NUI_TILT_CALL_WATCH_H_

#include <atomic>
#include <cstdint>

namespace xe {
namespace nui {

// The hand-off between a thread that calls into a driver which can block for
// good and the thread that watches it. One word says what the caller is
// doing: kIdle between calls, the time a call began while it is in flight,
// and kTakenOver once the watcher has given up on the caller. Every change
// is a compare-exchange, so a call that returns just as the watcher gives up
// is decided one way or the other, never both: either the caller clears its
// stamp first and carries on, or the watcher swaps in kTakenOver first and
// the caller, when its call returns, makes no other and touches nothing.
//
// Stamps are the time a call began, in milliseconds, and must be positive.
// A stale stamp cannot be mistaken for a newer call's: the watcher only acts
// on a call it has seen in flight for the whole timeout, so the caller's
// next call can only begin after that and carries a later stamp.
class TiltCallWatch {
 public:
  static constexpr int64_t kIdle = 0;
  static constexpr int64_t kTakenOver = -1;

  // Caller, before each call. False, changing nothing, once the watcher has
  // taken over; the call must then not be made.
  bool BeginCall(int64_t now_ms) {
    int64_t expected = kIdle;
    return stamp_.compare_exchange_strong(
        expected, now_ms, std::memory_order_acq_rel, std::memory_order_acquire);
  }

  // Caller, after each call returns. False when the watcher took over while
  // the call was in flight; the caller must then leave at once.
  bool EndCall() {
    int64_t current = stamp_.load(std::memory_order_acquire);
    if (current <= kIdle) {
      return false;
    }
    return stamp_.compare_exchange_strong(
        current, kIdle, std::memory_order_acq_rel, std::memory_order_acquire);
  }

  // Watcher. When the call in flight began, or kIdle or kTakenOver.
  int64_t CallStartedAt() const {
    return stamp_.load(std::memory_order_acquire);
  }

  // Watcher. Takes over the call that began at observed_start, if it is still
  // the one in flight. True when it did.
  bool TryTakeOver(int64_t observed_start) {
    if (observed_start <= kIdle) {
      return false;
    }
    return stamp_.compare_exchange_strong(observed_start, kTakenOver,
                                          std::memory_order_acq_rel,
                                          std::memory_order_acquire);
  }

  // Watcher. Takes over the call in flight if it began at least timeout_ms
  // before now_ms. True when it did.
  bool TakeOverIfStuck(int64_t now_ms, int64_t timeout_ms) {
    const int64_t started = CallStartedAt();
    if (started <= kIdle || now_ms - started < timeout_ms) {
      return false;
    }
    return TryTakeOver(started);
  }

  // Watcher. Takes over whatever the caller is doing. True when a call was in
  // flight at that moment; false when the caller was between calls, in which
  // case its next call is refused and no call of it is left in the driver.
  bool TakeOver() {
    return stamp_.exchange(kTakenOver, std::memory_order_acq_rel) > kIdle;
  }

  bool IsTakenOver() const { return CallStartedAt() == kTakenOver; }

  // Makes the watch ready for a new caller. Only while no caller uses it.
  void Reset() { stamp_.store(kIdle, std::memory_order_release); }

 private:
  std::atomic<int64_t> stamp_ = {kIdle};
};

}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_NUI_TILT_CALL_WATCH_H_
