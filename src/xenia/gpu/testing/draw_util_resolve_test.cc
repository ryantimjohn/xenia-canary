/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <cstdint>

#include "third_party/catch/include/catch.hpp"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/trace_writer.h"
#include "xenia/gpu/xenos.h"
#include "xenia/memory.h"

namespace xe {
namespace gpu {
namespace test {

namespace {

// The registers 4D5308ED's skeletal tracker programs for the resolve that
// packs its 160x120 occupancy mask, as round 18 and round 22 of the
// investigation logged them. GetResolveInfo is pure in the register file for
// this resolve - it reads no guest memory, because fetch constant 0 holds no
// vertex buffer - so the whole block rectangle derivation can be pinned here.
void SetUpOneBitPlaneResolveRegisters(RegisterFile& regs) {
  // copy_src_select 0 (colour render target 0), copy_sample_select 0, no
  // clears, copy_command 2 (kConstantOne) at bit 20.
  regs[XE_GPU_REG_RB_COPY_CONTROL] = uint32_t(xenos::CopyCommand::kConstantOne)
                                     << 20;
  regs[XE_GPU_REG_RB_COPY_DEST_BASE] = 0x150A0000;
  // 64 blocks wide, 30 blocks tall - a block-compressed destination counts
  // blocks here.
  regs[XE_GPU_REG_RB_COPY_DEST_PITCH] = 0x001E0040;
  // Endian 1 (8-in-16), format 61 (k_DXT3A_AS_1_1_1_1) at bit 7, number format
  // 0, no exponent bias, no swap.
  regs[XE_GPU_REG_RB_COPY_DEST_INFO] =
      1 | (uint32_t(xenos::TextureFormat::k_DXT3A_AS_1_1_1_1) << 7);
  // Surface pitch 160, 1x MSAA.
  regs[XE_GPU_REG_RB_SURFACE_INFO] = 160;
  // EDRAM base tile 0, k_8_8_8_8.
  regs[XE_GPU_REG_RB_COLOR_INFO] = 0;
  // The rasterized area, in pixels: 0, 0 to 160, 120.
  regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL] = 0;
  regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR] = 160 | (120 << 16);
  // Direct3D 9 leaves the screen scissor wide open.
  regs[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL] = 0;
  regs[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR] = 8192 | (8192 << 16);
  regs[XE_GPU_REG_PA_SC_WINDOW_OFFSET] = 0;
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL] = 0;
  // The compare the Direct3D 9 runtime programs beside copy command 2 when the
  // resolve carries no parameter block.
  regs[XE_GPU_REG_RB_COPY_FUNC] = 0x00001111;
  regs[XE_GPU_REG_RB_COPY_REF] = 0x80808080;
  regs[XE_GPU_REG_RB_COPY_MASK] = 0xFFFFFFFF;
}

bool GetResolveInfoForTest(const RegisterFile& regs,
                           draw_util::ResolveInfo& info_out) {
  Memory memory;
  TraceWriter trace_writer(nullptr);
  return draw_util::GetResolveInfo(regs, memory, trace_writer, 1, 1, false,
                                   false, info_out);
}

}  // namespace

TEST_CASE(
    "A constant-one resolve to one-bit planes takes its rectangle from "
    "the scissor in blocks",
    "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  // 160x120 pixels is 40x30 blocks of 4x4 pixels, and the destination's own
  // 64x30 block extent bounds it.
  CHECK(info.constant_one_blocks_x == 40);
  CHECK(info.constant_one_blocks_y == 30);
  CHECK(info.constant_one_pitch_blocks == 64);
  CHECK(info.IsOneBitPlanePack());

  // The tiled address range that 40x30 blocks of eight bytes covers, from the
  // destination's origin.
  CHECK(info.copy_dest_base == 0x150A0000);
  CHECK(info.copy_dest_extent_start == 0x150A0000);
  CHECK(info.copy_dest_extent_length == 16384);

  // The source rectangle is the block rectangle in pixels, not the
  // destination's pitch and height, which count blocks.
  CHECK(info.coordinate_info.width_div_8 == 20);
  CHECK(info.height_div_8 == 15);
}

TEST_CASE(
    "A constant-one resolve to one-bit planes carries the compare "
    "registers",
    "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  CHECK(info.copy_func == 0x00001111);
  CHECK(info.copy_ref == 0x80808080);
  CHECK(info.copy_mask == 0xFFFFFFFF);

  // The packing shader is chosen for it, and it is handed the compare and the
  // exact block rectangle rather than the rounded-up pixel one.
  draw_util::ResolveCopyShaderConstants constants;
  uint32_t group_count_x, group_count_y;
  CHECK(info.GetCopyShader(1, 1, constants, group_count_x, group_count_y) ==
        draw_util::ResolveCopyShaderIndex::kPack1bppPlanes);
  CHECK(constants.one_bit_planes.copy_func == 0x00001111);
  CHECK(constants.one_bit_planes.copy_ref == 0x80808080);
  CHECK(constants.one_bit_planes.copy_mask == 0xFFFFFFFF);
  CHECK(constants.one_bit_planes.blocks == (40 | (30 << 16)));
  // 8x8 threads of one block each cover 32x32 pixels.
  CHECK(group_count_x == 5);
  CHECK(group_count_y == 4);
}

TEST_CASE(
    "A resolve to a destination that is not one-bit planes carries no "
    "compare registers",
    "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  // The same registers, but a destination the ordinary copy shaders handle.
  regs[XE_GPU_REG_RB_COPY_CONTROL] = uint32_t(xenos::CopyCommand::kConvert)
                                     << 20;
  regs[XE_GPU_REG_RB_COPY_DEST_INFO] =
      1 | (uint32_t(xenos::TextureFormat::k_8_8_8_8) << 7);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  CHECK(info.copy_func == 0);
  CHECK(info.copy_ref == 0);
  CHECK(info.copy_mask == 0);
  CHECK(info.constant_one_blocks_x == 0);
  CHECK(info.constant_one_blocks_y == 0);
  CHECK_FALSE(info.IsOneBitPlanePack());
}

TEST_CASE(
    "A constant-one resolve packs a block the rasterized area only partly "
    "covers",
    "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  // A one-bit-plane destination and a rasterized area narrower than one 4x4
  // block. The block is the destination's addressing unit, so the pixels the
  // area does reach are only reachable by packing the whole block.
  regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR] = 2 | (2 << 16);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  CHECK(info.constant_one_blocks_x == 1);
  CHECK(info.constant_one_blocks_y == 1);
  CHECK(info.IsOneBitPlanePack());
  CHECK(info.copy_func == 0x00001111);
}

TEST_CASE(
    "A constant-one resolve packs every block row and column the rasterized "
    "area reaches into",
    "[gpu][resolve]") {
  // A rasterized area whose pixel extent is not a multiple of four still
  // reaches into the blocks its last pixels fall in, and those blocks are
  // packed - four pixels to a block in each axis, rounding up. The three
  // sizes are the levels of 4D5308ED's classification pyramid whose extent
  // stops being a multiple of four (investigation 23 rank 7): truncating
  // instead drops the last block row of each of them, and the last block
  // column of the third.
  struct SeamCase {
    uint32_t scissor_width;
    uint32_t scissor_height;
    uint32_t blocks_x;
    uint32_t blocks_y;
    uint32_t width_div_8;
    uint32_t height_div_8;
  };
  // 80 / 4 is 20 exactly; 30 / 4 is 7.5, so eight block rows. 40 / 4 is 10
  // exactly; 15 / 4 is 3.75, so four. 10 / 4 is 2.5, so three block columns,
  // and 4 / 4 is one row. The source rectangle that follows is the block
  // rectangle in pixels, rounded up to the resolve granularity of eight.
  static constexpr SeamCase kSeamCases[] = {
      {80, 30, 20, 8, 10, 4},
      {40, 15, 10, 4, 5, 2},
      {10, 4, 3, 1, 2, 1},
  };
  for (const SeamCase& seam_case : kSeamCases) {
    INFO("scissor " << seam_case.scissor_width << "x"
                    << seam_case.scissor_height);
    RegisterFile regs;
    SetUpOneBitPlaneResolveRegisters(regs);
    regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR] =
        seam_case.scissor_width | (seam_case.scissor_height << 16);
    draw_util::ResolveInfo info;
    REQUIRE(GetResolveInfoForTest(regs, info));

    CHECK(info.constant_one_blocks_x == seam_case.blocks_x);
    CHECK(info.constant_one_blocks_y == seam_case.blocks_y);
    CHECK(info.IsOneBitPlanePack());
    CHECK(info.coordinate_info.width_div_8 == seam_case.width_div_8);
    CHECK(info.height_div_8 == seam_case.height_div_8);
  }
}

TEST_CASE("The destination format alone decides against the one-bit-plane pack",
          "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  // Copy command 2 as the packing path wants it, and only the destination
  // format changed - so this pins the format gate on its own, without the
  // copy command moving with it.
  regs[XE_GPU_REG_RB_COPY_DEST_INFO] =
      1 | (uint32_t(xenos::TextureFormat::k_8_8_8_8) << 7);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  CHECK(info.copy_func == 0);
  CHECK(info.copy_ref == 0);
  CHECK(info.copy_mask == 0);
  CHECK(info.constant_one_blocks_x == 0);
  CHECK(info.constant_one_blocks_y == 0);
  CHECK_FALSE(info.IsOneBitPlanePack());
}

TEST_CASE(
    "A constant-one resolve that does not start at the destination's origin "
    "is refused",
    "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  // The rasterized area starts at pixel 8, 8 rather than at 0, 0, which moves
  // the resolve rectangle's origin with it. The packing shader writes block
  // (0, 0) of the destination for the first block it packs, so a rectangle
  // that does not start at the origin would land in the wrong blocks.
  regs[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL] = 8 | (8 << 16);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  REQUIRE(info.coordinate_info.width_div_8 != 0);
  REQUIRE(info.height_div_8 != 0);
  CHECK(info.constant_one_blocks_x == 0);
  CHECK(info.constant_one_blocks_y == 0);
  CHECK(info.copy_func == 0);
  CHECK_FALSE(info.IsOneBitPlanePack());
}

TEST_CASE("A constant-one resolve to an array destination is refused",
          "[gpu][resolve]") {
  RegisterFile regs;
  SetUpOneBitPlaneResolveRegisters(regs);
  // copy_dest_array at bit 3, slice 0. The packing shader addresses the
  // destination as a plain 2D block surface from its origin, so it has no way
  // to reach a slice of an array.
  regs[XE_GPU_REG_RB_COPY_DEST_INFO] =
      1 | (1 << 3) | (uint32_t(xenos::TextureFormat::k_DXT3A_AS_1_1_1_1) << 7);
  draw_util::ResolveInfo info;
  REQUIRE(GetResolveInfoForTest(regs, info));

  REQUIRE(info.coordinate_info.width_div_8 != 0);
  REQUIRE(info.height_div_8 != 0);
  CHECK(info.constant_one_blocks_x == 0);
  CHECK(info.constant_one_blocks_y == 0);
  CHECK(info.copy_func == 0);
  CHECK_FALSE(info.IsOneBitPlanePack());
}

}  // namespace test
}  // namespace gpu
}  // namespace xe
