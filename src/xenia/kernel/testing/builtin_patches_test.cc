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
#include <cstdint>
#include <map>
#include <optional>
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

// Where it compares how many samples of a stream it has handed over in this
// frame with the most it allows itself.
constexpr uint32_t kSamplesPerFrameCompare = 0x82C57280;
// Where it checks whether the position it has worked out for a stream lies in
// what it has filled of the ring buffer, and goes back a lap if not.
constexpr uint32_t kPositionChecks = 0x8262BFCC;

// The functions that take a post processor out of the renderer's list and put
// one in, the ones they call, and the empty end of the last page of code.
constexpr uint32_t kUnregister = 0x82557900;
constexpr uint32_t kRegister = 0x82557FB0;
constexpr uint32_t kMainThread = 0x823C1C60;
constexpr uint32_t kPauseLogo = 0x82537750;
constexpr uint32_t kLetLogoGoOn = 0x82537770;
constexpr uint32_t kCodeEnd = 0x82CFC100;
constexpr uint32_t kCodeEndWords = 40;

struct Word {
  uint32_t address;
  uint32_t value;
};

std::vector<Word> PostProcessorWords() {
  std::vector<Word> words = {
      {kUnregister, 0x7D8802A6},       // mflr r12
      {0x82557904, 0x9181FFF8},        // stw r12, -0x8(r1)
      {0x82557914, 0x3863015C},        // addi r3, r3, 0x15C
      {kRegister, 0x7D8802A6},         // mflr r12
      {0x82557FB4, 0x9181FFF8},        // stw r12, -0x8(r1)
      {0x82557FC8, 0x3BE3015C},        // addi r31, r3, 0x15C
      {0x823C1C70, 0x3FE082D1},        // lis r31, 0x82D1
      {0x823C1C74, 0x817FEDD8},        // lwz r11, -0x1228(r31)
      {kPauseLogo, 0x3D6082EA},        // lis r11, 0x82EA
      {kPauseLogo + 4, 0x814B107C},    // lwz r10, 0x107C(r11)
      {kLetLogoGoOn, 0x3D6082EA},      // lis r11, 0x82EA
      {kLetLogoGoOn + 4, 0x814B1080},  // lwz r10, 0x1080(r11)
  };
  for (uint32_t i = 0; i < kCodeEndWords; ++i) {
    words.push_back({kCodeEnd + 4 * i, 0});
  }
  return words;
}

// The words of the main executable that matter for the patches, one list for
// each patch.
const std::vector<std::vector<Word>> kPatchWords = {
    {
        {0x8209D3EC, 0x3E4CCCCD},          // 0.2f
        {0x820CCA74, 0x3DA3D70A},          // 0.08f
        {0x827635A8, 0x3D20820A},          // lis r9, 0x820A
        {kRaisedHandLoad, 0xC3ABCA74},     // lfs f29, -0x358C(r11)
        {0x827639AC, 0x3D40820D},          // lis r10, 0x820D
        {kStandingStillLoad, 0xC3CACA74},  // lfs f30, -0x358C(r10)
    },
    {
        {kSamplesPerFrameCompare, 0x2F1C0800},  // cmpwi cr6, r28, 0x800
        {0x82C57284, 0x409800DC},               // bge cr6, 0x82C57360
        {0x82C5732C, 0x7F83E214},               // add r28, r3, r28
    },
    {
        {kPositionChecks, 0x7F235040},  // cmpld cr6, r3, r10
        {0x8262BFD0, 0x4D980020},       // bltlr cr6
        {0x8262BFD4, 0x796B7464},       // sldi r11, r11, 14
        {0x8262BFD8, 0x7C6B1850},       // subf r3, r11, r3
        {0x8262BFDC, 0x7F235040},       // cmpld cr6, r3, r10
        {0x8262BFE0, 0x4098FFF8},       // bge cr6, 0x8262BFD8
        {0x8262BFE4, 0x4E800020},       // blr
    },
    PostProcessorWords(),
};

// No patch relies on this one, but the title loads 0.08f with it.
constexpr Word kUnusedBase = {0x827635CC, 0x3D60820D};  // lis r11, 0x820D

std::vector<Word> Image() {
  std::vector<Word> image = {kUnusedBase};
  for (const std::vector<Word>& words : kPatchWords) {
    image.insert(image.end(), words.begin(), words.end());
  }
  return image;
}

constexpr uint32_t kPages[] = {0x82090000, 0x820C0000, 0x823C0000,
                               0x82530000, 0x82550000, 0x82620000,
                               0x82760000, 0x82C50000, 0x82CF0000};

class TitleImage {
 public:
  explicit TitleImage(const std::vector<Word>& words = Image()) {
    REQUIRE(memory_.Initialize());
    constexpr uint32_t page_size = 0x10000;
    for (uint32_t page : kPages) {
      REQUIRE(
          heap()->AllocFixed(page, page_size, page_size,
                             kMemoryAllocationReserve | kMemoryAllocationCommit,
                             kMemoryProtectRead | kMemoryProtectWrite));
    }
    for (const Word& word : words) {
      xe::store_and_swap<uint32_t>(
          memory_.TranslateVirtual<uint8_t*>(word.address), word.value);
    }
    for (uint32_t page : kPages) {
      REQUIRE(heap()->Protect(page, page_size, kMemoryProtectRead));
    }
  }

  Memory* memory() { return &memory_; }
  BaseHeap* heap() { return memory_.LookupHeap(0x82000000); }

  void Write(const Word& word) {
    REQUIRE(heap()->Protect(word.address, sizeof(uint32_t),
                            kMemoryProtectRead | kMemoryProtectWrite));
    xe::store_and_swap<uint32_t>(
        memory_.TranslateVirtual<uint8_t*>(word.address), word.value);
    REQUIRE(
        heap()->Protect(word.address, sizeof(uint32_t), kMemoryProtectRead));
  }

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

  // Runs the title's instructions from kPositionChecks on. Returns the position
  // they return, or nothing if they never do.
  std::optional<uint64_t> PositionInStream(uint64_t position,
                                           uint64_t bytes_filled,
                                           uint64_t ring_blocks) {
    uint64_t r3 = position;
    const uint64_t r10 = bytes_filled;
    uint64_t r11 = ring_blocks;
    bool less = false;
    uint32_t address = kPositionChecks;
    for (int i = 0; i < 1000; ++i) {
      const uint32_t code = Read(address);
      address += 4;
      switch (code) {
        case 0x7F235040:  // cmpld cr6, r3, r10
          less = r3 < r10;
          break;
        case 0x7F235840:  // cmpld cr6, r3, r11
          less = r3 < r11;
          break;
        case 0x796B7464:  // sldi r11, r11, 14
          r11 <<= 14;
          break;
        case 0x7C6B1850:  // subf r3, r11, r3
          r3 -= r11;
          break;
        case 0x4098FFF8:  // bge cr6, the second to last instruction
          if (!less) {
            address -= 12;
          }
          break;
        case 0x4D980020:  // bltlr cr6
          if (less) {
            return r3;
          }
          break;
        case 0x4E800020:  // blr
          return r3;
        default:
          FAIL("unknown instruction");
      }
    }
    return std::nullopt;
  }

  struct Call {
    uint32_t function;
    uint32_t r3;
    uint32_t r4;
    bool operator==(const Call&) const = default;
  };
  struct Run {
    std::vector<Call> calls;
    uint32_t result = 0;
    bool registers_kept = false;
  };

  // Runs the title's code from `function` with r3 and r4, for the kinds of
  // instructions there are at kCodeEnd. Code outside it is only called and
  // returns at once: "is this the main thread?" with `main_thread`, the
  // original Register or Unregister with kOriginalResult, the others with
  // garbage.
  static constexpr uint32_t kOriginalResult = 0x600D;
  Run RunFrom(uint32_t function, uint32_t r3, uint32_t r4, bool main_thread) {
    constexpr uint32_t kReturn = 0x12345678;
    constexpr uint32_t kStack = 0x70000000;
    uint32_t r[32] = {};
    r[1] = kStack;
    r[3] = r3;
    r[4] = r4;
    for (uint32_t i = 13; i < 32; ++i) {
      r[i] = r[i] ? r[i] : 0xA0000000 + i;
    }
    std::map<uint32_t, uint32_t> stack;
    uint32_t lr = kReturn;
    uint32_t ctr = 0;
    bool equal = false;
    Run run;
    const auto outside = [](uint32_t address) {
      return address < kCodeEnd || address >= kCodeEnd + 4 * kCodeEndWords;
    };
    const auto called = [&](uint32_t target) {
      run.calls.push_back({target, r[3], r[4]});
      r[3] = target == kMainThread ? uint32_t(main_thread) | 0x100
             : target == kRegister + 4 || target == kUnregister + 4
                 ? kOriginalResult
                 : 0xBAD;
      for (uint32_t i : {0, 4, 5, 6, 7, 8, 9, 10, 11, 12}) {
        r[i] = 0xBAD;
      }
    };
    uint32_t pc = function;
    for (int i = 0; i < 1000 && pc != kReturn; ++i) {
      if (outside(pc) && pc != function) {
        called(pc);
        pc = lr;
        continue;
      }
      const uint32_t code = Read(pc);
      const uint32_t op = code >> 26;
      const uint32_t d = (code >> 21) & 31;
      const uint32_t a = (code >> 16) & 31;
      const int32_t imm = int16_t(code & 0xFFFF);
      const uint32_t ea = (a ? r[a] : 0) + imm;
      const uint32_t ds = r[a] + int16_t(code & 0xFFFC);
      pc += 4;
      if (code == 0x7D8802A6) {  // mflr r12
        r[12] = lr;
      } else if (code == 0x7D8803A6) {  // mtlr r12
        lr = r[12];
      } else if ((code & 0xFC1FFFFF) == 0x7C0903A6) {  // mtctr
        ctr = r[d];
      } else if (code == 0x4E800421) {  // bctrl
        lr = pc;
        pc = ctr;
      } else if (code == 0x4E800020) {  // blr
        pc = lr;
      } else if (op == 18) {  // b, bl
        uint32_t target = pc - 4 + (code & 0x3FFFFFC);
        target -= (code & 0x2000000) ? 0x4000000 : 0;
        if (code & 1) {
          lr = pc;
        }
        if (outside(target) && (code & 1)) {
          called(target);
        } else {
          pc = target;
        }
      } else if (op == 16 && (code & 0xFFFF0003) == 0x419A0000) {  // beq cr6
        pc = equal ? pc - 4 + imm : pc;
      } else if (op == 10 && d == 24) {  // cmplwi cr6
        equal = r[a] == (code & 0xFFFF);
      } else if (op == 14 || op == 15) {  // addi, addis
        r[d] = (a ? r[a] : 0) + (op == 15 ? uint32_t(imm) << 16 : imm);
      } else if (op == 31 && ((code >> 1) & 0x3FF) == 444 &&
                 d == ((code >> 11) & 31)) {  // mr
        r[a] = r[d];
      } else if (op == 21 && (code & 0xFFFF) == 0x063E) {  // clrlwi 24
        r[a] = r[d] & 0xFF;
      } else if (op == 36 || op == 37) {  // stw, stwu
        stack[ea] = r[d];
        r[a] = op == 37 ? ea : r[a];
      } else if (op == 32) {  // lwz
        r[d] = stack.at(ea);
      } else if (op == 62 && (code & 3) == 0) {  // std
        stack[ds] = r[d];
      } else if (op == 58 && (code & 3) == 0) {  // ld
        r[d] = stack.at(ds);
      } else {
        FAIL("unknown instruction");
      }
    }
    run.result = r[3];
    run.registers_kept = pc == kReturn && r[1] == kStack;
    for (uint32_t i = 13; i < 32; ++i) {
      run.registers_kept &= r[i] == 0xA0000000 + i;
    }
    return run;
  }

  bool Unchanged(const std::vector<Word>& words = Image()) {
    return std::ranges::all_of(words, [this](const Word& word) {
      return Read(word.address) == word.value;
    });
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

TEST_CASE("Dance Central 3 fills a stream faster than it plays at 20 FPS",
          "[builtin_patches]") {
  constexpr int32_t kFramesPerSecond = 20;
  constexpr int32_t kSampleRate = 44100;
  TitleImage image;
  // The instruction without the number it compares with.
  constexpr uint32_t kCompare = 0x2F1C0000;
  const auto samples_per_frame = [&image]() {
    const uint32_t code = image.Read(kSamplesPerFrameCompare);
    REQUIRE((code & 0xFFFF0000) == kCompare);
    return int32_t(int16_t(code & 0xFFFF));
  };
  REQUIRE(samples_per_frame() * kFramesPerSecond < kSampleRate);

  CHECK(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));

  CHECK(samples_per_frame() * kFramesPerSecond > kSampleRate);
  // The title's decoder has no more ready in a frame.
  CHECK(samples_per_frame() <= 0x1000);
}

TEST_CASE("Dance Central 3 goes on when a stream plays past what is filled",
          "[builtin_patches]") {
  constexpr uint64_t kBlock = 0x4000;
  constexpr uint64_t kRingBlocks = 6;
  constexpr uint64_t kRing = kRingBlocks * kBlock;
  struct Look {
    uint64_t position;
    uint64_t bytes_filled;
    std::optional<uint64_t> original;
  };
  // Two blocks are filled, and it plays the third.
  const Look too_early = {0x87FA, 2 * kBlock};
  std::vector<Look> looks;
  for (uint64_t filled = 0; filled < 20; ++filled) {
    for (uint64_t played = 0; played < kRing; played += 0xFFE) {
      looks.push_back({filled / kRingBlocks * kRing + played, filled * kBlock});
    }
  }
  TitleImage image;
  for (Look& look : looks) {
    look.original =
        image.PositionInStream(look.position, look.bytes_filled, kRingBlocks);
  }
  // The title never gets an answer.
  REQUIRE_FALSE(image
                    .PositionInStream(too_early.position,
                                      too_early.bytes_filled, kRingBlocks)
                    .has_value());

  CHECK(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));

  CHECK(image.PositionInStream(too_early.position, too_early.bytes_filled,
                               kRingBlocks) == too_early.position);
  // Every answer that the title does get stays the same.
  bool all_answered = true;
  bool same_answers = true;
  for (const Look& look : looks) {
    const std::optional<uint64_t> patched =
        image.PositionInStream(look.position, look.bytes_filled, kRingBlocks);
    all_answered &= patched.has_value();
    same_answers &= !look.original.has_value() || patched == look.original;
  }
  CHECK(all_answered);
  CHECK(same_answers);
}

TEST_CASE("Dance Central 3 pauses its logo while it changes post processors",
          "[builtin_patches]") {
  constexpr uint32_t kRenderer = 0x82E9E598;
  constexpr uint32_t kPostProcessor = 0x40339970;
  using Call = TitleImage::Call;
  TitleImage image;
  for (const uint32_t function : {kUnregister, kRegister}) {
    CAPTURE(function);
    const TitleImage::Run original =
        image.RunFrom(function, kRenderer, kPostProcessor, true);
    REQUIRE(original.calls ==
            std::vector<Call>{{function + 4, kRenderer, kPostProcessor}});
  }

  CHECK(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));

  for (const uint32_t function : {kUnregister, kRegister}) {
    CAPTURE(function);
    const TitleImage::Run main =
        image.RunFrom(function, kRenderer, kPostProcessor, true);
    CHECK(main.calls.size() == 4);
    CHECK(main.calls[0].function == kMainThread);
    CHECK(main.calls[1].function == kPauseLogo);
    CHECK(main.calls[2] == Call{function + 4, kRenderer, kPostProcessor});
    CHECK(main.calls[3].function == kLetLogoGoOn);
    CHECK(main.result == TitleImage::kOriginalResult);
    CHECK(main.registers_kept);
    // The logo thread must not wait for itself.
    const TitleImage::Run other =
        image.RunFrom(function, kRenderer, kPostProcessor, false);
    CHECK(other.calls ==
          std::vector<Call>{{kMainThread, kRenderer, kPostProcessor},
                            {function + 4, kRenderer, kPostProcessor}});
    CHECK(other.result == TitleImage::kOriginalResult);
    CHECK(other.registers_kept);
  }
}

TEST_CASE("Built-in patches keep the protection of the title's pages",
          "[builtin_patches]") {
  TitleImage image;
  patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3);

  for (const Word& word : Image()) {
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

TEST_CASE("A built-in patch needs every word it relies on",
          "[builtin_patches]") {
  for (const std::vector<Word>& words : kPatchWords) {
    for (size_t i = 0; i < words.size(); ++i) {
      TitleImage image;
      std::vector<Word> other_version = words;
      other_version[i].value ^= 1;
      image.Write(other_version[i]);
      CAPTURE(words[i].address);
      CHECK(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));
      CHECK(image.Unchanged(other_version));
      for (const std::vector<Word>& others : kPatchWords) {
        if (&others != &words) {
          CHECK_FALSE(image.Unchanged(others));
        }
      }
    }
  }
}

TEST_CASE("Built-in patches leave another version of a title alone",
          "[builtin_patches]") {
  std::vector<Word> other_version = Image();
  for (Word& word : other_version) {
    word.value ^= 1;
  }
  TitleImage image(other_version);
  CHECK_FALSE(patcher::ApplyBuiltinPatches(image.memory(), kDanceCentral3));
  CHECK(image.Unchanged(other_version));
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
