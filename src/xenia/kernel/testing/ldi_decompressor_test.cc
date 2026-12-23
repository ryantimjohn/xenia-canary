/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/util/ldi_decompressor.h"

#include <algorithm>
#include <cstdint>
#include <vector>

#include "third_party/catch/include/catch.hpp"

namespace xe {
namespace kernel {
namespace util {
namespace test {

namespace {

// Writes the LZX bitstream of one or more uncompressed blocks, exactly as
// third_party/mspack/lzxd.c decodes them: bits are taken most significant
// first out of 16-bit little-endian words.
class LzxStreamWriter {
 public:
  void WriteBits(uint32_t value, int count) {
    for (int i = count - 1; i >= 0; --i) {
      bits_.push_back((value >> i) & 1);
    }
  }

  // Pads the pending bits with zeroes up to the next 16-bit word and emits
  // them. This is the realignment an uncompressed block performs before its
  // stored R0/R1/R2 words.
  void AlignToWord() {
    while (bits_.size() % 16) {
      bits_.push_back(0);
    }
    for (size_t i = 0; i < bits_.size(); i += 16) {
      uint32_t word = 0;
      for (size_t j = 0; j < 16; ++j) {
        word = (word << 1) | bits_[i + j];
      }
      bytes_.push_back(static_cast<uint8_t>(word & 0xFF));
      bytes_.push_back(static_cast<uint8_t>(word >> 8));
    }
    bits_.clear();
  }

  void WriteUint32LE(uint32_t value) {
    for (int i = 0; i < 4; ++i) {
      bytes_.push_back(static_cast<uint8_t>(value >> (i * 8)));
    }
  }

  void WriteBytes(const std::vector<uint8_t>& data) {
    bytes_.insert(bytes_.end(), data.begin(), data.end());
  }

  const std::vector<uint8_t>& bytes() const { return bytes_; }

 private:
  std::vector<bool> bits_;
  std::vector<uint8_t> bytes_;
};

// Appends one LZX uncompressed block holding data. The very first block of a
// stream carries the Intel E8 header bit in front of the block header.
void AppendUncompressedBlock(LzxStreamWriter* writer, bool first_block,
                             const std::vector<uint8_t>& data) {
  if (first_block) {
    writer->WriteBits(0, 1);  // No Intel E8 transform.
  }
  writer->WriteBits(3, 3);  // LZX_BLOCKTYPE_UNCOMPRESSED.
  // The block length is 24 bits, read as 16 bits and then 8.
  const uint32_t length = static_cast<uint32_t>(data.size());
  writer->WriteBits(length >> 8, 16);
  writer->WriteBits(length & 0xFF, 8);
  writer->AlignToWord();
  // The block restores the LRU match offsets before its payload.
  writer->WriteUint32LE(1);
  writer->WriteUint32LE(1);
  writer->WriteUint32LE(1);
  writer->WriteBytes(data);
}

std::vector<uint8_t> MakePattern(size_t size, uint8_t seed) {
  std::vector<uint8_t> data(size);
  for (size_t i = 0; i < size; ++i) {
    data[i] = static_cast<uint8_t>(i * 7 + seed);
  }
  return data;
}

// The window that title 4D5308ED's skeletal tracking database asks for.
constexpr uint32_t kWindowSize = 0x80000;

// Decodes one block into a frame of out's size, the way LDIDecompress does.
// Returns whether it decoded, and leaves the size it produced in out_size.
bool DecodeBlock(LdiDecompressor* decompressor,
                 const std::vector<uint8_t>& block, std::vector<uint8_t>* out,
                 uint32_t* out_size) {
  *out_size = static_cast<uint32_t>(out->size());
  return decompressor->Decompress(block.data(), block.size(), out->data(),
                                  *out_size);
}

}  // namespace

TEST_CASE("LdiDecompressor decodes a single short frame", "[ldi]") {
  const std::vector<uint8_t> payload = MakePattern(100, 0x11);
  LzxStreamWriter writer;
  AppendUncompressedBlock(&writer, true, payload);

  auto decompressor = LdiDecompressor::Create(kWindowSize);
  REQUIRE(decompressor != nullptr);

  std::vector<uint8_t> out(payload.size());
  uint32_t out_size = 0;
  REQUIRE(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
  CHECK(out_size == payload.size());
  CHECK(out == payload);
}

TEST_CASE("LdiDecompressor decodes full frames and a short last one", "[ldi]") {
  // The way the skeletal tracking database is laid out: one block per frame,
  // handed over one call at a time, with 4096 bytes in the last.
  auto decompressor = LdiDecompressor::Create(kWindowSize);
  REQUIRE(decompressor != nullptr);

  const size_t frame_sizes[] = {32768, 32768, 32768, 4096};
  for (size_t i = 0; i < 4; ++i) {
    const std::vector<uint8_t> payload =
        MakePattern(frame_sizes[i], static_cast<uint8_t>(0x23 + i));
    LzxStreamWriter writer;
    AppendUncompressedBlock(&writer, i == 0, payload);

    std::vector<uint8_t> out(payload.size());
    uint32_t out_size = 0;
    CAPTURE(i);
    REQUIRE(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
    CHECK(out_size == payload.size());
    CHECK(out == payload);
  }
}

TEST_CASE("LdiDecompressor starts over after a reset", "[ldi]") {
  const std::vector<uint8_t> payload = MakePattern(100, 0x11);
  LzxStreamWriter writer;
  AppendUncompressedBlock(&writer, true, payload);

  auto decompressor = LdiDecompressor::Create(kWindowSize);
  REQUIRE(decompressor != nullptr);

  std::vector<uint8_t> out(payload.size());
  uint32_t out_size = 0;
  REQUIRE(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
  CHECK(out == payload);

  // After the reset the same stream decodes again from its first byte, header
  // bit and all, which would not parse as a continuation of the first one.
  REQUIRE(decompressor->Reset());
  out.assign(payload.size(), 0);
  REQUIRE(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
  CHECK(out_size == payload.size());
  CHECK(out == payload);
}

TEST_CASE("LdiDecompressor fails a truncated block", "[ldi]") {
  const std::vector<uint8_t> payload = MakePattern(100, 0x11);
  LzxStreamWriter writer;
  AppendUncompressedBlock(&writer, true, payload);

  auto decompressor = LdiDecompressor::Create(kWindowSize);
  REQUIRE(decompressor != nullptr);

  std::vector<uint8_t> out(payload.size());
  uint32_t out_size = 0;
  const std::vector<uint8_t> truncated(writer.bytes().begin(),
                                       writer.bytes().begin() + 20);
  CHECK_FALSE(DecodeBlock(decompressor.get(), truncated, &out, &out_size));
}

TEST_CASE("LdiDecompressor refuses frames it cannot hold", "[ldi]") {
  const std::vector<uint8_t> payload = MakePattern(100, 0x11);
  LzxStreamWriter writer;
  AppendUncompressedBlock(&writer, true, payload);

  auto decompressor = LdiDecompressor::Create(kWindowSize);
  REQUIRE(decompressor != nullptr);

  std::vector<uint8_t> out;
  uint32_t out_size = 0;
  CHECK_FALSE(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
  out.resize(LdiDecompressor::kFrameSize + 1);
  CHECK_FALSE(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
}

TEST_CASE("LdiDecompressor takes a short destination as a short frame",
          "[ldi]") {
  // A destination with some room but not enough for the block's frame. The
  // size is the frame's uncompressed size as the caller knows it, and nothing
  // in the stream tells the decoder otherwise, so a caller that asks for fewer
  // bytes than the block holds is asking for a shorter final frame and gets
  // exactly that many bytes.
  const std::vector<uint8_t> payload = MakePattern(100, 0x11);
  LzxStreamWriter writer;
  AppendUncompressedBlock(&writer, true, payload);

  auto decompressor = LdiDecompressor::Create(kWindowSize);
  REQUIRE(decompressor != nullptr);

  std::vector<uint8_t> out(50);
  uint32_t out_size = 0;
  CHECK(DecodeBlock(decompressor.get(), writer.bytes(), &out, &out_size));
  CHECK(out_size == out.size());
  CHECK(std::equal(out.begin(), out.end(), payload.begin()));
}

TEST_CASE("LdiDecompressor refuses a window outside the LZX range", "[ldi]") {
  CHECK(LdiDecompressor::Create(0x1000) == nullptr);
  CHECK(LdiDecompressor::Create(0x400000) == nullptr);
  // A window size has to be a power of two as well.
  CHECK(LdiDecompressor::Create(0x30000) == nullptr);
  CHECK(LdiDecompressor::Create(32 * 1024) != nullptr);
  CHECK(LdiDecompressor::Create(2 * 1024 * 1024) != nullptr);
}

}  // namespace test
}  // namespace util
}  // namespace kernel
}  // namespace xe
