/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_messages.h"

#include <cstdint>
#include <cstring>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {

TEST_CASE("NUI message structures have the sizes the guest expects",
          "[nui][messages]") {
  CHECK(sizeof(NuiMsg2B001) == 4);
  CHECK(sizeof(NuiMsg2B002) == 16);
  CHECK(sizeof(NuiMsg2B003) == 24);
  CHECK(sizeof(NuiMsgIdentityIoRequest) == 24);
  CHECK(sizeof(NuiMsg2C009) == 4);
  CHECK(sizeof(NuiMsg2C00C) == 32);
}

TEST_CASE("NuiMsg2B003 parses a big-endian guest buffer", "[nui][messages]") {
  // The bytes a title places in guest memory: version 5.11775 and a flags word.
  const uint8_t guest_bytes[24] = {
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05,  // version_major = 5
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2D, 0xFF,  // version_build = 11775
      0x40, 0x00, 0x02, 0x00,                          // flags = 0x40000200
      0x00, 0x00, 0x00, 0x00,                          // reserved = 0
  };

  NuiMsg2B003 message;
  std::memcpy(&message, guest_bytes, sizeof(message));

  CHECK(message.version_major == 5);
  CHECK(message.version_build == 11775);
  CHECK(message.flags == 0x40000200u);
  CHECK(message.reserved == 0u);
}

TEST_CASE("NuiMsg2B001 parses a big-endian timeout", "[nui][messages]") {
  const uint8_t guest_bytes[4] = {0x00, 0x00, 0x75, 0x30};  // 30000 ms

  NuiMsg2B001 message;
  std::memcpy(&message, guest_bytes, sizeof(message));

  CHECK(message.timeout_ms == 30000u);
}

TEST_CASE("NuiMsg2C009 parses the identity callback", "[nui][messages]") {
  const uint8_t guest_bytes[4] = {0x82, 0xD3, 0x1F, 0x18};

  NuiMsg2C009 message;
  std::memcpy(&message, guest_bytes, sizeof(message));

  CHECK(message.callback == 0x82D31F18u);
}

TEST_CASE("NuiMsg2C00C parses an identity feature registration",
          "[nui][messages]") {
  // One of the registrations Kinect Adventures sends, as it sits in guest
  // memory: the feature's name lives elsewhere and is pointed at.
  const uint8_t guest_bytes[32] = {
      0x00, 0x00, 0x00, 0x02,  // version = 2
      0x40, 0x00, 0x01, 0x80,  // flags = 0x40000180
      0x00, 0x00, 0x00, 0x00,  // reserved = 0
      0x00, 0x00, 0x01, 0x01,  // unk12 = 0x0101
      0x82, 0x01, 0x85, 0xC4,  // name_ptr
      0x00, 0x00, 0x00, 0x0F,  // name_length, terminator counted in
      0x00, 0x00, 0x00, 0x00,  // unk24 = 0
      0x00, 0x00, 0x00, 0x00,  // unk28 = 0
  };

  NuiMsg2C00C message;
  std::memcpy(&message, guest_bytes, sizeof(message));

  CHECK(message.version == 2u);
  CHECK(message.flags == 0x40000180u);
  CHECK(message.unk12 == 0x0101u);
  CHECK(message.name_ptr == 0x820185C4u);
  CHECK(message.name_length == 15u);
}

TEST_CASE("NuiMsgIdentityIoRequest covers the request buffer",
          "[nui][messages]") {
  // The runtime passes a length of 0x18 with these, which is exactly the
  // buffer the handler checks for.
  CHECK(NuiMessageBufferFits(0x18, sizeof(NuiMsgIdentityIoRequest)));
  CHECK_FALSE(NuiMessageBufferFits(0x10, sizeof(NuiMsgIdentityIoRequest)));
}

TEST_CASE("NuiMessageBufferFits treats a zero length as unknown",
          "[nui][messages]") {
  // XMsgInProcessCall passes a length of zero for pointer-style messages, so a
  // zero length has to be accepted rather than rejected as too small.
  CHECK(NuiMessageBufferFits(0, sizeof(NuiMsg2B003)));
  CHECK_FALSE(NuiMessageBufferFits(4, sizeof(NuiMsg2B003)));
  CHECK(NuiMessageBufferFits(24, sizeof(NuiMsg2B003)));
  CHECK(NuiMessageBufferFits(32, sizeof(NuiMsg2B003)));
  CHECK(NuiMessageBufferFits(4, sizeof(NuiMsg2B001)));
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
