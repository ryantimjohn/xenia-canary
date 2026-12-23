/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XBOXKRNL_XEKEYS_TITLE_KEYS_H_
#define XENIA_KERNEL_XBOXKRNL_XEKEYS_TITLE_KEYS_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace xe {
namespace kernel {
namespace xboxkrnl {

// Host-only model of the hypervisor title-key slots used by Harmonix titles
// (Dance Central 2/3). A game "sets" a 16-byte key into a slot in the
// 0xE0..0xE7 range with XeKeysSetKey, then asks that slot to AES a buffer with
// XeKeysAesCbc. On real hardware HvxKeysSetKey does not store the bytes the
// game hands over: it derives a different slot key from them, mixing in
// console/boot-specific system data. Because that derivation needs secrets that
// are not reproducible off-console, this model instead substitutes a
// user-supplied "use" key whenever the "set" bytes match a known pair. No
// console key, keyvault value or song key is embedded here or in the repo; the
// pairs come from a file the user provides at runtime.

using TitleKey = std::array<uint8_t, 16>;

struct TitleKeyPair {
  TitleKey set;  // the 16 bytes the title passes to XeKeysSetKey
  TitleKey use;  // the 16 bytes to store in the slot instead
};

// Status codes (a subset of X_STATUS) returned by the operations below. Kept
// local so this host-only module needs no guest headers; the _entry wrappers
// return these values verbatim as the guest X_STATUS.
inline constexpr uint32_t kTitleKeyStatusSuccess = 0x00000000u;
inline constexpr uint32_t kTitleKeyStatusUnsuccessful = 0xC0000001u;
inline constexpr uint32_t kTitleKeyStatusAccessDenied = 0xC0000022u;
// Returned when a length is not a whole number of 16-byte blocks. This mirrors
// the value the real exports return for a bad length.
inline constexpr uint32_t kTitleKeyStatusInvalidLength = 0xC8000004u;

// Parses replacement pairs from a simple, hand-editable text format so this
// never pulls in a parser dependency and is trivially testable:
//
//   # comments start with '#' or ';'
//   <32 hex chars> = <32 hex chars>      (set = use)
//
// Separators between the two hex blocks may be '=', ':', ',' or whitespace.
// Hex may contain spaces and an optional 0x prefix is tolerated per block.
// Lines that do not yield exactly two 16-byte values are skipped. Key bytes are
// never logged.
std::vector<TitleKeyPair> ParseTitleKeyPairs(const std::string& text);

class TitleKeyVault {
 public:
  static constexpr uint32_t kSlotBase = 0xE0;
  static constexpr uint32_t kSlotLimit = 0xE8;  // exclusive
  static constexpr uint32_t kSlotCount = kSlotLimit - kSlotBase;

  void set_pairs(std::vector<TitleKeyPair> pairs) { pairs_ = std::move(pairs); }
  const std::vector<TitleKeyPair>& pairs() const { return pairs_; }

  bool slot_is_set(uint32_t slot) const;
  // Copies a slot's 16-byte key into |out|. Returns false for an out-of-range
  // or unset slot. Used by tests and by XeKeysAesCbc.
  bool get_slot_key(uint32_t slot, TitleKey* out) const;

  // XeKeysSetKey for the title slots. |key|/|size| are the bytes the title
  // passed. If they match a pair's "set" value, the paired "use" value is
  // stored; otherwise the bytes are stored unchanged. Returns:
  //   AccessDenied  - slot outside 0xE0..0xE7
  //   InvalidLength - size != 16
  //   Success       - stored
  uint32_t SetKey(uint32_t slot, const uint8_t* key, uint32_t size);

  // XeKeysAesCbc for the title slots.
  //   - feed == nullptr: ECB, one 16-byte block at a time.
  //   - feed != nullptr: CBC using |feed| as the IV, updated in place exactly
  //     like the real export (last ciphertext block on encrypt, last input
  //     block on decrypt).
  // |encrypt| nonzero encrypts; zero decrypts (Dance Central decrypts).
  // Returns:
  //   Unsuccessful  - slot outside range or never set
  //   InvalidLength - size not a multiple of 16
  //   Success       - done
  uint32_t AesCbc(uint32_t slot, const uint8_t* input, uint32_t size,
                  uint8_t* output, uint8_t* feed, bool encrypt);

 private:
  struct Slot {
    bool set = false;
    TitleKey key{};
  };
  std::array<Slot, kSlotCount> slots_{};
  std::vector<TitleKeyPair> pairs_;
};

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XBOXKRNL_XEKEYS_TITLE_KEYS_H_
