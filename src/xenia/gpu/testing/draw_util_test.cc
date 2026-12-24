/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <algorithm>
#include <cstdint>

#include "third_party/catch/include/catch.hpp"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/xenos.h"

namespace xe {
namespace gpu {
namespace test {

namespace {

// IsRasterizationPotentiallyDone reads four registers and the caller's answer
// to "does the pixel shader this draw would use write to memory". Only the
// registers are set up here; the shader is a bool the caller supplies, which
// is the whole point of the contract in draw_util.h - every caller must
// supply the same value.
void SetUpRasterizedDrawRegisters(RegisterFile& regs) {
  // A surface to rasterize into. Zero would mean no draw at all.
  regs[XE_GPU_REG_RB_SURFACE_INFO] = 640;
  // Colour and depth, the ordinary mode.
  regs[XE_GPU_REG_RB_MODECONTROL] = uint32_t(xenos::EdramMode::kColorDepth);
  // Vertex shader exports one position vector - the frame buffer export is
  // not suppressed.
  regs[XE_GPU_REG_SQ_PROGRAM_CNTL] =
      uint32_t(xenos::VertexShaderExportMode::kPosition1Vector) << 24;
  // Neither face culled.
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL] = 0;
}

void SetEdramMode(RegisterFile& regs, xenos::EdramMode mode) {
  regs[XE_GPU_REG_RB_MODECONTROL] = uint32_t(mode);
}

void SetFrameBufferExportSuppressed(RegisterFile& regs) {
  regs[XE_GPU_REG_SQ_PROGRAM_CNTL] =
      uint32_t(xenos::VertexShaderExportMode::kMultipass) << 24;
}

}  // namespace

TEST_CASE("An ordinary draw is rasterized whatever its pixel shader exports",
          "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);

  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
  // Not a polygon, so the face culling bits are not consulted.
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, false, false));
}

TEST_CASE("A draw into no EDRAM surface is not rasterized", "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  regs[XE_GPU_REG_RB_SURFACE_INFO] = 0;

  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  // A memory-exporting pixel shader does not resurrect it either - without a
  // surface there are no samples to run it on.
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
}

TEST_CASE("A polygonal draw with both faces culled is not rasterized",
          "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  // cull_front at bit 0, cull_back at bit 1.
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL] = 0x3;

  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
  // The bits describe polygon faces, so a non-polygonal primitive ignores
  // them.
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, false, true));
  // One face alone is not enough to drop the draw.
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL] = 0x1;
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
}

TEST_CASE("Only the two EDRAM modes that touch the surface rasterize",
          "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);

  SetEdramMode(regs, xenos::EdramMode::kColorDepth);
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  SetEdramMode(regs, xenos::EdramMode::kDepthOnly);
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, false));

  // Neither of these writes to the EDRAM surface at all, so no sample of the
  // draw is taken - with or without a memory-exporting pixel shader.
  SetEdramMode(regs, xenos::EdramMode::kNoOperation);
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
  SetEdramMode(regs, xenos::EdramMode::kCopy);
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
}

TEST_CASE(
    "A draw whose frame buffer export is suppressed is rasterized only for a "
    "memory-exporting pixel shader",
    "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  SetFrameBufferExportSuppressed(regs);
  REQUIRE(draw_util::IsFrameBufferExportSuppressed(regs));

  // Nothing observable would be left of it, so it can be dropped entirely.
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  // The memory it writes is the only thing the guest will read of it, so the
  // draw is kept and the pixel shader runs.
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
}

TEST_CASE(
    "A suppressed-export draw in the depth-only mode is not rasterized when "
    "its pixel shader is reported as not exporting",
    "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  SetFrameBufferExportSuppressed(regs);
  SetEdramMode(regs, xenos::EdramMode::kDepthOnly);

  // The pixel shader is never used with kDepthOnly - see xenos::EdramMode -
  // so it cannot export anything, and the caller that knows this must pass
  // false. The command processors do: they compute the flag with the same
  // EDRAM mode condition they then bind the pixel shader by, so that this
  // function, the pipeline cache and they themselves reach one answer.
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
}

TEST_CASE(
    "A suppressed-export draw in the depth-only mode is rasterized when the "
    "caller reports a memory-exporting pixel shader",
    "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  SetFrameBufferExportSuppressed(regs);
  SetEdramMode(regs, xenos::EdramMode::kDepthOnly);

  // Passed the value a caller that ignored the EDRAM mode would supply, the
  // function says the draw is rasterized - and that is the disagreement the
  // contract in draw_util.h forbids, because the pipeline setup would then be
  // asked for a pipeline with the pixel shader disabled. The function takes
  // the flag as it is given; the mode condition is the caller's to apply.
  CHECK(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
}

TEST_CASE("Suppressed framebuffer exports leave color and depth untouched",
          "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  regs[XE_GPU_REG_RB_COLOR_MASK] = 0xFFFF;
  // Enable depth testing/writes and stencil testing.
  regs[XE_GPU_REG_RB_DEPTHCONTROL] = 0x7;
  CHECK(draw_util::GetNormalizedColorMask(regs, 0xF) != 0);
  CHECK(draw_util::GetNormalizedDepthControl(regs).value != 0);
  SetFrameBufferExportSuppressed(regs);
  CHECK(draw_util::GetNormalizedColorMask(regs, 0xF) == 0);
  CHECK(draw_util::GetNormalizedDepthControl(regs).value == 0);
}

TEST_CASE("Post-hi-Z kills without a VIZ ID still suppress rasterization",
          "[gpu][draw]") {
  RegisterFile regs;
  SetUpRasterizedDrawRegisters(regs);
  auto viz_query = regs.Get<reg::PA_SC_VIZ_QUERY>();
  viz_query.kill_pix_post_hi_z = 1;
  viz_query.viz_query_ena = 0;
  regs[XE_GPU_REG_PA_SC_VIZ_QUERY] = viz_query.value;
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, false));
  CHECK_FALSE(draw_util::IsRasterizationPotentiallyDone(regs, true, true));
}

TEST_CASE("A single rectangle without depth is told from the rest of a frame",
          "[draw_util]") {
  using draw_util::IsSingleRectangleWithoutDepth;
  using xenos::PrimitiveType;
  reg::RB_DEPTHCONTROL no_tests;
  no_tests.value = 0;

  // Every way to draw one rectangle.
  CHECK(IsSingleRectangleWithoutDepth(PrimitiveType::kRectangleList, 3,
                                      no_tests));
  CHECK(IsSingleRectangleWithoutDepth(PrimitiveType::kQuadList, 4, no_tests));
  CHECK(IsSingleRectangleWithoutDepth(PrimitiveType::kQuadStrip, 4, no_tests));
  CHECK(IsSingleRectangleWithoutDepth(PrimitiveType::kTriangleStrip, 4,
                                      no_tests));
  CHECK(
      IsSingleRectangleWithoutDepth(PrimitiveType::kTriangleFan, 4, no_tests));
  CHECK(
      IsSingleRectangleWithoutDepth(PrimitiveType::kTriangleList, 6, no_tests));

  // More than one, less than one, or not a rectangle.
  CHECK_FALSE(IsSingleRectangleWithoutDepth(PrimitiveType::kRectangleList, 6,
                                            no_tests));
  CHECK_FALSE(
      IsSingleRectangleWithoutDepth(PrimitiveType::kQuadList, 400, no_tests));
  CHECK_FALSE(
      IsSingleRectangleWithoutDepth(PrimitiveType::kTriangleList, 3, no_tests));
  CHECK_FALSE(IsSingleRectangleWithoutDepth(PrimitiveType::kTriangleStrip, 900,
                                            no_tests));
  CHECK_FALSE(
      IsSingleRectangleWithoutDepth(PrimitiveType::kPointList, 4, no_tests));

  // Something in the scene, which the depth or stencil test can hide.
  reg::RB_DEPTHCONTROL depth = no_tests;
  depth.z_enable = 1;
  CHECK_FALSE(
      IsSingleRectangleWithoutDepth(PrimitiveType::kRectangleList, 3, depth));
  reg::RB_DEPTHCONTROL stencil = no_tests;
  stencil.stencil_enable = 1;
  CHECK_FALSE(
      IsSingleRectangleWithoutDepth(PrimitiveType::kQuadList, 4, stencil));
}

namespace {

float GetTestBlendFactor(xenos::BlendFactor factor, float src, float src_alpha,
                         float dest) {
  switch (factor) {
    case xenos::BlendFactor::kZero:
      return 0.0f;
    case xenos::BlendFactor::kOne:
      return 1.0f;
    case xenos::BlendFactor::kSrcColor:
      return src;
    case xenos::BlendFactor::kOneMinusSrcColor:
      return 1.0f - src;
    case xenos::BlendFactor::kSrcAlpha:
      return src_alpha;
    case xenos::BlendFactor::kOneMinusSrcAlpha:
      return 1.0f - src_alpha;
    case xenos::BlendFactor::kDstColor:
      return dest;
    case xenos::BlendFactor::kOneMinusDstColor:
      return 1.0f - dest;
    default:
      FAIL("Factor not needed by the tests");
      return 0.0f;
  }
}

// The Xenos applies the factors for all operations, the host only for those
// other than MIN and MAX.
float TestBlend(xenos::BlendFactor src_factor, xenos::BlendOp op,
                xenos::BlendFactor dest_factor, float src, float src_alpha,
                float dest, bool host) {
  bool is_min_max = op == xenos::BlendOp::kMin || op == xenos::BlendOp::kMax;
  float s = src, d = dest;
  if (!host || !is_min_max) {
    s *= GetTestBlendFactor(src_factor, src, src_alpha, dest);
    d *= GetTestBlendFactor(dest_factor, src, src_alpha, dest);
  }
  switch (op) {
    case xenos::BlendOp::kAdd:
      return std::min(s + d, 1.0f);
    case xenos::BlendOp::kMin:
      return std::min(s, d);
    case xenos::BlendOp::kMax:
      return std::max(s, d);
    default:
      FAIL("Operation not needed by the tests");
      return 0.0f;
  }
}

reg::RB_BLENDCONTROL MakeTestBlendControl(xenos::BlendFactor src_factor,
                                          xenos::BlendOp op,
                                          xenos::BlendFactor dest_factor) {
  reg::RB_BLENDCONTROL blend_control = {};
  blend_control.color_srcblend = src_factor;
  blend_control.color_comb_fcn = op;
  blend_control.color_destblend = dest_factor;
  blend_control.alpha_srcblend = src_factor;
  blend_control.alpha_comb_fcn = op;
  blend_control.alpha_destblend = dest_factor;
  return blend_control;
}

}  // namespace

TEST_CASE("MIN and MAX with a zero blend factor are exact on the host",
          "[gpu][blend]") {
  using xenos::BlendFactor;
  using xenos::BlendOp;
  BlendOp op = GENERATE(BlendOp::kMin, BlendOp::kMax);
  BlendFactor factor =
      GENERATE(BlendFactor::kZero, BlendFactor::kOne, BlendFactor::kSrcColor,
               BlendFactor::kSrcAlpha, BlendFactor::kOneMinusSrcAlpha,
               BlendFactor::kDstColor);
  bool src_is_zero = GENERATE(false, true);
  BlendFactor src_factor = src_is_zero ? BlendFactor::kZero : factor;
  BlendFactor dest_factor = src_is_zero ? factor : BlendFactor::kZero;
  reg::RB_BLENDCONTROL host = draw_util::GetHostFixedFunctionBlendControl(
      MakeTestBlendControl(src_factor, op, dest_factor),
      xenos::ColorRenderTargetFormat::k_8_8_8_8);
  for (uint32_t i = 0; i < 125; ++i) {
    float s = (i % 5) * 0.25f, a = (i / 5 % 5) * 0.25f, d = (i / 25) * 0.25f;
    float guest = TestBlend(src_factor, op, dest_factor, s, a, d, false);
    CHECK(TestBlend(host.color_srcblend, host.color_comb_fcn,
                    host.color_destblend, s, a, d, true) == guest);
    CHECK(TestBlend(host.alpha_srcblend, host.alpha_comb_fcn,
                    host.alpha_destblend, s, a, d, true) == guest);
  }
}

TEST_CASE("MAX with complementary blend factors is not worse on the host",
          "[gpu][blend]") {
  using xenos::BlendFactor;
  using xenos::BlendOp;
  BlendFactor src_factor =
      GENERATE(BlendFactor::kSrcColor, BlendFactor::kOneMinusSrcColor,
               BlendFactor::kSrcAlpha, BlendFactor::kOneMinusSrcAlpha,
               BlendFactor::kDstColor, BlendFactor::kOneMinusDstColor);
  BlendFactor dest_factor = BlendFactor(uint32_t(src_factor) ^ 1);
  reg::RB_BLENDCONTROL host = draw_util::GetHostFixedFunctionBlendControl(
      MakeTestBlendControl(src_factor, BlendOp::kMax, dest_factor),
      xenos::ColorRenderTargetFormat::k_8_8_8_8);
  for (uint32_t i = 0; i < 125; ++i) {
    float s = (i % 5) * 0.25f, a = (i / 5 % 5) * 0.25f, d = (i / 25) * 0.25f;
    float guest =
        TestBlend(src_factor, BlendOp::kMax, dest_factor, s, a, d, false);
    float unfactored =
        TestBlend(src_factor, BlendOp::kMax, dest_factor, s, a, d, true);
    float blended = TestBlend(host.color_srcblend, host.color_comb_fcn,
                              host.color_destblend, s, a, d, true);
    CHECK(blended >= guest);
    CHECK(blended <= unfactored);
  }
  CHECK(host.color_comb_fcn == BlendOp::kAdd);
  CHECK(host.alpha_comb_fcn == BlendOp::kAdd);
}

TEST_CASE("MAX with complementary factors is kept if they may be above 1",
          "[gpu][blend]") {
  using xenos::BlendFactor;
  using xenos::BlendOp;
  // max(4 * 4, 10 * (1 - 4)) = 16, the maximum without the factors is 10, but
  // the sum is -14.
  BlendFactor src_factor =
      GENERATE(BlendFactor::kSrcColor, BlendFactor::kOneMinusSrcColor,
               BlendFactor::kSrcAlpha, BlendFactor::kOneMinusSrcAlpha,
               BlendFactor::kDstColor, BlendFactor::kOneMinusDstColor,
               BlendFactor::kConstantColor, BlendFactor::kConstantAlpha);
  auto format = GENERATE(
      xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT,
      xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16);
  reg::RB_BLENDCONTROL blend_control = MakeTestBlendControl(
      src_factor, BlendOp::kMax, BlendFactor(uint32_t(src_factor) ^ 1));
  CHECK(draw_util::GetHostFixedFunctionBlendControl(blend_control, format)
            .value == blend_control.value);
  // A zero factor is still exact.
  blend_control =
      MakeTestBlendControl(BlendFactor::kZero, BlendOp::kMax, src_factor);
  reg::RB_BLENDCONTROL host =
      draw_util::GetHostFixedFunctionBlendControl(blend_control, format);
  CHECK(host.color_comb_fcn == BlendOp::kAdd);
  CHECK(host.alpha_comb_fcn == BlendOp::kAdd);
}

TEST_CASE("Other blending is passed to the host unchanged", "[gpu][blend]") {
  using xenos::BlendFactor;
  using xenos::BlendOp;
  auto is_unchanged = [](reg::RB_BLENDCONTROL blend_control,
                         xenos::ColorRenderTargetFormat format) {
    return draw_util::GetHostFixedFunctionBlendControl(blend_control, format)
               .value == blend_control.value;
  };
  const auto k_8_8_8_8 = xenos::ColorRenderTargetFormat::k_8_8_8_8;
  // Factors that are respected anyway.
  CHECK(is_unchanged(MakeTestBlendControl(BlendFactor::kZero, BlendOp::kAdd,
                                          BlendFactor::kSrcColor),
                     k_8_8_8_8));
  CHECK(is_unchanged(
      MakeTestBlendControl(BlendFactor::kZero, BlendOp::kRevSubtract,
                           BlendFactor::kOne),
      k_8_8_8_8));
  // Factors that change nothing, or applied in the pixel shader.
  CHECK(is_unchanged(
      MakeTestBlendControl(BlendFactor::kOne, BlendOp::kMax, BlendFactor::kOne),
      k_8_8_8_8));
  CHECK(is_unchanged(MakeTestBlendControl(BlendFactor::kSrcAlpha, BlendOp::kMin,
                                          BlendFactor::kOne),
                     k_8_8_8_8));
  // No sum is a safe replacement.
  CHECK(is_unchanged(MakeTestBlendControl(BlendFactor::kSrcAlpha, BlendOp::kMin,
                                          BlendFactor::kOneMinusSrcAlpha),
                     k_8_8_8_8));
  // The other operand may be below zero.
  CHECK(is_unchanged(MakeTestBlendControl(BlendFactor::kZero, BlendOp::kMax,
                                          BlendFactor::kSrcColor),
                     xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT));

  // The color and the alpha are independent.
  reg::RB_BLENDCONTROL mixed = MakeTestBlendControl(
      BlendFactor::kZero, BlendOp::kMax, BlendFactor::kSrcColor);
  mixed.color_srcblend = BlendFactor::kOne;
  mixed.color_destblend = BlendFactor::kOne;
  reg::RB_BLENDCONTROL host =
      draw_util::GetHostFixedFunctionBlendControl(mixed, k_8_8_8_8);
  CHECK(host.color_comb_fcn == BlendOp::kMax);
  CHECK(host.alpha_comb_fcn == BlendOp::kAdd);
}

}  // namespace test
}  // namespace gpu
}  // namespace xe
