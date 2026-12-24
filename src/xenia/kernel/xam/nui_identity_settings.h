/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_IDENTITY_SETTINGS_H_
#define XENIA_KERNEL_XAM_NUI_IDENTITY_SETTINGS_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace xe {
namespace kernel {
namespace xam {

// The settings a title can ask the system for by name with message 0x2C00C,
// operation 2, and the texts the console answers on a console that is not on
// Xbox Live. All of this follows MMagTech's notes on the console's own system
// software (xenia-edge, "Settings a game reads", read from xam 17559: the table
// at 0x8160DB9C, the lookup at 0x8180DB88 and 0x81699FD8). Our own runs have
// not confirmed them: no title of ours has shown what a console answers.
//
// The values are distances between two face prints, lower meaning more alike:
// the limits up to which a face is surely, clearly or maybe an enrolled
// player's, then the limit up to which a player is taken for the owner of a
// face saved with a profile.
struct NuiIdentitySetting {
  std::string_view name;
  std::string_view text;
};

inline constexpr NuiIdentitySetting kNuiIdentitySettings[] = {
    {"NuiV1FaceLoRes", "0.0343,0.0397,0.042,0.039,0.037,0.001"},
    {"NuiV1FaceHiRes", "0.038,0.0397,0.042,0.039,0.038,0.001"},
    {"NuiV1UpFaceLoRes", "0.0343,0.0397,0.042,0.039,0.037,0.001"},
    {"NuiV1UpFaceHiRes", "0.038,0.0397,0.042,0.039,0.038,0.001"},
    {"NuiIdCfgVer", "2"},
};

// The operation of message 0x2C00C that looks a setting up by name.
inline constexpr uint32_t kNuiIdentitySettingOperation = 2;

// The longest name size, terminator counted in, that the console takes.
inline constexpr uint32_t kNuiIdentitySettingNameSizeMax = 0x13;

// The results, as the HRESULTs the console gives. The first two are
// E_INVALIDARG and HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER); a name the
// console does not know gets 0x80151802 on a console that is not on Live.
inline constexpr uint32_t kNuiIdentitySettingSuccess = 0;
inline constexpr uint32_t kNuiIdentitySettingInvalidArg = 0x80070057;
inline constexpr uint32_t kNuiIdentitySettingInsufficientBuffer = 0x8007007A;
inline constexpr uint32_t kNuiIdentitySettingUnknownName = 0x80151802;

// Whether the first name_size bytes of name are a name the console takes: a
// size from 1 to kNuiIdentitySettingNameSizeMax, starting with "Nui".
inline bool IsNuiIdentitySettingNameValid(const char* name,
                                          uint32_t name_size) {
  return name && name_size != 0 &&
         name_size <= kNuiIdentitySettingNameSizeMax && name_size >= 3 &&
         std::memcmp(name, "Nui", 3) == 0;
}

// Answers a title's request for the setting called name, into its buffer out,
// whose capacity is the title's size word. The console first checks the
// request, then empties the whole buffer, whatever it then answers, and then
// looks the name up: its text goes in with its end mark when both fit, and a
// text that does not fit gives the insufficient-buffer error with the buffer
// left empty. The size word the title passed is left as it was, whatever the
// answer; this function never sees it. Some titles parse whatever text the
// buffer holds and ignore the result, so the emptying matters.
//
// name and out are host views of the title's memory. The checks that need the
// title's pointers are the caller's: name_size is the size the title gave, and
// a null buffer or size word must be refused before the call. A buffer of no
// capacity is a buffer: nothing fits in it.
inline uint32_t AnswerNuiIdentitySetting(const char* name, uint32_t name_size,
                                         std::span<uint8_t> out) {
  if (!IsNuiIdentitySettingNameValid(name, name_size)) {
    return kNuiIdentitySettingInvalidArg;
  }
  std::fill(out.begin(), out.end(), uint8_t(0));
  // The name may be shorter than the size the title gave: its text ends at
  // the first zero byte.
  const std::string_view asked(name, strnlen(name, name_size));
  for (const NuiIdentitySetting& setting : kNuiIdentitySettings) {
    if (asked != setting.name) {
      continue;
    }
    // The text and its end mark must fit.
    if (setting.text.size() >= out.size()) {
      return kNuiIdentitySettingInsufficientBuffer;
    }
    std::memcpy(out.data(), setting.text.data(), setting.text.size());
    return kNuiIdentitySettingSuccess;
  }
  return kNuiIdentitySettingUnknownName;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_IDENTITY_SETTINGS_H_
