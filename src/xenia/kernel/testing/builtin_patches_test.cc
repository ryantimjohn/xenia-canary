/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/patcher/builtin_patches.h"

#include <cstdint>
#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/base/memory.h"
#include "xenia/memory.h"

#include "third_party/catch/include/catch.hpp"

DECLARE_bool(builtin_patches);

namespace xe {
namespace test {
namespace {

constexpr uint32_t kDanceCentral3 = 0x373307D9;

// Where Dance Central 3 loads how long it looks at one of several people who
// are not players yet.
constexpr uint32_t kRaisedHandLoad = 0x827635DC;
constexpr uint32_t kStandingStillLoad = 0x827639C0;

struct Word {
  uint32_t address;
  uint32_t value;
};

// All the words of the main executable that matter for it.
const std::vector<Word> kImage = {
    {0x8209D3EC, 0x3E4CCCCD},          // 0.2f
    {0x820CCA74, 0x3DA3D70A},          // 0.08f
    {0x827635A8, 0x3D20820A},          // lis r9, 0x820A
    {0x827635CC, 0x3D60820D},          // lis r11, 0x820D
    {kRaisedHandLoad, 0xC3ABCA74},     // lfs f29, -0x358C(r11)
    {0x827639AC, 0x3D40820D},          // lis r10, 0x820D
    {kStandingStillLoad, 0xC3CACA74},  // lfs f30, -0x358C(r10)
};

class TitleImage {
 public:
  explicit TitleImage(const std::vector<Word>& words = kImage) {
    REQUIRE(memory_.Initialize());
    constexpr uint32_t page_size = 0x10000;
    for (uint32_t page : {0x82090000u, 0x820C0000u, 0x82760000u}) {
      REQUIRE(
          heap()->AllocFixed(page, page_size, page_size,
                             kMemoryAllocationReserve | kMemoryAllocationCommit,
                             kMemoryProtectRead | kMemoryProtectWrite));
    }
    for (const Word& word : words) {
      xe::store_and_swap<uint32_t>(
          memory_.TranslateVirtual<uint8_t*>(word.address), word.value);
    }
    for (uint32_t page : {0x82090000u, 0x820C0000u, 0x82760000u}) {
      REQUIRE(heap()->Protect(page, page_size, kMemoryProtectRead));
    }
  }

  Memory* memory() { return &memory_; }
  BaseHeap* heap() { return memory_.LookupHeap(0x82000000); }

  uint32_t Read(uint32_t address) {
    return xe::load_and_swap<uint32_t>(
        memory_.TranslateVirtual<uint8_t*>(address));
  }

  // What the title gets from the lfs instruction at the address, whose base
  // register was set by the closest lis before it.
  float LoadedAt(uint32_t address) {
    const uint32_t lfs = Read(address);
    REQUIRE(lfs >> 26 == 48);
    const uint32_t base = (lfs >> 16) & 31;
    for (uint32_t at = address - 4; at > address - 0x40; at -= 4) {
      const uint32_t lis = Read(at);
      if (lis >> 16 == (15u << 10 | base << 5)) {
        return xe::load_and_swap<float>(memory_.TranslateVirtual<uint8_t*>(
            (lis << 16) + int16_t(lfs & 0xFFFF)));
      }
    }
    FAIL("no lis for the base register");
    return 0.0f;
  }

  bool Unchanged(const std::vector<Word>& words = kImage) {
    for (const Word& word : words) {
      if (Read(word.address) != word.value) {
        return false;
      }
    }
    return true;
  }

 private:
  Memory memory_;
};

}  // namespace

TEST_CASE("Dance Central 3 looks at new players for longer than 0.08 seconds",
          "[builtin_patches]") {
  TitleImage image;
  REQUIRE(image.LoadedAt(kRaisedHandLoad) == 0.08f);
  REQUIRE(image.LoadedAt(kStandingStillLoad) == 0.08f);

  CHECK(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));

  CHECK(image.LoadedAt(kRaisedHandLoad) == 0.2f);
  CHECK(image.LoadedAt(kStandingStillLoad) == 0.2f);
  // Other code uses the constants too.
  CHECK(image.Read(0x820CCA74) == 0x3DA3D70A);
  CHECK(image.Read(0x8209D3EC) == 0x3E4CCCCD);
}

TEST_CASE("Built-in patches keep the protection of the title's pages",
          "[builtin_patches]") {
  TitleImage image;
  patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3);

  for (const Word& word : kImage) {
    uint32_t protect = 0;
    REQUIRE(image.heap()->QueryProtect(word.address, &protect));
    CHECK(protect == kMemoryProtectRead);
  }
}

TEST_CASE("Built-in patches leave other titles alone", "[builtin_patches]") {
  TitleImage image;
  CHECK_FALSE(patcher::ApplyBuiltinPatches(image.memory(), 0x4D5308ED));
  CHECK(image.Unchanged());
}

TEST_CASE("Built-in patches need every word they rely on",
          "[builtin_patches]") {
  // The base register that the patch no longer uses doesn't matter.
  for (size_t i = 0; i < kImage.size(); ++i) {
    if (kImage[i].address == 0x827635CC) {
      continue;
    }
    std::vector<Word> other_version = kImage;
    other_version[i].value ^= 1;
    TitleImage image(other_version);
    CAPTURE(i);
    CHECK_FALSE(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));
    CHECK(image.Unchanged(other_version));
  }
}

TEST_CASE("Built-in patches need the title's pages to be there",
          "[builtin_patches]") {
  Memory memory;
  REQUIRE(memory.Initialize());
  CHECK_FALSE(patcher::ApplyBuiltinPatches(&memory, kDanceCentral3));
}

TEST_CASE("Built-in patches can be switched off", "[builtin_patches]") {
  TitleImage image;
  cvars::builtin_patches = false;
  const bool applied =
      patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3);
  cvars::builtin_patches = true;
  CHECK_FALSE(applied);
  CHECK(image.Unchanged());
}

}  // namespace test
}  // namespace xe
