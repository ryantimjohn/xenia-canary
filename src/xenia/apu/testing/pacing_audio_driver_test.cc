/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/apu/pacing_audio_driver.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/threading.h"

#include "third_party/catch/include/catch.hpp"

DECLARE_int32(log_level);

namespace xe {
namespace apu {
namespace test {

namespace {

using Clock = std::chrono::steady_clock;

// The audio system's client semaphores hold at most this many counts
// (AudioSystem::kMaximumQueuedFrames).
constexpr int kSemaphoreMaximum = 64;

// One frame at the driver's defaults: 256 samples at 48000 Hz.
constexpr auto kFrame = std::chrono::nanoseconds(5333333);

// How long past a deadline the pacing thread may take to wake up and release,
// and the test thread to look. Loose, so that the tests never flake.
constexpr auto kMargin = std::chrono::milliseconds(50);

// The driver announces itself in the log when it starts. That does not belong
// in the test suite's output.
class ScopedSilentLog {
 public:
  ScopedSilentLog() : saved_log_level_(cvars::log_level) {
    cvars::log_level = static_cast<int32_t>(LogLevel::Disabled);
  }

  ~ScopedSilentLog() { cvars::log_level = saved_log_level_; }

 private:
  int32_t saved_log_level_;
};

void SubmitFrames(PacingAudioDriver* driver, int count) {
  static float silence[AudioDriver::kFrameSamplesMax] = {};
  for (int i = 0; i < count; ++i) {
    driver->SubmitFrame(silence);
  }
}

// Takes every count the driver has released so far off the semaphore, and
// returns how many there were.
int TakeReleased(threading::Semaphore* semaphore) {
  int taken = 0;
  while (threading::Wait(semaphore, false, std::chrono::milliseconds(0)) ==
         threading::WaitResult::kSuccess) {
    ++taken;
  }
  return taken;
}

int64_t MillisecondsSince(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() -
                                                               start)
      .count();
}

}  // namespace

TEST_CASE("Frames submitted at once are released at the real-time rate",
          "[apu][pacing]") {
  ScopedSilentLog silent_log;
  auto semaphore = threading::Semaphore::Create(0, kSemaphoreMaximum);
  REQUIRE(semaphore);
  PacingAudioDriver driver(semaphore.get());
  REQUIRE(driver.Initialize());

  constexpr int kFrames = 20;
  const Clock::time_point start = Clock::now();
  SubmitFrames(&driver, kFrames);

  // Halfway through, about half of them have played: not none, and not all.
  std::this_thread::sleep_until(start + kFrames * kFrame / 2);
  int released = TakeReleased(semaphore.get());
  CHECK(released >= 5);
  CHECK(released <= 15);

  std::this_thread::sleep_until(start + kFrames * kFrame + kMargin);
  released += TakeReleased(semaphore.get());
  CHECK(released == kFrames);

  driver.Shutdown();
}

TEST_CASE("A frame submitted after a long idle is released promptly",
          "[apu][pacing]") {
  ScopedSilentLog silent_log;
  auto semaphore = threading::Semaphore::Create(0, kSemaphoreMaximum);
  REQUIRE(semaphore);
  PacingAudioDriver driver(semaphore.get());
  REQUIRE(driver.Initialize());

  // A first frame, so that the driver's last deadline lies long in the past
  // when the next one arrives.
  SubmitFrames(&driver, 1);
  REQUIRE(threading::Wait(semaphore.get(), false,
                          std::chrono::milliseconds(1000)) ==
          threading::WaitResult::kSuccess);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  const Clock::time_point submitted = Clock::now();
  SubmitFrames(&driver, 1);
  const threading::WaitResult result =
      threading::Wait(semaphore.get(), false, std::chrono::milliseconds(1000));
  const int64_t waited_ms = MillisecondsSince(submitted);
  CHECK(result == threading::WaitResult::kSuccess);
  CHECK(waited_ms <= 20);

  driver.Shutdown();
}

TEST_CASE("Pause holds releases and Resume lets them continue",
          "[apu][pacing]") {
  ScopedSilentLog silent_log;
  auto semaphore = threading::Semaphore::Create(0, kSemaphoreMaximum);
  REQUIRE(semaphore);
  PacingAudioDriver driver(semaphore.get());
  REQUIRE(driver.Initialize());

  constexpr int kFrames = 20;
  const Clock::time_point start = Clock::now();
  SubmitFrames(&driver, kFrames);
  std::this_thread::sleep_until(start + 5 * kFrame);
  driver.Pause();
  const int remaining = kFrames - TakeReleased(semaphore.get());
  REQUIRE(remaining > 0);

  // Paused for longer than every remaining frame would have taken to play.
  std::this_thread::sleep_for(kFrames * kFrame + kMargin);
  CHECK(TakeReleased(semaphore.get()) == 0);

  const Clock::time_point resumed = Clock::now();
  driver.Resume();
  // The clock stood still while paused, so the rest still come at the
  // real-time rate rather than all at once.
  std::this_thread::sleep_until(resumed + remaining * kFrame / 2);
  int released = TakeReleased(semaphore.get());
  CHECK(released < remaining);

  std::this_thread::sleep_until(resumed + remaining * kFrame + kMargin);
  released += TakeReleased(semaphore.get());
  CHECK(released == remaining);

  driver.Shutdown();
}

TEST_CASE("Shutdown drops pending frames and returns promptly",
          "[apu][pacing]") {
  ScopedSilentLog silent_log;
  auto semaphore = threading::Semaphore::Create(0, kSemaphoreMaximum);
  REQUIRE(semaphore);
  // 2400 samples at 48000 Hz: 50 ms frames, so that none falls due while the
  // test shuts the driver down.
  constexpr auto kSlowFrame = std::chrono::milliseconds(50);
  PacingAudioDriver driver(semaphore.get(), 48000, 2400);
  REQUIRE(driver.Initialize());

  // The driver does release at this rate while it runs.
  SubmitFrames(&driver, 1);
  REQUIRE(threading::Wait(semaphore.get(), false,
                          std::chrono::milliseconds(1000)) ==
          threading::WaitResult::kSuccess);

  constexpr int kFrames = 5;
  SubmitFrames(&driver, kFrames);
  const Clock::time_point shutdown_started = Clock::now();
  driver.Shutdown();
  // Well inside the first pending frame's 50 ms: the thread is woken, not
  // left to sleep out its deadline.
  CHECK(MillisecondsSince(shutdown_started) <= 25);
  // A frame that fell due before the shutdown, had the test thread stalled
  // after submitting, was released rightly. Only what comes after counts.
  TakeReleased(semaphore.get());

  // Every dropped frame would have been due by now.
  std::this_thread::sleep_for(kFrames * kSlowFrame + kMargin);
  CHECK(TakeReleased(semaphore.get()) == 0);
}

}  // namespace test
}  // namespace apu
}  // namespace xe
