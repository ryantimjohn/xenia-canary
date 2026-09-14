/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/nui_state.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iterator>

#include "xenia/base/logging.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/nui_camera_request.h"
#include "xenia/kernel/xam/nui_messages.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/nui/nui_flags.h"

namespace xe {
namespace kernel {
namespace xam {

namespace {

// Smallest hex dump a message gets, so that a message whose payload size we do
// not know still shows something useful.
constexpr uint32_t kMinimumDumpBytes = 32;

uint64_t NowUs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

const char* DeviceStatusName(xe::nui::NuiSystem::DeviceStatus status) {
  switch (status) {
    case xe::nui::NuiSystem::DeviceStatus::kNotPresent:
      return "not present";
    case xe::nui::NuiSystem::DeviceStatus::kInitializing:
      return "initializing";
    case xe::nui::NuiSystem::DeviceStatus::kReady:
      return "ready";
    case xe::nui::NuiSystem::DeviceStatus::kError:
      return "error";
    default:
      return "unknown";
  }
}

}  // namespace

NuiState::NuiState(KernelState* kernel_state) : kernel_state_(kernel_state) {
  // Note that the kernel's xconfig does not exist yet at this point, so the
  // constructor must not read any settings.
  auto* system = nui_system();
  if (system) {
    system->SetDeviceStatusCallback(
        [this](xe::nui::NuiSystem::DeviceStatus status) {
          OnDeviceStatusChanged(status);
        });
  }
}

NuiState::~NuiState() {
  // Unregistering waits for any status callback that is already running to
  // come back out, so the backend cannot be inside this object once this
  // returns. See the contract on NuiSystem::SetDeviceStatusCallback.
  auto* system = nui_system();
  if (system) {
    system->SetDeviceStatusCallback(nullptr);
  }
}

xe::nui::NuiSystem* NuiState::nui_system() const {
  auto* emulator = kernel_state_->emulator();
  return emulator ? emulator->nui_system() : nullptr;
}

bool NuiState::IsDevicePresent() const {
  auto* system = nui_system();
  if (!system || !system->IsDevicePresent()) {
    return false;
  }
  if (force_off_.load(std::memory_order_relaxed)) {
    return false;
  }
  // The user can hide an attached sensor from the guest with the dashboard's
  // Kinect switch, which lives in the retail flags. The kernel builds XamState
  // before it builds the xconfig, so there is a window where there is nothing
  // to ask.
  auto* xconfig = kernel_state_->xconfig();
  if (!xconfig) {
    return false;
  }
  const uint32_t retail_flags = xconfig->ReadSetting<uint32_t>(
      X_CONFIG_CATEGORY::XCONFIG_USER_CATEGORY, XCONFIG_USER_RETAIL_FLAGS);
  return (retail_flags & X_RETAIL_FLAGS::KinectDisabled) == 0;
}

void NuiState::FillDeviceStatus(X_NUI_DEVICE_STATUS* out) const {
  std::memset(out, 0, sizeof(*out));
  if (IsDevicePresent()) {
    out->status = 1;
  }
}

X_RESULT NuiState::GetTiltDegrees(int32_t* out_degrees) {
  *out_degrees = 0;
  auto* system = nui_system();
  if (!IsDevicePresent() || !system->GetTiltDegrees(out_degrees)) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  return X_ERROR_SUCCESS;
}

X_RESULT NuiState::SetTiltDegrees(int32_t degrees) {
  auto* system = nui_system();
  if (!IsDevicePresent() || !system->SetTiltDegrees(degrees)) {
    return X_E_DEVICE_NOT_CONNECTED;
  }
  return X_ERROR_SUCCESS;
}

void NuiState::SetForceDeviceOff(bool off) {
  force_off_.store(off, std::memory_order_relaxed);
  XELOGI("NUI: device forced {}", off ? "off" : "on");
}

bool NuiState::hud_enabled() const {
  return hud_initialized_.load(std::memory_order_relaxed) && IsDevicePresent();
}

void NuiState::set_hud_enabled(bool enabled) {
  hud_initialized_.store(enabled, std::memory_order_relaxed);
}

bool NuiState::IsCameraKeepAliveActive() const {
  std::lock_guard<std::mutex> lock(keep_alive_mutex_);
  return keep_alive_.IsActive(NowUs());
}

void NuiState::OnDeviceStatusChanged(xe::nui::NuiSystem::DeviceStatus status) {
  // Runs on the backend's thread, so nothing here may touch state that a guest
  // thread owns.
  const bool ready = status == xe::nui::NuiSystem::DeviceStatus::kReady;
  if (ready) {
    // Set the retail flag before the guest hears about the change, so that a
    // title reading it while handling the notification sees the new value.
    MarkKinectInitialized();
  }
  XELOGI("NUI: device status is now {}, notifying the guest with {}",
         DeviceStatusName(status), ready ? 1 : 0);
  kernel_state_->BroadcastNotification(
      kXNotificationSystemNUIHardwareStatusChanged, ready ? 1 : 0);
}

void NuiState::MarkKinectInitialized() {
  auto* xconfig = kernel_state_->xconfig();
  if (!xconfig) {
    return;
  }
  const uint32_t retail_flags = xconfig->ReadSetting<uint32_t>(
      X_CONFIG_CATEGORY::XCONFIG_USER_CATEGORY, XCONFIG_USER_RETAIL_FLAGS);
  if (retail_flags & X_RETAIL_FLAGS::KinectInitialized) {
    return;
  }
  const xe::be<uint32_t> new_flags =
      retail_flags | X_RETAIL_FLAGS::KinectInitialized;
  xconfig->WriteSetting(X_CONFIG_CATEGORY::XCONFIG_USER_CATEGORY,
                        XCONFIG_USER_RETAIL_FLAGS, &new_flags);
  XELOGI("NUI: marked Kinect as initialized in xconfig");
}

X_HRESULT NuiState::DispatchNuiMessage(uint32_t message, uint32_t buffer_ptr,
                                       uint32_t buffer_length) {
  X_HRESULT result = X_E_FAIL;
  bool known = true;
  switch (message) {
    case 0x0002B001: {
      result = HandleCameraKeepAlive(buffer_ptr, buffer_length);
    } break;
    case 0x0002B003: {
      result = HandleHudInitialize(buffer_ptr, buffer_length);
    } break;
    case 0x0002B004: {
      result = HandleCameraRelease();
    } break;
    case 0x0002B006:
    case 0x0002B00C: {
      result = HandleTiltStatusReport(message, buffer_ptr, buffer_length);
    } break;
    case 0x0002A005:
    case 0x0002A006: {
      result = HandleIdentityIoRequest(message, buffer_length);
    } break;
    case 0x0002C009: {
      result = HandleIdentityRegisterCallback(buffer_ptr, buffer_length);
    } break;
    case 0x0002C00C: {
      result = HandleIdentityRegisterFeature(buffer_ptr, buffer_length);
    } break;
    default: {
      // Everything else, 0x2B002 and the rest of the 0x2Cxxx identity range
      // included, is still a mystery; fail it the way an unhandled XAM message
      // would and log the payload so that it can be worked out later.
      known = false;
    } break;
  }
  LogMessage(message, buffer_ptr, buffer_length, result, known);
  return result;
}

X_HRESULT NuiState::HandleCameraKeepAlive(uint32_t buffer_ptr,
                                          uint32_t buffer_length) {
  uint32_t timeout_ms = 0;
  if (NuiMessageBufferFits(buffer_length, sizeof(NuiMsg2B001)) &&
      IsGuestRangeReadable(buffer_ptr, sizeof(NuiMsg2B001))) {
    const auto* args =
        kernel_state_->memory()->TranslateVirtual<const NuiMsg2B001*>(
            buffer_ptr);
    timeout_ms = args->timeout_ms;
  }

  {
    std::lock_guard<std::mutex> lock(keep_alive_mutex_);
    keep_alive_.Request(timeout_ms, NowUs());
  }

  if (cvars::nui_log_messages) {
    XELOGI("NUI: camera keep-alive requested for {} ms", timeout_ms);
  }

  return IsDevicePresent() ? X_E_SUCCESS : X_E_DEVICE_NOT_CONNECTED;
}

X_HRESULT NuiState::HandleHudInitialize(uint32_t buffer_ptr,
                                        uint32_t buffer_length) {
  if (NuiMessageBufferFits(buffer_length, sizeof(NuiMsg2B003)) &&
      IsGuestRangeReadable(buffer_ptr, sizeof(NuiMsg2B003))) {
    const auto* args =
        kernel_state_->memory()->TranslateVirtual<const NuiMsg2B003*>(
            buffer_ptr);
    st_version_major_.store(args->version_major, std::memory_order_relaxed);
    st_version_build_.store(args->version_build, std::memory_order_relaxed);
    hud_init_flags_.store(args->flags, std::memory_order_relaxed);
    set_hud_enabled(true);

    if (cvars::nui_log_messages) {
      XELOGI("NUI: HUD initialized with version {}.{}, flags {:08X}",
             args->version_major.get(), args->version_build.get(),
             args->flags.get());
    }
  }
  return X_E_SUCCESS;
}

X_HRESULT NuiState::HandleCameraRelease() {
  {
    std::lock_guard<std::mutex> lock(keep_alive_mutex_);
    keep_alive_.Release();
  }
  if (cvars::nui_log_messages) {
    XELOGI("NUI: camera keep-alive released");
  }
  return X_E_SUCCESS;
}

X_HRESULT NuiState::HandleTiltStatusReport(uint32_t message,
                                           uint32_t buffer_ptr,
                                           uint32_t buffer_length) {
  uint32_t value = 0;
  if (NuiMessageBufferFits(buffer_length, sizeof(uint32_t)) &&
      IsGuestRangeReadable(buffer_ptr, sizeof(uint32_t))) {
    value = xe::load_and_swap<uint32_t>(
        kernel_state_->memory()->TranslateVirtual(buffer_ptr));
  }
  if (cvars::nui_log_messages) {
    XELOGI("NUI: camera tilt status report {:08X} = {:08X}", message, value);
  }
  return X_E_SUCCESS;
}

X_HRESULT NuiState::HandleIdentityIoRequest(uint32_t message,
                                            uint32_t buffer_length) {
  // The identity subsystem starts these two requests while it sets itself up
  // and carries on whatever they answer; what xam does with the buffer is not
  // known, so nothing is read out of it beyond the log's hex dump.
  if (!NuiMessageBufferFits(buffer_length, sizeof(NuiMsgIdentityIoRequest))) {
    return X_E_INVALIDARG;
  }
  if (cvars::nui_log_messages) {
    XELOGI("NUI: identity I/O request {:08X}", message);
  }
  return X_E_SUCCESS;
}

X_HRESULT NuiState::HandleIdentityRegisterCallback(uint32_t buffer_ptr,
                                                   uint32_t buffer_length) {
  // This is the last step of the runtime's identity initialization and its
  // result is that initialization's result, which in turn decides whether
  // NuiInitialize succeeds. The callback itself has no sender yet.
  uint32_t callback = 0;
  if (NuiMessageBufferFits(buffer_length, sizeof(NuiMsg2C009)) &&
      IsGuestRangeReadable(buffer_ptr, sizeof(NuiMsg2C009))) {
    const auto* args =
        kernel_state_->memory()->TranslateVirtual<const NuiMsg2C009*>(
            buffer_ptr);
    callback = args->callback;
  }
  identity_callback_.store(callback, std::memory_order_relaxed);
  if (cvars::nui_log_messages) {
    XELOGI("NUI: identity callback registered at {:08X}", callback);
  }
  return X_E_SUCCESS;
}

X_HRESULT NuiState::HandleIdentityRegisterFeature(uint32_t buffer_ptr,
                                                  uint32_t buffer_length) {
  // A feature registration names one of the classifiers the identity database
  // holds. Nothing is kept: the tracker runs inside the title, so xam only has
  // to accept the registration.
  if (!NuiMessageBufferFits(buffer_length, sizeof(NuiMsg2C00C)) ||
      !IsGuestRangeReadable(buffer_ptr, sizeof(NuiMsg2C00C))) {
    return X_E_INVALIDARG;
  }
  if (cvars::nui_log_messages) {
    const auto* args =
        kernel_state_->memory()->TranslateVirtual<const NuiMsg2C00C*>(
            buffer_ptr);
    XELOGI("NUI: identity feature '{}' registered with flags {:08X}",
           ReadGuestString(args->name_ptr, args->name_length),
           args->flags.get());
  }
  return X_E_SUCCESS;
}

X_STATUS NuiState::HandleCameraRequest(uint32_t request_ptr) {
  // The code comes first, and how much of the block exists depends on it.
  auto* memory = kernel_state_->memory();
  if (!IsGuestRangeReadable(request_ptr, sizeof(uint32_t))) {
    XELOGW("NUI: camera request at {:08X} is not readable", request_ptr);
    return X_STATUS_INVALID_PARAMETER;
  }
  const uint32_t code =
      xe::load_and_swap<uint32_t>(memory->TranslateVirtual(request_ptr));
  const uint32_t request_size = code == kNuiCameraRequestQueryState
                                    ? kNuiCameraQueryStateRequestSize
                                    : sizeof(NuiCameraRequest);

  X_STATUS result = X_STATUS_DEVICE_NOT_CONNECTED;
  bool log = cvars::nui_log_messages;
  switch (code) {
    case kNuiCameraRequestQueryState: {
      // The answer goes back into the block, so it has to be writable.
      if (!IsGuestRangeWritable(request_ptr, request_size)) {
        XELOGW("NUI: camera state request at {:08X} is not writable",
               request_ptr);
        return X_STATUS_INVALID_PARAMETER;
      }
      // There is no frame feed yet, so the camera is reported absent even when
      // a sensor is attached. The runtime polls this every 30 ms until the
      // state changes, so the answer is only logged when it changes.
      const uint32_t state = kNuiCameraDeviceNotPresent;
      xe::store_and_swap<uint32_t>(
          memory->TranslateVirtual(request_ptr +
                                   offsetof(NuiCameraRequest, arg0)),
          state);
      result = X_STATUS_SUCCESS;
      log = log && last_logged_camera_state_.exchange(
                       state, std::memory_order_relaxed) != state;
    } break;
    default: {
      // Anything else assumes the camera is there; the runtime only gets this
      // far without one through paths that do not check the state first.
    } break;
  }
  if (log) {
    XELOGI("NUI: camera request {} ({}) at {:08X} = {:08X} [{}]", code,
           NuiCameraRequestCodeName(code), request_ptr, result,
           DumpGuestBytes(request_ptr, request_size));
  }
  return result;
}

bool NuiState::IsGuestRangeReadable(uint32_t address, uint32_t length) const {
  if (!address || !length) {
    return false;
  }
  auto* heap = kernel_state_->memory()->LookupHeap(address);
  if (!heap) {
    return false;
  }
  return heap->QueryRangeAccess(address, address + length - 1) !=
         xe::memory::PageAccess::kNoAccess;
}

bool NuiState::IsGuestRangeWritable(uint32_t address, uint32_t length) const {
  if (!address || !length) {
    return false;
  }
  auto* heap = kernel_state_->memory()->LookupHeap(address);
  if (!heap) {
    return false;
  }
  const auto access = heap->QueryRangeAccess(address, address + length - 1);
  return access == xe::memory::PageAccess::kReadWrite ||
         access == xe::memory::PageAccess::kExecuteReadWrite;
}

std::string NuiState::ReadGuestString(uint32_t address, uint32_t length) const {
  // The names a title registers are short; a longer one means the pointer or
  // the length is not what it looks like, so only a sane prefix is read.
  constexpr uint32_t kMaximumStringLength = 256;
  length = std::min(length, kMaximumStringLength);
  if (!IsGuestRangeReadable(address, length)) {
    return "";
  }
  const auto* chars =
      kernel_state_->memory()->TranslateVirtual<const char*>(address);
  // The lengths a title passes count the terminator, so stop at it.
  const auto* end = static_cast<const char*>(std::memchr(chars, '\0', length));
  return std::string(chars, end ? end - chars : length);
}

std::string NuiState::DumpMessageBuffer(uint32_t buffer_ptr,
                                        uint32_t buffer_length) const {
  // The dump is at least kMinimumDumpBytes long, because a pointer-style
  // message arrives with a length of zero.
  return DumpGuestBytes(buffer_ptr, std::max(buffer_length, kMinimumDumpBytes));
}

std::string NuiState::DumpGuestBytes(uint32_t address, uint32_t length) const {
  if (!address) {
    return "<null>";
  }
  auto* heap = kernel_state_->memory()->LookupHeap(address);
  if (!heap) {
    return "<unmapped>";
  }

  // The dump stops at the end of the heap and at the end of the page the
  // buffer starts on, which keeps a long buffer from needing several pages to
  // all be readable at once.
  const uint64_t heap_end =
      static_cast<uint64_t>(heap->heap_base()) + heap->heap_size();
  const uint64_t page_end =
      (static_cast<uint64_t>(address) / heap->page_size() + 1) *
      heap->page_size();
  const uint64_t limit = std::min(heap_end, page_end);
  const uint64_t available = limit > address ? limit - address : 0;
  length = static_cast<uint32_t>(std::min<uint64_t>(length, available));
  if (!length) {
    return "<empty>";
  }
  if (!IsGuestRangeReadable(address, length)) {
    return "<unreadable>";
  }

  const auto* bytes =
      kernel_state_->memory()->TranslateVirtual<const uint8_t*>(address);
  std::string dump;
  dump.reserve(length * 3);
  for (uint32_t i = 0; i < length; i++) {
    if (i) {
      dump.push_back(' ');
    }
    fmt::format_to(std::back_inserter(dump), "{:02X}", bytes[i]);
  }
  return dump;
}

void NuiState::LogMessage(uint32_t message, uint32_t buffer_ptr,
                          uint32_t buffer_length, X_HRESULT result,
                          bool known) const {
  if (known && !cvars::nui_log_messages) {
    return;
  }
  const std::string dump = DumpMessageBuffer(buffer_ptr, buffer_length);
  if (known) {
    XELOGI("NUI: message {:08X}(buffer {:08X}, length {}) = {:08X} [{}]",
           message, buffer_ptr, buffer_length, result, dump);
  } else {
    XELOGW(
        "NUI: unhandled message {:08X}(buffer {:08X}, length {}) = {:08X} [{}]",
        message, buffer_ptr, buffer_length, result, dump);
  }
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
