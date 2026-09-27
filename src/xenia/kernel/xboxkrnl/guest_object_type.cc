/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xboxkrnl/guest_object_type.h"

namespace xe {
namespace kernel {
namespace xboxkrnl {

bool IsTitleObjectType(uint32_t type_ptr, uint32_t allocate_proc,
                       bool is_xenia_type) {
  return type_ptr != 0 && allocate_proc != 0 && !is_xenia_type;
}

ObjectTypeCheck CheckObjectType(uint32_t requested_type, uint32_t host_type,
                                uint32_t header_type) {
  if (host_type != 0 && host_type == requested_type) {
    return ObjectTypeCheck::kHostTypeMatches;
  }
  if (header_type != 0 && header_type == requested_type) {
    return ObjectTypeCheck::kGuestTypeMatches;
  }
  return host_type != 0 ? ObjectTypeCheck::kMismatch
                        : ObjectTypeCheck::kUnknown;
}

bool ShouldRunCloseProcedure(uint32_t close_proc, int32_t handle_count) {
  return close_proc != 0 && handle_count > 0;
}

bool OpenByPointerRetainsHandle(bool wrapper_existed, bool title_object_type) {
  return wrapper_existed || !title_object_type;
}

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe
