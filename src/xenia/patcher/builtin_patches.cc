/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/patcher/builtin_patches.h"

#include <algorithm>
#include <span>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"

DEFINE_bool(builtin_patches, true,
            "Correct code of some titles that is known not to work in the "
            "emulator. Independent of apply_patches.",
            "General");

namespace xe {
namespace patcher {
namespace {

struct Word {
  uint32_t address;
  uint32_t original;
  // The same as the original for a word that the patch only relies on.
  uint32_t patched;
};

struct BuiltinPatch {
  uint32_t title_id;
  const char* name;
  std::span<const Word> words;
};

// While several people are in view who are not players yet, the title has the
// tracker follow one after the other, for 0.08 seconds each. It gets the
// skeleton of the person it asked for two of its frames later. That is in time
// at 30 frames per second, but at 20 the title has nearly always just moved on,
// so two people who come in together don't become players. Load 0.2 seconds
// from another constant instead.
constexpr Word kDanceCentral3NewPlayers[] = {
    {0x820CCA74, 0x3DA3D70A, 0x3DA3D70A},  // 0.08f
    {0x8209D3EC, 0x3E4CCCCD, 0x3E4CCCCD},  // 0.2f
    // Looking for a raised hand, during a song (0x82763578).
    {0x827635A8, 0x3D20820A, 0x3D20820A},  // lis r9, 0x820A
    {0x827635DC, 0xC3ABCA74, 0xC3A9D3EC},  // lfs f29, -0x2C14(r9)
    // Looking for someone standing still, in the menus (0x82763990).
    {0x827639AC, 0x3D40820D, 0x3D40820A},  // lis r10, 0x820A
    {0x827639C0, 0xC3CACA74, 0xC3CAD3EC},  // lfs f30, -0x2C14(r10)
};

// Once a frame the title moves at most 2,048 decoded samples of a stream to the
// ring buffer that is played. At 20 frames per second that is less than what is
// played. Every 15 seconds or so a song runs out of samples, the last 1.1
// seconds are played again, and the song's clock goes back by as much. Move all
// that the title's decoder keeps ready, which is up to 4,096 samples.
constexpr Word kDanceCentral3Music[] = {
    {0x82C57280, 0x2F1C0800, 0x2F1C1000},  // cmpwi cr6, r28, 0x1000
    {0x82C57284, 0x409800DC, 0x409800DC},  // bge cr6, 0x82C57360
    {0x82C5732C, 0x7F83E214, 0x7F83E214},  // add r28, r3, r28
};

// To repeat a part of a song, the title fades over to a second stream, and
// starts it without checking that it is filled. When such a stream plays past
// what is filled before the ring buffer was full once, there is no earlier lap
// that the position could belong to, and the title looks for one forever.
// Return a position in the first lap as it is. For a later one, going back once
// is always enough.
constexpr Word kDanceCentral3StreamPosition[] = {
    {0x8262BFCC, 0x7F235040, 0x7F235040},  // cmpld cr6, r3, r10
    {0x8262BFD0, 0x4D980020, 0x4D980020},  // bltlr cr6
    {0x8262BFD4, 0x796B7464, 0x796B7464},  // sldi r11, r11, 14
    {0x8262BFD8, 0x7C6B1850, 0x7F235840},  // cmpld cr6, r3, r11
    {0x8262BFDC, 0x7F235040, 0x4D980020},  // bltlr cr6
    {0x8262BFE0, 0x4098FFF8, 0x7C6B1850},  // subf r3, r11, r3
    {0x8262BFE4, 0x4E800020, 0x4E800020},  // blr
};

constexpr BuiltinPatch kBuiltinPatches[] = {
    {0x373307D9, "accept two new players below 30 FPS",
     kDanceCentral3NewPlayers},
    {0x373307D9, "keep music going below 30 FPS", kDanceCentral3Music},
    {0x373307D9, "don't hang on a stream that isn't filled",
     kDanceCentral3StreamPosition},
};

bool IsOriginal(Memory* memory, const Word& word) {
  return memory->QueryRangeAccess(word.address, sizeof(uint32_t)) !=
             xe::memory::PageAccess::kNoAccess &&
         xe::load_and_swap<uint32_t>(
             memory->TranslateVirtual<uint8_t*>(word.address)) == word.original;
}

void Write(Memory* memory, const Word& word) {
  BaseHeap* heap = memory->LookupHeap(word.address);
  uint32_t protect = 0;
  heap->QueryProtect(word.address, &protect);
  heap->Protect(word.address, sizeof(uint32_t),
                kMemoryProtectRead | kMemoryProtectWrite);
  xe::store_and_swap<uint32_t>(memory->TranslateVirtual<uint8_t*>(word.address),
                               word.patched);
  heap->Protect(word.address, sizeof(uint32_t), protect);
}

}  // namespace

bool ApplyBuiltinPatches(Memory* memory, uint32_t title_id) {
  if (!cvars::builtin_patches) {
    return false;
  }
  bool applied = false;
  for (const BuiltinPatch& patch : kBuiltinPatches) {
    if (patch.title_id != title_id) {
      continue;
    }
    if (!std::ranges::all_of(patch.words, [memory](const Word& word) {
          return IsOriginal(memory, word);
        })) {
      XELOGW("Built-in patch for {:08X} doesn't fit this version: {}",
             patch.title_id, patch.name);
      continue;
    }
    for (const Word& word : patch.words) {
      if (word.patched != word.original) {
        Write(memory, word);
      }
    }
    XELOGI("Built-in patch for {:08X} applied: {}", patch.title_id, patch.name);
    applied = true;
  }
  return applied;
}

}  // namespace patcher
}  // namespace xe
