/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_NUI_DEPTH_CONVERT_H_
#define XENIA_NUI_NUI_DEPTH_CONVERT_H_

#include <cstddef>
#include <cstdint>
#include <vector>

#include "xenia/nui/depth_frame.h"

namespace xe {
namespace nui {

// Raw 11-bit PrimeSense shift value meaning "no measurement".
constexpr uint16_t kShiftNoReading = 0x7FF;
// Depths beyond this are treated as no reading.
constexpr uint16_t kMmMax = 10000;

// Millimetre depth formats a guest title may ask the NUI subsystem to
// produce.
enum class GuestDepthFormat : uint32_t {
  // 16-bit words holding raw PrimeSense 11-bit shift values; kShiftNoReading
  // when unknown.
  kShift11,
  // depth_mm << 3 (Kinect for Windows packing); 0 when unknown; mm > 8191
  // maps to 0.
  kMmShift3,
  // depth_mm as-is; 0 when unknown.
  kMm,
  // Raw value of the depth camera: an index into the raw-to-millimetre table
  // the kernel answers code 24 with (LutDepthTableEntry); kLutIndexNoReading
  // when unknown. This is what a Kinect title's depth ring holds.
  kLutIndex,
};

// Where a depth pixel lands in the colour camera's image: the parameters the
// kernel answers a code-14 camera request with. The NUI runtime turns them into
// an 8192-entry table, indexed by depth in millimetres, of how far a depth
// sample moves sideways in a 640-wide image, in sixteenths of a pixel:
//   k = 1 / ((sensor_width / 640) * mm_per_cm * reference_pixel_size)
//                                       (sensor_width / 640 divides integers)
//   table[mm] = (int16_t) trunc(16 * (camera_distance * k * mm_per_cm *
//       (1 - reference_distance * mm_per_cm / mm) + pixel_offset))
// Its shaders read the table as g_SensorDepthToRegistrationXShift and add a
// sixteenth of an entry to the sample's column. It is the parallax between two
// cameras side by side, the expression libfreenect evaluates for the same
// factory calibration. See docs/nui.md "Calibration source".
struct RegistrationParameters {
  // Size of a pixel on the reference plane, in millimetres.
  double reference_pixel_size;
  // Distance to the reference plane, in centimetres.
  double reference_distance;
  // Constant added to the shift, in pixels.
  double pixel_offset;
  // Distance between the depth and the colour camera, in centimetres.
  double camera_distance;
  // Columns of the depth sensor. Must be a multiple of 640 and not zero.
  uint16_t sensor_width;
  // Millimetres in the unit of the two distances. Must not be zero.
  uint16_t mm_per_cm;
};

// The entries count sixteenths of a pixel.
constexpr double kRegistrationShiftPerPixel = 16.0;

// A sensor whose two cameras sit in the same place, so that nothing moves. The
// guest gets no real colour image, which leaves the depth camera's view as the
// only geometry its pictures can agree on: a title that asks for depth in
// colour space, as 373307D9 does for the outline of each player, has to find
// the player where the skeleton is. A Kinect's own cameras are about 2.4 cm
// apart, which moves a player at 2.5 m by 6 pixels; once the sensor's colour
// image is delivered, its calibration belongs here. The reference plane is a
// Kinect's, and only matters when the cameras are apart.
constexpr RegistrationParameters kRegistrationParameters = {
    /*reference_pixel_size=*/0.1042,
    /*reference_distance=*/120.0,
    /*pixel_offset=*/0.0,
    /*camera_distance=*/0.0,
    /*sensor_width=*/1280,
    /*mm_per_cm=*/10,
};

// The entry the NUI runtime computes for a depth, in sixteenths of a pixel.
// Reproduces its arithmetic: doubles throughout, a fused multiply-add,
// truncation towards zero, and only the low 16 bits kept.
int16_t RegistrationShiftFromDepthMm(
    uint16_t mm,
    const RegistrationParameters& parameters = kRegistrationParameters);

// Switch (inferred, not observed): how the raw value sits in a 16-bit ring
// slot. The runtime indexes its lookup table with the value itself, so 0
// (low-aligned) is the reading the disassembly supports; 3 would move it up
// by three bits, in the way the console's depth images carry a player index
// in their low bits, and the encoding below follows along by using only
// multiples of 8.
constexpr uint32_t kLutIndexSlotShift = 0;

// A raw value of 0 means "no reading", and the encoding leaves everything from
// kLutIndexLimit up unused.
constexpr uint16_t kLutIndexNoReading = 0;
constexpr uint32_t kLutIndexLimit = 4000;

// The depths the encoding is laid out for. 400 mm is about as close as a
// Kinect reads, and 4000 mm is the far end of a title's play space.
constexpr uint16_t kLutDepthMinMm = 400;
constexpr uint16_t kLutDepthMaxMm = 4000;

// The spacing of the raw values, and the two ends of the range they use.
constexpr uint32_t kLutIndexStep = 1u << kLutIndexSlotShift;
constexpr uint32_t kLutIndexMax =
    ((kLutIndexLimit - 1) / kLutIndexStep) * kLutIndexStep;
// The raw value that encodes kLutDepthMaxMm. The curve is a hyperbola, so
// its steps grow towards the low end of the range; putting the far end of
// the depth window halfway up the range is what makes the widest of those
// steps as narrow as it can be (3.6 mm at 4000 mm, 0.9 mm at 400 mm).
constexpr uint32_t kLutIndexAtMaxDepth =
    ((kLutIndexLimit / 2) / kLutIndexStep) * kLutIndexStep;

// The curve that lays out: depth_mm(i) = kLutDepthOffsetMm +
// kLutDepthScaleMm / i, solved so that the two ends of the depth window land
// on the two ends of the value range.
constexpr double kLutDepthScaleMm =
    (kLutDepthMaxMm - kLutDepthMinMm) /
    (1.0 / kLutIndexAtMaxDepth - 1.0 / kLutIndexMax);
constexpr double kLutDepthOffsetMm =
    kLutDepthMaxMm - kLutDepthScaleMm / kLutIndexAtMaxDepth;

// The depth in millimetres that a raw value stands for, on the curve above. 0
// for the raw values that mean "no reading".
uint16_t LutDepthMmFromIndex(uint32_t index);

// The raw value that encodes a depth, inverting LutDepthMmFromIndex.
// kLutIndexNoReading for 0 and for depths beyond kLutDepthMaxMm; depths
// nearer than kLutDepthMinMm are clamped to the nearest value the table has.
uint16_t LutIndexFromDepthMm(uint16_t mm);

// The entry the kernel answers a code-24 camera request with for a raw ring
// value: the depth in millimetres that value encodes. The title's skeletal
// tracker reads this table with an unsigned halfword load and uses the entry
// as its metric depth, with no scaling of any kind, so the table is the
// sensor's raw-value-to-millimetre conversion - the one a real camera's
// firmware supplies. See docs/nui.md "Calibration source". 0 means "no
// reading", the same convention as DepthFrame, and is what index 0 and every
// index outside the window the encoding lays out (kLutIndexAtMaxDepth to
// kLutIndexMax) get.
uint16_t LutDepthTableEntry(uint32_t index);

// Converts a raw PrimeSense shift value to an approximate depth in
// millimetres, using the standard relation
// depth_m = 1 / (shift * -0.0030711016 + 3.3309495161). Returns 0 for
// kShiftNoReading, for shift >= 1084 where the denominator is no longer
// positive, and for results greater than kMmMax.
uint16_t ShiftToMmApprox(uint16_t shift);

// Converts an approximate depth in millimetres to the raw PrimeSense shift
// value that would have produced it, inverting ShiftToMmApprox. Returns
// kShiftNoReading for mm == 0 or mm > kMmMax; otherwise the rounded inverse,
// clamped to [0, 0x7FE].
uint16_t MmToShiftApprox(uint16_t mm);

// Inverts a guest-provided shift->mm table (index = shift, value = mm, 0 =
// unknown) into an mm->shift table of kMmMax + 1 entries: for each mm, the
// shift whose mm is nearest. mm values not covered by the table map to
// kShiftNoReading.
void BuildMmToShiftTable(const uint16_t* shift_to_mm, size_t shift_count,
                         std::vector<uint16_t>* mm_to_shift);

// Converts frame.width * frame.height pixels of frame.depth_mm into out,
// according to format. mm_to_shift may be null, in which case
// MmToShiftApprox is used to convert each sample for kShift11.
//
// With mirror_columns set every row is written in reverse: out receives the
// conversion of the pixel at (row, column) at (row, width - 1 - column), for
// every format. A frame keeps the orientation its backend gave it (see
// DepthFrame), and this is how the guest gets the other one. It defaults to
// off, so that a caller that has no reason to flip the image gets it as it is.
void ConvertDepthFrame(const DepthFrame& frame, GuestDepthFormat format,
                       const std::vector<uint16_t>* mm_to_shift, uint16_t* out,
                       bool mirror_columns = false);

}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_NUI_DEPTH_CONVERT_H_
