/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/apps/xlivebase_messages.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace apps {
namespace test {

TEST_CASE("The mute list query is laid out the way the title builds it",
          "[xam][xlivebase]") {
  // Kinect Adventures' XUserMuteListQuery (0x82d8f660) stores the user index
  // with stw at +0, the XUID with std at +8 and a zero with stw at +16, and
  // returns whatever is at +16 after the call.
  CHECK(sizeof(X_USER_MUTE_LIST_QUERY) == 24);
  CHECK(offsetof(X_USER_MUTE_LIST_QUERY, user_index) == 0);
  CHECK(offsetof(X_USER_MUTE_LIST_QUERY, remote_xuid) == 8);
  CHECK(offsetof(X_USER_MUTE_LIST_QUERY, result) == 16);
}

TEST_CASE("The mute list query parses a big-endian guest buffer",
          "[xam][xlivebase]") {
  const uint8_t guest[24] = {
      0x00, 0x00, 0x00, 0x02,                          // user index 2
      0x00, 0x00, 0x00, 0x00,                          // padding
      0xE0, 0x00, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB,  // remote XUID
      0x00, 0x00, 0x00, 0x00,                          // result, zeroed
      0x00, 0x00, 0x00, 0x00,                          // padding
  };
  X_USER_MUTE_LIST_QUERY query;
  std::memcpy(&query, guest, sizeof(query));
  CHECK(query.user_index == 2u);
  CHECK(query.remote_xuid == 0xE0000123456789ABull);
  CHECK(query.result == 0u);

  // The answer goes back the same way round.
  query.result = 0x525;
  uint8_t answered[24];
  std::memcpy(answered, &query, sizeof(answered));
  CHECK(answered[16] == 0x00);
  CHECK(answered[17] == 0x00);
  CHECK(answered[18] == 0x05);
  CHECK(answered[19] == 0x25);
}

}  // namespace test
}  // namespace apps
}  // namespace xam
}  // namespace kernel
}  // namespace xe
