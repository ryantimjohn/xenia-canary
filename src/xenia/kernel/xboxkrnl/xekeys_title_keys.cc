/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xboxkrnl/xekeys_title_keys.h"

#include <cctype>
#include <cstring>
#include <sstream>
#include <string>

extern "C" {
#include "third_party/aes_128/aes.h"
}

namespace xe {
namespace kernel {
namespace xboxkrnl {

namespace {

// Parses one side of a key line into 16 bytes. Accepts whitespace-separated
// tokens, each with an optional 0x/0X prefix, every remaining character a hex
// digit. Returns false unless the side yields exactly 16 bytes.
bool ParseSideHex(const std::string& side, TitleKey* out) {
  std::string hex;
  std::istringstream iss(side);
  std::string tok;
  while (iss >> tok) {
    size_t start = 0;
    if (tok.size() >= 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
      start = 2;
    }
    for (size_t i = start; i < tok.size(); ++i) {
      if (!std::isxdigit(static_cast<unsigned char>(tok[i]))) {
        return false;
      }
      hex.push_back(tok[i]);
    }
  }
  if (hex.size() != 32) {
    return false;
  }
  for (size_t i = 0; i < 16; ++i) {
    (*out)[i] =
        static_cast<uint8_t>(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
  }
  return true;
}

}  // namespace

std::vector<TitleKeyPair> ParseTitleKeyPairs(const std::string& text) {
  std::vector<TitleKeyPair> pairs;
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    // Drop anything from the first comment marker on.
    const size_t comment = line.find_first_of("#;");
    if (comment != std::string::npos) {
      line.resize(comment);
    }
    // The set/use separator is the first '=' or ':'.
    const size_t sep = line.find_first_of("=:");
    if (sep == std::string::npos) {
      continue;
    }
    TitleKeyPair pair;
    if (!ParseSideHex(line.substr(0, sep), &pair.set)) {
      continue;
    }
    if (!ParseSideHex(line.substr(sep + 1), &pair.use)) {
      continue;
    }
    pairs.push_back(pair);
  }
  return pairs;
}

bool TitleKeyVault::slot_is_set(uint32_t slot) const {
  if (slot < kSlotBase || slot >= kSlotLimit) {
    return false;
  }
  return slots_[slot - kSlotBase].set;
}

bool TitleKeyVault::get_slot_key(uint32_t slot, TitleKey* out) const {
  if (!slot_is_set(slot)) {
    return false;
  }
  *out = slots_[slot - kSlotBase].key;
  return true;
}

uint32_t TitleKeyVault::SetKey(uint32_t slot, const uint8_t* key,
                               uint32_t size) {
  if (slot < kSlotBase || slot >= kSlotLimit) {
    return kTitleKeyStatusAccessDenied;
  }
  if (size != 16) {
    return kTitleKeyStatusInvalidLength;
  }

  TitleKey incoming;
  std::memcpy(incoming.data(), key, 16);

  // Substitute the paired "use" key if the title's bytes match a known "set"
  // value; otherwise keep the bytes as given.
  TitleKey to_store = incoming;
  for (const auto& pair : pairs_) {
    if (pair.set == incoming) {
      to_store = pair.use;
      break;
    }
  }

  Slot& s = slots_[slot - kSlotBase];
  s.key = to_store;
  s.set = true;
  return kTitleKeyStatusSuccess;
}

uint32_t TitleKeyVault::AesCbc(uint32_t slot, const uint8_t* input,
                               uint32_t size, uint8_t* output, uint8_t* feed,
                               bool encrypt) {
  TitleKey key;
  if (!get_slot_key(slot, &key)) {
    return kTitleKeyStatusUnsuccessful;
  }
  if (size % 16 != 0) {
    return kTitleKeyStatusInvalidLength;
  }

  uint8_t roundkeys[AES_ROUND_KEY_SIZE];
  aes_key_schedule_128(key.data(), roundkeys);

  const uint8_t* in = input;
  uint8_t* out = output;

  if (!feed) {
    // No feed: electronic codebook, one block at a time.
    for (uint32_t i = 0; i < size; i += 16) {
      if (encrypt) {
        aes_encrypt_128(roundkeys, in, out);
      } else {
        aes_decrypt_128(roundkeys, in, out);
      }
      in += 16;
      out += 16;
    }
  } else if (encrypt) {
    // CBC encrypt: feed holds the running IV / previous ciphertext block.
    for (uint32_t i = 0; i < size; i += 16) {
      for (uint32_t j = 0; j < 16; ++j) {
        feed[j] ^= in[j];
      }
      aes_encrypt_128(roundkeys, feed, feed);
      std::memcpy(out, feed, 16);
      in += 16;
      out += 16;
    }
  } else {
    // CBC decrypt: keep a copy of the input block in case in == out.
    for (uint32_t i = 0; i < size; i += 16) {
      uint8_t tmp[16];
      std::memcpy(tmp, in, 16);
      aes_decrypt_128(roundkeys, in, out);
      for (uint32_t j = 0; j < 16; ++j) {
        out[j] ^= feed[j];
      }
      std::memcpy(feed, tmp, 16);
      in += 16;
      out += 16;
    }
  }
  return kTitleKeyStatusSuccess;
}

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe
