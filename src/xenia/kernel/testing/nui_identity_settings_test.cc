/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_identity_settings.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace test {

namespace {

// A name as a title holds it: the text and its end mark, size counting both.
struct GuestName {
  std::array<char, 32> bytes{};
  uint32_t size = 0;
  explicit GuestName(std::string_view text) {
    std::memcpy(bytes.data(), text.data(), text.size());
    size = static_cast<uint32_t>(text.size()) + 1;
  }
};

// Returns the text a buffer holds, up to its first zero byte.
std::string TextOf(const std::array<uint8_t, 64>& buffer) {
  return std::string(reinterpret_cast<const char*>(buffer.data()));
}

}  // namespace

TEST_CASE("The five settings the console knows are answered with their texts",
          "[nui][identity_settings]") {
  struct Case {
    std::string_view name;
    std::string_view text;
  };
  const Case cases[] = {
      {"NuiV1FaceLoRes", "0.0343,0.0397,0.042,0.039,0.037,0.001"},
      {"NuiV1FaceHiRes", "0.038,0.0397,0.042,0.039,0.038,0.001"},
      {"NuiV1UpFaceLoRes", "0.0343,0.0397,0.042,0.039,0.037,0.001"},
      {"NuiV1UpFaceHiRes", "0.038,0.0397,0.042,0.039,0.038,0.001"},
      {"NuiIdCfgVer", "2"},
  };
  for (const Case& c : cases) {
    INFO(c.name);
    const GuestName name(c.name);
    std::array<uint8_t, 64> buffer;
    buffer.fill(0xCC);
    CHECK(AnswerNuiIdentitySetting(name.bytes.data(), name.size, buffer) ==
          kNuiIdentitySettingSuccess);
    CHECK(TextOf(buffer) == c.text);
    // The rest of the buffer is empty, the way the console leaves it.
    for (size_t i = c.text.size(); i < buffer.size(); ++i) {
      REQUIRE(buffer[i] == 0);
    }
  }
}

TEST_CASE("A name the console does not know empties the buffer and fails",
          "[nui][identity_settings]") {
  const GuestName name("NuiSomethingElse");
  std::array<uint8_t, 64> buffer;
  buffer.fill(0xCC);
  CHECK(AnswerNuiIdentitySetting(name.bytes.data(), name.size, buffer) ==
        0x80151802);
  // A title that ignores the result and parses what is there finds nothing,
  // not what it asked for before.
  for (uint8_t byte : buffer) {
    REQUIRE(byte == 0);
  }
}

TEST_CASE("A text that does not fit with its end mark leaves the buffer empty",
          "[nui][identity_settings]") {
  const GuestName name("NuiIdCfgVer");
  std::array<uint8_t, 64> buffer;
  // "2" and its end mark need two bytes.
  buffer.fill(0xCC);
  CHECK(AnswerNuiIdentitySetting(name.bytes.data(), name.size,
                                 std::span<uint8_t>(buffer).first(1)) ==
        0x8007007A);
  CHECK(buffer[0] == 0);
  CHECK(buffer[1] == 0xCC);  // Only the capacity the title gave is touched.

  buffer.fill(0xCC);
  CHECK(AnswerNuiIdentitySetting(name.bytes.data(), name.size,
                                 std::span<uint8_t>(buffer).first(2)) ==
        kNuiIdentitySettingSuccess);
  CHECK(buffer[0] == '2');
  CHECK(buffer[1] == 0);
  CHECK(buffer[2] == 0xCC);
}

TEST_CASE("A name that is not one of the Nui names is refused",
          "[nui][identity_settings]") {
  std::array<uint8_t, 64> buffer;
  buffer.fill(0xCC);
  const GuestName not_nui("Other");
  CHECK(AnswerNuiIdentitySetting(not_nui.bytes.data(), not_nui.size, buffer) ==
        0x80070057);
  // Refused before the buffer is emptied.
  CHECK(buffer[0] == 0xCC);

  // The longest name the console takes is 0x13 bytes with its end mark; one
  // more is refused.
  const GuestName longest("Nui12345678901234");
  REQUIRE(longest.size == 0x12);
  CHECK(AnswerNuiIdentitySetting(longest.bytes.data(), longest.size, buffer) ==
        0x80151802);
  const GuestName too_long("Nui123456789012345");
  REQUIRE(too_long.size == 0x13);
  CHECK(AnswerNuiIdentitySetting(too_long.bytes.data(), too_long.size,
                                 buffer) == 0x80151802);
  const GuestName much_too_long("Nui1234567890123456");
  REQUIRE(much_too_long.size == 0x14);
  CHECK(AnswerNuiIdentitySetting(much_too_long.bytes.data(), much_too_long.size,
                                 buffer) == 0x80070057);

  CHECK(AnswerNuiIdentitySetting(nullptr, 5, buffer) == 0x80070057);
  const GuestName ok("NuiIdCfgVer");
  CHECK(AnswerNuiIdentitySetting(ok.bytes.data(), 0, buffer) == 0x80070057);
  // A buffer of no capacity is a buffer: nothing fits in it.
  CHECK(AnswerNuiIdentitySetting(ok.bytes.data(), ok.size,
                                 std::span<uint8_t>()) == 0x8007007A);
  const GuestName unknown("NuiNothing");
  CHECK(AnswerNuiIdentitySetting(unknown.bytes.data(), unknown.size,
                                 std::span<uint8_t>()) == 0x80151802);
}

}  // namespace test
}  // namespace xam
}  // namespace kernel
}  // namespace xe
