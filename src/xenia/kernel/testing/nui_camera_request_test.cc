/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_camera_request.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {

TEST_CASE("NuiCameraRequest fields sit where the NUI runtime writes them",
          "[nui][camera]") {
  // Offsets come from the runtime's request builders (docs/nui.md).
  CHECK(offsetof(NuiCameraRequest, code) == 0);
  CHECK(offsetof(NuiCameraRequest, arg0) == 4);
  CHECK(offsetof(NuiCameraRequest, context) == 16);
  CHECK(offsetof(NuiCameraRequest, completion) == 20);
  CHECK(offsetof(NuiCameraRequest, image_type) == 24);
  CHECK(offsetof(NuiCameraRequest, buffer) == 28);
  CHECK(offsetof(NuiCameraRequest, length) == 32);
  CHECK(sizeof(NuiCameraRequest) == 36);
  // A state query ends right after the field that receives the state.
  CHECK(kNuiCameraQueryStateRequestSize ==
        offsetof(NuiCameraRequest, arg0) + sizeof(uint32_t));
}

TEST_CASE("NuiCameraRequest parses a big-endian queue-buffer request",
          "[nui][camera]") {
  // A depth ring slot as Kinect Adventures queues it: code 5, image type 4,
  // a 0x96000-byte buffer at 0xA0000000.
  const uint8_t guest_bytes[36] = {
      0x00, 0x00, 0x00, 0x05,  // code
      0x00, 0x00, 0x00, 0x00,  // arg0
      0x00, 0x00, 0x00, 0x00,  // arg1
      0x00, 0x00, 0x00, 0x00,  // arg2
      0x83, 0x89, 0x65, 0x90,  // context (the runtime's descriptor)
      0x82, 0xD2, 0x43, 0x60,  // completion routine
      0x00, 0x00, 0x00, 0x04,  // image type: depth
      0xA0, 0x00, 0x00, 0x00,  // buffer
      0x00, 0x09, 0x60, 0x00,  // length 0x96000
  };

  NuiCameraRequest request;
  std::memcpy(&request, guest_bytes, sizeof(request));

  CHECK(request.code == kNuiCameraRequestQueueBuffer);
  CHECK(request.context == 0x83896590u);
  CHECK(request.completion == 0x82D24360u);
  CHECK(request.image_type == 4u);
  CHECK(request.buffer == 0xA0000000u);
  CHECK(request.length == 0x96000u);
}

TEST_CASE("Every known camera request code has a name", "[nui][camera]") {
  const uint32_t known_codes[] = {0,  2,  5,  11, 13, 14, 15,
                                  24, 25, 27, 30, 33, 35};
  for (uint32_t code : known_codes) {
    CHECK(std::string(NuiCameraRequestCodeName(code)) != "unknown");
  }
  CHECK(std::string(NuiCameraRequestCodeName(1)) == "unknown");
  CHECK(std::string(NuiCameraRequestCodeName(0xFFFFFFFFu)) == "unknown");
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
