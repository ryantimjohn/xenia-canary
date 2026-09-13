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
