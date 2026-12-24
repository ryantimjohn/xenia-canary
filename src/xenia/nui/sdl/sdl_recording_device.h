/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_SDL_SDL_RECORDING_DEVICE_H_
#define XENIA_NUI_SDL_SDL_RECORDING_DEVICE_H_

#include <memory>
#include <string_view>

#include "xenia/nui/microphone_source.h"

namespace xe {
namespace nui {
namespace sdl {

// Opens the recording device FindRecordingDevice picks for `name`, and starts
// recording. Null, after a line in the log, when there is no such device or it
// can't be opened.
std::unique_ptr<RecordingDevice> OpenRecordingDevice(std::string_view name);

}  // namespace sdl
}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_SDL_SDL_RECORDING_DEVICE_H_
