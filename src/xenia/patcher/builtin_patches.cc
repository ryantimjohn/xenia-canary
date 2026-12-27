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

// While its logo is on screen, the title loads on the main thread and a second
// thread draws the logo. Every picture walks the renderer's list of post
// processors (0x82553340, 0x825533C8, 0x82553470), and loading adds post
// processors to that list (Register, 0x82557FB0) and takes them out
// (Unregister, 0x82557900), which frees a node of the list. Now and then the
// logo thread reads a node just after it was freed. It crashes, and the main
// thread waits for it forever with the logo on screen. The title has a way to
// pause the logo thread between two pictures, and its renderer already uses it
// around its own work while loading; without a logo it does nothing. Pause the
// logo while Register or Unregister changes the list, on the main thread only:
// on the logo thread the pause would wait for itself. The code for that goes to
// the end of the last page of code, which is empty.
constexpr Word kDanceCentral3LogoPostProcessors[] = {
    // Unregister and Register go to the code at the end.
    {0x82557900, 0x7D8802A6, 0x487A4810},  // b 0x82CFC110
    {0x82557904, 0x9181FFF8, 0x9181FFF8},  // stw r12, -0x8(r1)
    {0x82557914, 0x3863015C, 0x3863015C},  // addi r3, r3, 0x15C
    {0x82557FB0, 0x7D8802A6, 0x487A416C},  // b 0x82CFC11C
    {0x82557FB4, 0x9181FFF8, 0x9181FFF8},  // stw r12, -0x8(r1)
    {0x82557FC8, 0x3BE3015C, 0x3BE3015C},  // addi r31, r3, 0x15C
    // Whether this is the main thread (0x823C1C60).
    {0x823C1C70, 0x3FE082D1, 0x3FE082D1},  // lis r31, 0x82D1
    {0x823C1C74, 0x817FEDD8, 0x817FEDD8},  // lwz r11, -0x1228(r31)
    // Pause the logo (0x82537750) and let it go on (0x82537770).
    {0x82537750, 0x3D6082EA, 0x3D6082EA},  // lis r11, 0x82EA
    {0x82537754, 0x814B107C, 0x814B107C},  // lwz r10, 0x107C(r11)
    {0x82537770, 0x3D6082EA, 0x3D6082EA},  // lis r11, 0x82EA
    {0x82537774, 0x814B1080, 0x814B1080},  // lwz r10, 0x1080(r11)
    // Unregister and Register as they were.
    {0x82CFC100, 0x00000000, 0x7D8802A6},  // mflr r12
    {0x82CFC104, 0x00000000, 0x4B85B800},  // b 0x82557904
    {0x82CFC108, 0x00000000, 0x7D8802A6},  // mflr r12
    {0x82CFC10C, 0x00000000, 0x4B85BEA8},  // b 0x82557FB4
    // Where they go now: one of them in r5, then the same for both.
    {0x82CFC110, 0x00000000, 0x3CA082D0},  // lis r5, 0x82D0
    {0x82CFC114, 0x00000000, 0x38A5C100},  // addi r5, r5, -0x3F00
    {0x82CFC118, 0x00000000, 0x4800000C},  // b 0x82CFC124
    {0x82CFC11C, 0x00000000, 0x3CA082D0},  // lis r5, 0x82D0
    {0x82CFC120, 0x00000000, 0x38A5C108},  // addi r5, r5, -0x3EF8
    {0x82CFC124, 0x00000000, 0x7D8802A6},  // mflr r12
    {0x82CFC128, 0x00000000, 0x9181FFF8},  // stw r12, -0x8(r1)
    {0x82CFC12C, 0x00000000, 0xFBA1FFE0},  // std r29, -0x20(r1)
    {0x82CFC130, 0x00000000, 0xFBC1FFE8},  // std r30, -0x18(r1)
    {0x82CFC134, 0x00000000, 0xFBE1FFF0},  // std r31, -0x10(r1)
    {0x82CFC138, 0x00000000, 0x9421FF80},  // stwu r1, -0x80(r1)
    {0x82CFC13C, 0x00000000, 0x7C7F1B78},  // mr r31, r3
    {0x82CFC140, 0x00000000, 0x7C9E2378},  // mr r30, r4
    {0x82CFC144, 0x00000000, 0x90A10050},  // stw r5, 0x50(r1)
    {0x82CFC148, 0x00000000, 0x4B6C5B19},  // bl 0x823C1C60
    {0x82CFC14C, 0x00000000, 0x547D063E},  // clrlwi r29, r3, 24
    {0x82CFC150, 0x00000000, 0x2B1D0000},  // cmplwi cr6, r29, 0
    {0x82CFC154, 0x00000000, 0x419A0008},  // beq cr6, 0x82CFC15C
    {0x82CFC158, 0x00000000, 0x4B83B5F9},  // bl 0x82537750
    {0x82CFC15C, 0x00000000, 0x81610050},  // lwz r11, 0x50(r1)
    {0x82CFC160, 0x00000000, 0x7D6903A6},  // mtctr r11
    {0x82CFC164, 0x00000000, 0x7FE3FB78},  // mr r3, r31
    {0x82CFC168, 0x00000000, 0x7FC4F378},  // mr r4, r30
    {0x82CFC16C, 0x00000000, 0x4E800421},  // bctrl
    {0x82CFC170, 0x00000000, 0x7C7F1B78},  // mr r31, r3
    {0x82CFC174, 0x00000000, 0x2B1D0000},  // cmplwi cr6, r29, 0
    {0x82CFC178, 0x00000000, 0x419A0008},  // beq cr6, 0x82CFC180
    {0x82CFC17C, 0x00000000, 0x4B83B5F5},  // bl 0x82537770
    {0x82CFC180, 0x00000000, 0x7FE3FB78},  // mr r3, r31
    {0x82CFC184, 0x00000000, 0x38210080},  // addi r1, r1, 0x80
    {0x82CFC188, 0x00000000, 0x8181FFF8},  // lwz r12, -0x8(r1)
    {0x82CFC18C, 0x00000000, 0x7D8803A6},  // mtlr r12
    {0x82CFC190, 0x00000000, 0xEBA1FFE0},  // ld r29, -0x20(r1)
    {0x82CFC194, 0x00000000, 0xEBC1FFE8},  // ld r30, -0x18(r1)
    {0x82CFC198, 0x00000000, 0xEBE1FFF0},  // ld r31, -0x10(r1)
    {0x82CFC19C, 0x00000000, 0x4E800020},  // blr
};

constexpr BuiltinPatch kBuiltinPatches[] = {
    {0x373307D9, "accept two new players below 30 FPS",
     kDanceCentral3NewPlayers},
    {0x373307D9, "keep music going below 30 FPS", kDanceCentral3Music},
    {0x373307D9, "don't hang on a stream that isn't filled",
     kDanceCentral3StreamPosition},
    {0x373307D9, "don't change post processors while the logo draws",
     kDanceCentral3LogoPostProcessors},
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
