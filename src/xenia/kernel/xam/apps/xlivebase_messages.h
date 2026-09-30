/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_APPS_XLIVEBASE_MESSAGES_H_
#define XENIA_KERNEL_XAM_APPS_XLIVEBASE_MESSAGES_H_

#include <cstddef>
#include <cstdint>

#include "xenia/base/byte_order.h"

namespace xe {
namespace kernel {
namespace xam {
namespace apps {

// Payloads of the app 0xFC (XLIVEBASE) messages, as they are laid out in
// guest memory. Every field is big endian, the way the title wrote it.

// 0x0005800E: XUserMuteListQuery(user_index, remote_xuid, on_mute_list). The
// title's XLive library puts the first two arguments in this buffer, passes
// the address of the BOOL as the message's second argument, and returns what
// xam leaves in `result` as the call's own result.
struct X_USER_MUTE_LIST_QUERY {
  xe::be<uint32_t> user_index;
  xe::be<uint32_t> pad4;
  xe::be<uint64_t> remote_xuid;
  xe::be<uint32_t> result;
  xe::be<uint32_t> pad20;
};
static_assert(sizeof(X_USER_MUTE_LIST_QUERY) == 24, "Size matters");
static_assert(offsetof(X_USER_MUTE_LIST_QUERY, remote_xuid) == 8,
              "the XUID is stored with std at +8");
static_assert(offsetof(X_USER_MUTE_LIST_QUERY, result) == 16,
              "the result is read back from +16");

}  // namespace apps
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_APPS_XLIVEBASE_MESSAGES_H_
