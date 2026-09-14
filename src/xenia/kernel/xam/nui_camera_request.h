/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_NUI_CAMERA_REQUEST_H_
#define XENIA_KERNEL_XAM_NUI_CAMERA_REQUEST_H_

#include <cstdint>

#include "xenia/base/byte_order.h"

namespace xe {
namespace kernel {
namespace xam {

// The NUI runtime that is statically linked into Kinect titles talks to the
// depth camera through the xboxkrnl export PsCamDeviceRequest, which takes a
// single pointer to a request block. Only the header below is common to every
// request; what follows it depends on the request code. See docs/nui.md for
// the codes and layouts recovered from Kinect Adventures.
struct NuiCameraRequest {
  // One of the NuiCameraRequestCode values.
  xe::be<uint32_t> code;
  // Code 0 receives the device state here (NuiCameraDeviceState).
  xe::be<uint32_t> arg0;
  xe::be<uint32_t> arg1;
  xe::be<uint32_t> arg2;
  // Opaque to the kernel; the runtime keeps its own descriptor pointer here.
  xe::be<uint32_t> context;
  // Guest routine(request, status, bytes_transferred) that is called when a
  // request that returned X_STATUS_PENDING finishes.
  xe::be<uint32_t> completion;
  // Code 5 only: 4 = depth, 2 = colour (YUV).
  xe::be<uint32_t> image_type;
  // Code 5 only: the physically contiguous buffer the frame lands in.
  xe::be<uint32_t> buffer;
  // Code 5 only: 0x96000 for a 640x480 16-bit depth frame.
  xe::be<uint32_t> length;
};
static_assert(sizeof(NuiCameraRequest) == 36, "Size matters");

// A state query (code 0) is only the code and the state that comes back in
// arg0; the runtime builds it on its stack with nothing after those 8 bytes.
constexpr uint32_t kNuiCameraQueryStateRequestSize = 8;

// Request codes as issued by NUI runtime 2.0.11775; the names describe what
// the title does with each one, not what the kernel calls them.
enum NuiCameraRequestCode : uint32_t {
  kNuiCameraRequestQueryState = 0,
  kNuiCameraRequestStop = 2,
  kNuiCameraRequestQueueBuffer = 5,
  kNuiCameraRequestGetDepthTable = 11,
  kNuiCameraRequestGetVersion = 13,
  kNuiCameraRequestGetDepthParameters = 14,
  kNuiCameraRequestSetTiming = 15,
  kNuiCameraRequestGetRemapTable = 24,
  kNuiCameraRequestGetTiming = 25,
  kNuiCameraRequestConfigure = 27,
  kNuiCameraRequestUnpackFrame = 30,
  kNuiCameraRequestSetMode = 33,
  kNuiCameraRequestSetExposure = 35,
};

// Device states returned by kNuiCameraRequestQueryState in arg0, as the
// runtime interprets them: 1 keeps it polling, 2 starts streaming right away,
// 4 runs the configuration requests first, 3 and 5 count as present but
// unusable, 6 and 7 make it send a stop request.
enum NuiCameraDeviceState : uint32_t {
  kNuiCameraDeviceNotPresent = 1,
  kNuiCameraDeviceReady = 2,
  kNuiCameraDeviceNeedsConfiguration = 4,
};

inline const char* NuiCameraRequestCodeName(uint32_t code) {
  switch (code) {
    case kNuiCameraRequestQueryState:
      return "query state";
    case kNuiCameraRequestStop:
      return "stop";
    case kNuiCameraRequestQueueBuffer:
      return "queue buffer";
    case kNuiCameraRequestGetDepthTable:
      return "get depth table";
    case kNuiCameraRequestGetVersion:
      return "get version";
    case kNuiCameraRequestGetDepthParameters:
      return "get depth parameters";
    case kNuiCameraRequestSetTiming:
      return "set timing";
    case kNuiCameraRequestGetRemapTable:
      return "get remap table";
    case kNuiCameraRequestGetTiming:
      return "get timing";
    case kNuiCameraRequestConfigure:
      return "configure";
    case kNuiCameraRequestUnpackFrame:
      return "unpack frame";
    case kNuiCameraRequestSetMode:
      return "set mode";
    case kNuiCameraRequestSetExposure:
      return "set exposure";
    default:
      return "unknown";
  }
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_NUI_CAMERA_REQUEST_H_
