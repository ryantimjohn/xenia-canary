/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/nui/kinect/kinect_nui_system.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "xenia/nui/kinect/kinect_api.h"
#include "xenia/nui/nui_flags.h"
#include "xenia/nui/testing/scoped_tilt_override.h"

namespace xe {
namespace nui {
namespace kinect {
namespace test {

using xe::nui::test::ScopedTiltOverride;

// A Kinect backend that is never set up, so it loads no runtime and starts no
// pump: nothing here needs Kinect10.dll or a sensor. Starting the tilt thread
// takes both, so what can be seen here is only whether a call asks for it.
class UnsetKinectNuiSystem : public KinectNuiSystem {
 public:
  using KinectNuiSystem::tilt_wanted;
};

TEST_CASE("The Kinect backend wants no tilt thread before a tilt call",
          "[nui][kinect][tilt]") {
  UnsetKinectNuiSystem system;
  CHECK_FALSE(system.tilt_wanted());
  // The depth side is no tilt call: a title that only takes depth frames never
  // has the motor or the accelerometer touched.
  CHECK_FALSE(system.IsDevicePresent());
  CHECK(system.latest_sequence() == 0);
  CHECK(system.AcquireLatestDepthFrame() == nullptr);
  CHECK_FALSE(system.tilt_wanted());
}

TEST_CASE("Every tilt call asks the Kinect backend for its tilt thread",
          "[nui][kinect][tilt]") {
  // With no sensor ready each call answers what it always has, nothing, and
  // asks all the same: the pump starts the thread once the sensor is ready.
  UnsetKinectNuiSystem system;
  SECTION("GetTiltDegrees") {
    int32_t degrees = 0;
    CHECK_FALSE(system.GetTiltDegrees(&degrees));
  }
  SECTION("SetTiltDegrees") { CHECK_FALSE(system.SetTiltDegrees(-25)); }
  SECTION("GetGravityVector") {
    float xyz[3] = {};
    CHECK_FALSE(system.GetGravityVector(xyz));
  }
  SECTION("IsTiltMotorMoving") { CHECK_FALSE(system.IsTiltMotorMoving()); }
  CHECK(system.tilt_wanted());
}

TEST_CASE("Peeking at the tilt angle does not ask for the tilt thread",
          "[nui][kinect][tilt]") {
  // The depth preview overlay shows the angle on every draw. That is no
  // title's tilt call, so it must not get the thread started for a title that
  // never asked for it.
  UnsetKinectNuiSystem system;
  int32_t degrees = 0;
  CHECK_FALSE(system.PeekTiltDegrees(&degrees));
  CHECK_FALSE(system.PeekTiltDegrees(nullptr));
  CHECK_FALSE(system.tilt_wanted());
}

TEST_CASE("Peeking at the tilt angle gives the angle a title's read does",
          "[nui][kinect][tilt]") {
  // With no sensor, nui_tilt_override is the one angle there is to give.
  ScopedTiltOverride override_degrees(-9);
  UnsetKinectNuiSystem system;
  int32_t peeked = 0;
  REQUIRE(system.PeekTiltDegrees(&peeked));
  CHECK(peeked == -9);
  CHECK_FALSE(system.tilt_wanted());

  int32_t read = 0;
  REQUIRE(system.GetTiltDegrees(&read));
  CHECK(read == peeked);
  CHECK(system.tilt_wanted());
}

namespace {

using namespace std::chrono_literals;

// A Kinect runtime made of plain functions, with one sensor whose streams
// always have another frame. Everything about it is reset by FakeRuntime.
class FakeTexture : public api::IFrameTexture {
 public:
  std::vector<uint8_t> bytes;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override {
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  int STDMETHODCALLTYPE BufferLen() override { return int(bytes.size()); }
  int STDMETHODCALLTYPE Pitch() override { return 1280; }
  HRESULT STDMETHODCALLTYPE LockRect(UINT, api::LockedRect* rect, RECT*,
                                     DWORD) override {
    *rect = {1280, int(bytes.size()), bytes.data()};
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT, void*) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE UnlockRect(UINT) override { return S_OK; }
};

struct FakeStream {
  int type = 0;
  HANDLE event = nullptr;
  FakeTexture texture;
  api::ImageFrame frame = {};
};

struct FakeState {
  // What the fake is to do.
  HRESULT initialize_with_colour = S_OK;
  HRESULT open_colour = S_OK;
  std::atomic<HRESULT> read_colour = S_OK;
  // What was done to it.
  std::atomic<uint32_t> last_flags = 0;
  std::atomic<int> initialized = 0;
  std::atomic<int> shut_down = 0;
  std::atomic<int> depth_opened = 0;
  std::atomic<int> colour_opened = 0;
  std::atomic<int> colour_type = -1;
  std::atomic<int> angle_reads = 0;
  FakeStream depth;
  FakeStream colour;
};
std::unique_ptr<FakeState> fake;

HRESULT WINAPI FakeInitialize(DWORD flags) {
  if ((flags & api::kInitializeUsesColor) &&
      FAILED(fake->initialize_with_colour)) {
    return fake->initialize_with_colour;
  }
  fake->last_flags = flags;
  ++fake->initialized;
  return S_OK;
}
void WINAPI FakeShutdown() { ++fake->shut_down; }
HRESULT WINAPI FakeGetSensorCount(int* count) {
  *count = 1;
  return S_OK;
}
HRESULT WINAPI FakeStreamOpen(int type, int resolution, DWORD, DWORD,
                              HANDLE event, HANDLE* handle) {
  const bool is_depth = type == api::kImageTypeDepth;
  if (is_depth) {
    ++fake->depth_opened;
  } else {
    ++fake->colour_opened;
    fake->colour_type = type;
    if (FAILED(fake->open_colour)) {
      return fake->open_colour;
    }
  }
  FakeStream& stream = is_depth ? fake->depth : fake->colour;
  stream.type = type;
  stream.event = event;
  stream.frame.resolution = resolution;
  stream.frame.texture = &stream.texture;
  *handle = &stream;
  SetEvent(event);
  return S_OK;
}
HRESULT WINAPI FakeGetNextFrame(HANDLE handle, DWORD,
                                const api::ImageFrame** frame) {
  auto* stream = static_cast<FakeStream*>(handle);
  std::this_thread::sleep_for(5ms);
  if (stream == &fake->colour && FAILED(fake->read_colour.load())) {
    return fake->read_colour;
  }
  *frame = &stream->frame;
  SetEvent(stream->event);
  return S_OK;
}
HRESULT WINAPI FakeReleaseFrame(HANDLE, const api::ImageFrame*) { return S_OK; }
HRESULT WINAPI FakeGetAngle(LONG* degrees) {
  ++fake->angle_reads;
  *degrees = 4;
  return S_OK;
}
HRESULT WINAPI FakeSetAngle(LONG) { return S_OK; }
// The colour picture lies 10 pixels to the right of the depth picture. Only a
// depth value in the runtime's own form, shifted up by three bits, will do.
HRESULT WINAPI FakeMap(int, int, const api::ImageViewArea*, LONG x, LONG y,
                       USHORT depth, LONG* colour_x, LONG* colour_y) {
  if (depth & 7) {
    return E_INVALIDARG;
  }
  *colour_x = x + 10;
  *colour_y = y;
  return S_OK;
}

class FakeKinectNuiSystem : public KinectNuiSystem {
 public:
  FakeKinectNuiSystem() {
    colour_off_delay_ = 50ms;
    fake = std::make_unique<FakeState>();
    fake->depth.texture.bytes.resize(ColourFrame::kBytes);
    for (size_t i = 0; i < ColourFrame::kBytes; i += 2) {
      const uint16_t depth = 2000 << api::kDepthPixelDistanceShift;
      fake->depth.texture.bytes[i] = uint8_t(depth);
      fake->depth.texture.bytes[i + 1] = uint8_t(depth >> 8);
    }
    // U Y V Y with the column's half as the luma, and chroma near the middle.
    fake->colour.texture.bytes.resize(ColourFrame::kBytes);
    for (size_t i = 0; i < ColourFrame::kBytes; i += 2) {
      fake->colour.texture.bytes[i] = 126;
      fake->colour.texture.bytes[i + 1] =
          uint8_t(i % ColourFrame::kRowBytes / 2 / 4);
    }
  }
  ~FakeKinectNuiSystem() override { Shutdown(); }

  // How often the title would have been told that the sensor changed.
  std::atomic<int> status_changes = 0;

  void Start() {
    SetDeviceStatusCallback([this](DeviceStatus) { ++status_changes; });
    REQUIRE(Setup(nullptr) == X_STATUS_SUCCESS);
    REQUIRE(WaitForFrame(0, 5000ms));
  }

 protected:
  bool LoadRuntime(api::Exports* exports) override {
    exports->NuiInitialize = FakeInitialize;
    exports->NuiShutdown = FakeShutdown;
    exports->NuiGetSensorCount = FakeGetSensorCount;
    exports->NuiImageStreamOpen = FakeStreamOpen;
    exports->NuiImageStreamGetNextFrame = FakeGetNextFrame;
    exports->NuiImageStreamReleaseFrame = FakeReleaseFrame;
    exports->NuiCameraElevationGetAngle = FakeGetAngle;
    exports->NuiCameraElevationSetAngle = FakeSetAngle;
    exports->NuiImageGetColorPixelCoordinatesFromDepthPixelAtResolution =
        FakeMap;
    return true;
  }
};

bool Eventually(const std::function<bool()>& condition) {
  for (int i = 0; i < 1000; ++i) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(5ms);
  }
  return false;
}

// Whether another ten depth frames arrive.
bool DepthGoesOn(KinectNuiSystem* system) {
  const uint64_t now = system->latest_sequence();
  return Eventually(
      [system, now] { return system->latest_sequence() > now + 10; });
}

}  // namespace

TEST_CASE("The colour camera stays off until a title asks for it",
          "[nui][kinect][colour]") {
  FakeKinectNuiSystem system;
  system.Start();
  CHECK(DepthGoesOn(&system));
  CHECK(fake->last_flags ==
        (api::kInitializeUsesDepth | api::kInitializeUsesColor));
  CHECK(fake->colour_opened == 0);
  CHECK(system.AcquireLatestColourFrame() == nullptr);
}

TEST_CASE("A title that asks for colour gets it matched to depth",
          "[nui][kinect][colour]") {
  FakeKinectNuiSystem system;
  system.Start();
  system.SetColourWanted(true);
  REQUIRE(
      Eventually([&] { return system.AcquireLatestColourFrame() != nullptr; }));
  CHECK(fake->colour_type == api::kImageTypeColorRawYuv);
  const auto picture = system.AcquireLatestColourFrame();
  REQUIRE(picture->uyvy.size() == ColourFrame::kBytes);
  // Column 100 of depth shows column 110 of the camera, whose luma is 27.
  const uint8_t* pair = &picture->uyvy[200 * ColourFrame::kRowBytes + 200];
  CHECK(pair[0] == 126);
  CHECK(pair[1] == 27);
  CHECK(DepthGoesOn(&system));
}

TEST_CASE("Colour that is no longer wanted is switched off unnoticed",
          "[nui][kinect][colour]") {
  FakeKinectNuiSystem system;
  system.Start();
  const int status_changes = system.status_changes;
  system.SetColourWanted(true);
  REQUIRE(
      Eventually([&] { return system.AcquireLatestColourFrame() != nullptr; }));
  system.SetColourWanted(false);
  CHECK(system.AcquireLatestColourFrame() == nullptr);
  REQUIRE(Eventually([] { return fake->depth_opened == 2; }));
  CHECK(DepthGoesOn(&system));
  CHECK(fake->shut_down == 1);
  CHECK(fake->colour_opened == 1);
  CHECK(system.AcquireLatestColourFrame() == nullptr);
  // The title is told nothing, and the motor is not asked for its angle again.
  CHECK(system.status_changes == status_changes);
  CHECK(system.IsDevicePresent());
  CHECK(fake->angle_reads == 1);
  int32_t degrees = 0;
  CHECK(system.PeekTiltDegrees(&degrees));
  CHECK(degrees == 4);
  // And it can have the camera again.
  system.SetColourWanted(true);
  CHECK(
      Eventually([&] { return system.AcquireLatestColourFrame() != nullptr; }));
}

TEST_CASE("Depth goes on when the colour camera does not work",
          "[nui][kinect][colour]") {
  FakeKinectNuiSystem system;
  SECTION("The runtime does not start with colour") {
    fake->initialize_with_colour = E_FAIL;
    system.Start();
    system.SetColourWanted(true);
    CHECK(DepthGoesOn(&system));
    CHECK(fake->last_flags == api::kInitializeUsesDepth);
    CHECK(fake->colour_opened == 0);
    CHECK(system.AcquireLatestColourFrame() == nullptr);
  }
  SECTION("The stream does not open") {
    fake->open_colour = E_FAIL;
    system.Start();
    system.SetColourWanted(true);
    REQUIRE(Eventually([] { return fake->colour_opened == 1; }));
    CHECK(DepthGoesOn(&system));
    // Tried once, not over and over.
    CHECK(fake->colour_opened == 1);
    CHECK(system.AcquireLatestColourFrame() == nullptr);
  }
  SECTION("The stream breaks off") {
    system.Start();
    system.SetColourWanted(true);
    REQUIRE(Eventually(
        [&] { return system.AcquireLatestColourFrame() != nullptr; }));
    fake->read_colour = E_FAIL;
    CHECK(DepthGoesOn(&system));
  }
  CHECK(system.IsDevicePresent());
  CHECK(fake->shut_down == 0);
}

TEST_CASE("nui_color_camera=false never touches the colour camera",
          "[nui][kinect][colour]") {
  const bool saved = cvars::nui_color_camera;
  cvars::nui_color_camera = false;
  {
    FakeKinectNuiSystem system;
    system.Start();
    system.SetColourWanted(true);
    CHECK(DepthGoesOn(&system));
    CHECK(fake->last_flags == api::kInitializeUsesDepth);
    CHECK(fake->colour_opened == 0);
    CHECK(system.AcquireLatestColourFrame() == nullptr);
  }
  cvars::nui_color_camera = saved;
}

}  // namespace test
}  // namespace kinect
}  // namespace nui
}  // namespace xe
