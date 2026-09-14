/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_MESSAGES_H_
#define XENIA_KERNEL_XAM_NUI_MESSAGES_H_

#include <cstddef>
#include <cstdint>

#include "xenia/base/byte_order.h"

namespace xe {
namespace kernel {
namespace xam {

// Payloads of the app 0xFE messages in the 0x0002Bxxx range, as they are laid
// out in guest memory. Every field is big endian, the way the title wrote it.

// 0x0002B001: asks xam to keep the camera awake for the given time. A timeout
// of zero releases the request.
struct NuiMsg2B001 {
  xe::be<uint32_t> timeout_ms;
};
static_assert(sizeof(NuiMsg2B001) == 4, "Size matters");

// 0x0002B002: not understood yet. Sized as a placeholder so that the hex dump
// in the handler has something to report against.
struct NuiMsg2B002 {
  xe::be<uint32_t> unk[4];
};
static_assert(sizeof(NuiMsg2B002) == 16, "Size matters");

// 0x0002B003: hands xam the NUI runtime version and the HUD initialization
// flags. Kinect Adventures sends {5, 11775, flags, 0}.
struct NuiMsg2B003 {
  xe::be<uint64_t> version_major;
  xe::be<uint64_t> version_build;
  xe::be<uint32_t> flags;
  xe::be<uint32_t> reserved;
};
static_assert(sizeof(NuiMsg2B003) == 24, "Size matters");

// Payloads of the identity messages, which the NUI runtime sends while it
// brings up player recognition.

// 0x0002A005 and 0x0002A006: started with XMsgStartIORequest during identity
// initialization. What xam does with them is not known; the layout is only
// what the runtime fills in, so that the handler can check the buffer.
struct NuiMsgIdentityIoRequest {
  xe::be<uint32_t> unk0;
  xe::be<uint32_t> unk4;
  xe::be<uint64_t> unk8;
  xe::be<uint32_t> unk16;
  xe::be<uint32_t> unk20;
};
static_assert(sizeof(NuiMsgIdentityIoRequest) == 24, "Size matters");

// 0x0002C009: registers the routine xam calls when an identity event happens.
// The message is the last step of the identity initialization and its result
// is that initialization's result.
struct NuiMsg2C009 {
  xe::be<uint32_t> callback;
};
static_assert(sizeof(NuiMsg2C009) == 4, "Size matters");

// 0x0002C00C: registers one identity feature. Kinect Adventures sends about
// twenty of these, with names such as NuiV1FaceHiRes held in title memory.
struct NuiMsg2C00C {
  xe::be<uint32_t> version;
  xe::be<uint32_t> flags;
  xe::be<uint32_t> reserved;
  xe::be<uint32_t> unk12;
  xe::be<uint32_t> name_ptr;
  xe::be<uint32_t> name_length;
  xe::be<uint32_t> unk24;
  xe::be<uint32_t> unk28;
};
static_assert(sizeof(NuiMsg2C00C) == 32, "Size matters");

// Returns true when a message buffer of the given length is large enough to
// hold a payload of the given size. XMsgInProcessCall passes a length of zero
// for pointer-style messages, so zero means "unknown size" rather than "empty".
inline bool NuiMessageBufferFits(uint32_t buffer_length, size_t needed) {
  return buffer_length == 0 || buffer_length >= needed;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_MESSAGES_H_
