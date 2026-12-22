/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xboxkrnl/xekeys_title_keys.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xboxkrnl {
namespace test {

namespace {

// Builds a 16-byte key from a hex string of exactly 32 hex digits.
TitleKey Key(const std::string& hex) {
  TitleKey k{};
  for (size_t i = 0; i < 16; ++i) {
    k[i] = static_cast<uint8_t>(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
  }
  return k;
}

}  // namespace

TEST_CASE("ParseTitleKeyPairs reads set=use lines", "[xekeys]") {
  const std::string text =
      "# a comment line\n"
      "; another comment\n"
      "\n"
      "000102030405060708090a0b0c0d0e0f = 101112131415161718191a1b1c1d1e1f\n";
  auto pairs = ParseTitleKeyPairs(text);
  REQUIRE(pairs.size() == 1);
  REQUIRE(pairs[0].set == Key("000102030405060708090a0b0c0d0e0f"));
  REQUIRE(pairs[0].use == Key("101112131415161718191a1b1c1d1e1f"));
}

TEST_CASE("ParseTitleKeyPairs tolerates separators, 0x and spaces",
          "[xekeys]") {
  const std::string text =
      "0x00 11 22 33 44 55 66 77 88 99 aa bb cc dd ee ff : "
      "0xffeeddccbbaa99887766554433221100\n"
      "garbage that is not hex\n"
      "deadbeef = tooshort\n";  // skipped: not 16 bytes each
  auto pairs = ParseTitleKeyPairs(text);
  REQUIRE(pairs.size() == 1);
  REQUIRE(pairs[0].set == Key("00112233445566778899aabbccddeeff"));
  REQUIRE(pairs[0].use == Key("ffeeddccbbaa99887766554433221100"));
}

TEST_CASE("SetKey rejects out-of-range slots and bad length", "[xekeys]") {
  TitleKeyVault vault;
  auto k = Key("000102030405060708090a0b0c0d0e0f");

  REQUIRE(vault.SetKey(0xDF, k.data(), 16) == kTitleKeyStatusAccessDenied);
  REQUIRE(vault.SetKey(0xE8, k.data(), 16) == kTitleKeyStatusAccessDenied);
  REQUIRE(vault.SetKey(0xF0, k.data(), 16) == kTitleKeyStatusAccessDenied);
  REQUIRE(vault.SetKey(0xE0, k.data(), 15) == kTitleKeyStatusInvalidLength);
  REQUIRE_FALSE(vault.slot_is_set(0xE0));
}

TEST_CASE("SetKey stores the given bytes when no pair matches", "[xekeys]") {
  TitleKeyVault vault;
  auto k = Key("00112233445566778899aabbccddeeff");
  REQUIRE(vault.SetKey(0xE3, k.data(), 16) == kTitleKeyStatusSuccess);
  REQUIRE(vault.slot_is_set(0xE3));
  TitleKey stored{};
  REQUIRE(vault.get_slot_key(0xE3, &stored));
  REQUIRE(stored == k);
}

TEST_CASE("SetKey substitutes the use key when a pair matches", "[xekeys]") {
  TitleKeyVault vault;
  auto set = Key("000102030405060708090a0b0c0d0e0f");
  auto use = Key("101112131415161718191a1b1c1d1e1f");
  vault.set_pairs({{set, use}});

  REQUIRE(vault.SetKey(0xE0, set.data(), 16) == kTitleKeyStatusSuccess);
  TitleKey stored{};
  REQUIRE(vault.get_slot_key(0xE0, &stored));
  REQUIRE(stored == use);  // the slot holds the "use" key, not the "set" bytes
}

TEST_CASE("AesCbc fails on unset or out-of-range slots", "[xekeys]") {
  TitleKeyVault vault;
  std::array<uint8_t, 16> in{}, out{};
  REQUIRE(vault.AesCbc(0xE0, in.data(), 16, out.data(), nullptr, false) ==
          kTitleKeyStatusUnsuccessful);
  REQUIRE(vault.AesCbc(0x10, in.data(), 16, out.data(), nullptr, false) ==
          kTitleKeyStatusUnsuccessful);
}

TEST_CASE("AesCbc rejects a length that is not a block multiple", "[xekeys]") {
  TitleKeyVault vault;
  auto k = Key("000102030405060708090a0b0c0d0e0f");
  vault.SetKey(0xE0, k.data(), 16);
  std::array<uint8_t, 20> in{}, out{};
  REQUIRE(vault.AesCbc(0xE0, in.data(), 20, out.data(), nullptr, false) ==
          kTitleKeyStatusInvalidLength);
}

TEST_CASE("AesCbc ECB path matches the FIPS-197 AES-128 test vector",
          "[xekeys]") {
  // FIPS-197 Appendix B / C.1: key 000102..0f, plaintext 00112233..ff ->
  // ciphertext 69c4e0d86a7b0430d8cdb78070b4c55a. Pins the slot engine to real
  // AES-128 and confirms SetKey stored the key we handed it (no pair).
  TitleKeyVault vault;
  auto key = Key("000102030405060708090a0b0c0d0e0f");
  REQUIRE(vault.SetKey(0xE0, key.data(), 16) == kTitleKeyStatusSuccess);

  auto plaintext = Key("00112233445566778899aabbccddeeff");
  std::array<uint8_t, 16> cipher{};
  // feed == nullptr -> ECB; encrypt == true.
  REQUIRE(vault.AesCbc(0xE0, plaintext.data(), 16, cipher.data(), nullptr,
                       true) == kTitleKeyStatusSuccess);
  REQUIRE(TitleKey(cipher) == Key("69c4e0d86a7b0430d8cdb78070b4c55a"));

  // And decrypting the ciphertext returns the plaintext.
  std::array<uint8_t, 16> round{};
  REQUIRE(vault.AesCbc(0xE0, cipher.data(), 16, round.data(), nullptr, false) ==
          kTitleKeyStatusSuccess);
  REQUIRE(TitleKey(round) == plaintext);
}

TEST_CASE("AesCbc CBC path round-trips and updates the feed", "[xekeys]") {
  TitleKeyVault vault;
  auto key = Key("2b7e151628aed2a6abf7158809cf4f3c");
  vault.SetKey(0xE1, key.data(), 16);

  std::array<uint8_t, 32> plaintext = {
      0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e,
      0x11, 0x73, 0x93, 0x17, 0x2a, 0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03,
      0xac, 0x9c, 0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51};
  auto iv = Key("000102030405060708090a0b0c0d0e0f");

  std::array<uint8_t, 32> cipher{};
  TitleKey feed = iv;
  REQUIRE(vault.AesCbc(0xE1, plaintext.data(), 32, cipher.data(), feed.data(),
                       true) == kTitleKeyStatusSuccess);
  // After encrypting, the feed holds the last ciphertext block.
  TitleKey last_block{};
  std::copy(cipher.end() - 16, cipher.end(), last_block.begin());
  REQUIRE(feed == last_block);

  std::array<uint8_t, 32> round{};
  TitleKey feed2 = iv;
  REQUIRE(vault.AesCbc(0xE1, cipher.data(), 32, round.data(), feed2.data(),
                       false) == kTitleKeyStatusSuccess);
  REQUIRE(round == plaintext);
}

TEST_CASE("AesCbc with a null feed does not dereference it", "[xekeys]") {
  // Regression guard: the existing XeKeysAesCbcUsingKey dereferences feed with
  // no null check. The title-slot path must treat a null feed as ECB.
  TitleKeyVault vault;
  auto key = Key("000102030405060708090a0b0c0d0e0f");
  vault.SetKey(0xE0, key.data(), 16);
  std::array<uint8_t, 16> in{}, out{};
  REQUIRE(vault.AesCbc(0xE0, in.data(), 16, out.data(), nullptr, false) ==
          kTitleKeyStatusSuccess);
}

}  // namespace test
}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe
