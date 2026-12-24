/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_PATCHER_BUILTIN_PATCHES_H_
#define XENIA_PATCHER_BUILTIN_PATCHES_H_

#include <cstdint>

#include "xenia/memory.h"

namespace xe {
namespace patcher {

// Corrects code of a title's main executable that is known not to work in the
// emulator, without a patch file and independently of apply_patches. Call it
// once when the executable is loaded, before its code is compiled or run.
// Changes nothing unless every word that a correction relies on is the expected
// one. Returns whether anything was corrected.
bool ApplyBuiltinPatches(Memory* memory, uint32_t title_id);

}  // namespace patcher
}  // namespace xe

#endif  // XENIA_PATCHER_BUILTIN_PATCHES_H_
