/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_NUI_KINECT_KINECT_API_H_
#define XENIA_NUI_KINECT_KINECT_API_H_

#include <cstdint>

#include "xenia/base/platform_win.h"

namespace xe {
namespace nui {
namespace kinect {
namespace api {

// Our own declarations of the flat C entry points that the Kinect for Windows
// runtime exports from Kinect10.dll, written from the public description of
// that API. No part of the Kinect SDK is needed to build or to link; the DLL
// is loaded at runtime and every entry point below is resolved by name.

// Subsystems that NuiInitialize should bring up. We only ever want depth.
inline constexpr DWORD kInitializeUsesDepth = 0x00000020;

// Image types accepted by NuiImageStreamOpen.
inline constexpr int kImageTypeDepthAndPlayerIndex = 0;
inline constexpr int kImageTypeColor = 1;
inline constexpr int kImageTypeColorYuv = 2;
inline constexpr int kImageTypeColorRawYuv = 3;
inline constexpr int kImageTypeDepth = 4;

// Image resolutions accepted by NuiImageStreamOpen.
inline constexpr int kResolutionInvalid = -1;
inline constexpr int kResolution80x60 = 0;
inline constexpr int kResolution320x240 = 1;
inline constexpr int kResolution640x480 = 2;
inline constexpr int kResolution1280x960 = 3;

// How far the tilt motor can move the sensor head, in degrees.
inline constexpr int32_t kElevationMinimumDegrees = -27;
inline constexpr int32_t kElevationMaximumDegrees = 27;

// Number of frames the runtime may buffer for us before it drops one.
inline constexpr DWORD kDepthFrameLimit = 2;

// A depth pixel is (distance in millimetres << 3) | player index, so the
// distance needs shifting out of the low bits.
inline constexpr int kDepthPixelDistanceShift = 3;
// A shifted value this large is the sensor saying "too far away" or "no idea",
// not a distance it actually measured.
inline constexpr uint16_t kDepthDistanceUnknown = 0x0FFF;

// NuiImageStreamGetNextFrame's way of saying that no frame is waiting yet.
// The runtime signals the frame event as soon as the stream is open, so this
// is the normal answer to the first read and is not an error.
inline constexpr HRESULT kErrorFrameNoData = static_cast<HRESULT>(0x83010001L);

// Where NuiImageStreamGetNextFrame's pixels live once a texture is locked.
struct LockedRect {
  INT pitch;
  INT size;
  void* bits;
};

// The part of the sensor's field of view that a frame covers.
struct ImageViewArea {
  int digital_zoom;
  LONG center_x;
  LONG center_y;
};

// The texture that carries an image frame's pixels. The order of the methods
// below is the ABI the runtime was compiled against, so it must not change.
struct IFrameTexture : public IUnknown {
  virtual int STDMETHODCALLTYPE BufferLen() = 0;
  virtual int STDMETHODCALLTYPE Pitch() = 0;
  virtual HRESULT STDMETHODCALLTYPE LockRect(UINT level, LockedRect* rect,
                                             RECT* subrect, DWORD flags) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, void* desc) = 0;
  virtual HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) = 0;
};

// One frame handed out by NuiImageStreamGetNextFrame. It stays owned by the
// runtime until NuiImageStreamReleaseFrame is called with it.
struct ImageFrame {
  LARGE_INTEGER timestamp;
  DWORD frame_number;
  int image_type;
  int resolution;
  IFrameTexture* texture;
  DWORD frame_flags;
  ImageViewArea view_area;
};

using PFNNuiInitialize = HRESULT(WINAPI*)(DWORD flags);
using PFNNuiShutdown = void(WINAPI*)();
using PFNNuiGetSensorCount = HRESULT(WINAPI*)(int* count);
using PFNNuiImageStreamOpen = HRESULT(WINAPI*)(int image_type, int resolution,
                                               DWORD image_frame_flags,
                                               DWORD frame_limit,
                                               HANDLE next_frame_event,
                                               HANDLE* stream_handle);
using PFNNuiImageStreamGetNextFrame = HRESULT(WINAPI*)(
    HANDLE stream, DWORD milliseconds_to_wait, const ImageFrame** frame);
using PFNNuiImageStreamReleaseFrame = HRESULT(WINAPI*)(HANDLE stream,
                                                       const ImageFrame* frame);
using PFNNuiCameraElevationGetAngle = HRESULT(WINAPI*)(LONG* degrees);
using PFNNuiCameraElevationSetAngle = HRESULT(WINAPI*)(LONG degrees);

// Every entry point the backend needs, as resolved from a loaded Kinect10.dll.
struct Exports {
  PFNNuiInitialize NuiInitialize = nullptr;
  PFNNuiShutdown NuiShutdown = nullptr;
  PFNNuiGetSensorCount NuiGetSensorCount = nullptr;
  PFNNuiImageStreamOpen NuiImageStreamOpen = nullptr;
  PFNNuiImageStreamGetNextFrame NuiImageStreamGetNextFrame = nullptr;
  PFNNuiImageStreamReleaseFrame NuiImageStreamReleaseFrame = nullptr;
  PFNNuiCameraElevationGetAngle NuiCameraElevationGetAngle = nullptr;
  PFNNuiCameraElevationSetAngle NuiCameraElevationSetAngle = nullptr;
};

}  // namespace api
}  // namespace kinect
}  // namespace nui
}  // namespace xe

#endif  // XENIA_NUI_KINECT_KINECT_API_H_
