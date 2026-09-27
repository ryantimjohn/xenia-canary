/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xboxkrnl/guest_object_type.h"

#include <cstdint>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace xboxkrnl {
namespace test {

// The NUI runtime linked into Kinect Adventures defines its image stream type
// at 0x8381E234 (pool tag "Nuio"), with its allocate procedure at 0x82D29DB0
// and its close procedure at 0x82D2AB00, and creates its stream objects with
// ObCreateObject.
constexpr uint32_t kNuiStreamType = 0x8381E234;
constexpr uint32_t kNuiStreamAllocateProc = 0x82D29DB0;
constexpr uint32_t kNuiStreamCloseProc = 0x82D2AB00;
// Any other type a title could define.
constexpr uint32_t kOtherTitleType = 0x83000100;
// A type in xenia's own kernel guest globals, standing for ExEventObjectType,
// and the trampoline its allocate procedure is.
constexpr uint32_t kXeniaEventType = 0x80040010;
constexpr uint32_t kXeniaAllocateTrampoline = 0x80070000;
// The private type xenia writes into a header it allocated itself.
constexpr uint32_t kXeniaPrivateType = 0x80041000;

TEST_CASE("A type the title defined is told from xenia's own", "[kernel][ob]") {
  CHECK(IsTitleObjectType(kNuiStreamType, kNuiStreamAllocateProc, false));
  // No readable header, so no type.
  CHECK_FALSE(IsTitleObjectType(0, 0, false));
  // One of xenia's own types keeps today's behaviour, though it has an
  // allocate procedure of its own.
  CHECK_FALSE(
      IsTitleObjectType(kXeniaEventType, kXeniaAllocateTrampoline, true));
  // The zero-filled type of a header xenia allocated itself is none of the
  // types xenia registers, and has no allocate procedure.
  CHECK_FALSE(IsTitleObjectType(kXeniaPrivateType, 0, false));
}

TEST_CASE("A reference is checked against xenia's type, then the object's",
          "[kernel][ob]") {
  // A host-native event, referenced as one.
  CHECK(CheckObjectType(kXeniaEventType, kXeniaEventType, 0) ==
        ObjectTypeCheck::kHostTypeMatches);
  // xenia's type wins even where the object's header says something else.
  CHECK(CheckObjectType(kXeniaEventType, kXeniaEventType, kNuiStreamType) ==
        ObjectTypeCheck::kHostTypeMatches);

  // A NUI stream object: xenia wraps it as an event, and the runtime asks for
  // its own type. Its header is what names that type.
  CHECK(CheckObjectType(kNuiStreamType, kXeniaEventType, kNuiStreamType) ==
        ObjectTypeCheck::kGuestTypeMatches);
  // The same with a host type xenia has no guest type for.
  CHECK(CheckObjectType(kNuiStreamType, 0, kNuiStreamType) ==
        ObjectTypeCheck::kGuestTypeMatches);

  // Asked for a type that is neither xenia's nor the header's.
  CHECK(CheckObjectType(kOtherTitleType, kXeniaEventType, kNuiStreamType) ==
        ObjectTypeCheck::kMismatch);
  // Without a header the answer is today's.
  CHECK(CheckObjectType(kNuiStreamType, kXeniaEventType, 0) ==
        ObjectTypeCheck::kMismatch);
  CHECK(CheckObjectType(kNuiStreamType, 0, 0) == ObjectTypeCheck::kUnknown);
  CHECK(CheckObjectType(kOtherTitleType, 0, kNuiStreamType) ==
        ObjectTypeCheck::kUnknown);
}

TEST_CASE("NtClose runs a close procedure on every close of a live handle",
          "[kernel][ob]") {
  // The last handle: the NUI runtime's close procedure tests for exactly 1
  // before it tears the stream down.
  CHECK(ShouldRunCloseProcedure(kNuiStreamCloseProc, 1));
  // Not the last: the console calls it all the same, and the procedure
  // returns early by itself.
  CHECK(ShouldRunCloseProcedure(kNuiStreamCloseProc, 2));
  // A type without a close procedure.
  CHECK_FALSE(ShouldRunCloseProcedure(0, 1));
  // A handle that no longer names the object.
  CHECK_FALSE(ShouldRunCloseProcedure(kNuiStreamCloseProc, 0));
  CHECK_FALSE(ShouldRunCloseProcedure(kNuiStreamCloseProc, -1));
}

TEST_CASE("ObOpenObjectByPointer retains a handle only where it always has",
          "[kernel][ob]") {
  // A new wrapper of a title-defined object: its constructor's handle is the
  // one handed out, so the title's NtClose can bring the count to zero.
  CHECK_FALSE(OpenByPointerRetainsHandle(false, true));
  // A wrapper that already existed is handed out with one more reference.
  CHECK(OpenByPointerRetainsHandle(true, true));
  // Everything else is retained as it always was.
  CHECK(OpenByPointerRetainsHandle(false, false));
  CHECK(OpenByPointerRetainsHandle(true, false));
}

}  // namespace test
}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe
