/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/debugging.h"
#include "xenia/base/logging.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_private.h"
#include "xenia/kernel/xthread.h"
#include "xenia/ui/imgui_crash_dialog.h"

namespace xe {
namespace kernel {
namespace xboxkrnl {

void DbgBreakPoint_entry() { xe::debugging::Break(); }
DECLARE_XBOXKRNL_EXPORT2(DbgBreakPoint, kDebug, kStub, kImportant);

static const char* GetBugCheckDescription(uint32_t code) {
  switch (code) {
    case 0x0000001E:
      return "Kernel exception not handled";
    case 0x00000032:
      return "Initialization failed";
    case 0x00000035:
      return "No more IRP stack locations";
    case 0x00000044:
      return "IRP completed more than once";
    case 0x000000F2:
      return "Stack buffer overrun or fatal trap";
    case 0x000000F4:
      return "Heap check failed";
    case 0x000000F6:
      return "Devkit-only function called";
    default:
      return nullptr;
  }
}

void KeBugCheckEx_entry(dword_t code, dword_t param1, dword_t param2,
                        dword_t param3, dword_t param4) {
  const char* description = GetBugCheckDescription(code);

  auto msg =
      fmt::format("*** STOP: 0x{:08X} (0x{:08X}, 0x{:08X}, 0x{:08X}, 0x{:08X})",
                  static_cast<uint32_t>(code), static_cast<uint32_t>(param1),
                  static_cast<uint32_t>(param2), static_cast<uint32_t>(param3),
                  static_cast<uint32_t>(param4));

  if (description) {
    msg = fmt::format("{} - {}", msg, description);
  }

  XELOGE("{}", msg);
  FlushLog();

  if (xe::debugging::IsDebuggerAttached()) {
    xe::debugging::Break();
  }

  // Show crash dialog and suspend the guest thread instead of killing the
  // host process.
  auto current_thread = kernel::XThread::GetCurrentThread();

  xe::ui::CrashReport report;
  report.heading = "The game's kernel has crashed";
  report.description =
      "The game stopped itself with a bug check and the thread that raised "
      "it has been suspended. Attach the log when reporting this crash.";

  std::string stop_code = fmt::format("0x{:08X}", static_cast<uint32_t>(code));

  if (description) {
    stop_code = fmt::format("{} ({})", stop_code, description);
  }

  report.details.emplace_back("Stop code", stop_code);
  report.details.emplace_back(
      "Parameters",
      fmt::format("0x{:08X}, 0x{:08X}, 0x{:08X}, 0x{:08X}",
                  static_cast<uint32_t>(param1), static_cast<uint32_t>(param2),
                  static_cast<uint32_t>(param3),
                  static_cast<uint32_t>(param4)));

  if (current_thread) {
    report.details.emplace_back(
        "Thread",
        fmt::format("0x{:08X} (host 0x{:08X})", current_thread->thread_id(),
                    current_thread->thread()->system_id()));

    // Return address of the KeBugCheck call.
    const uint32_t caller =
        static_cast<uint32_t>(current_thread->thread_state()->context()->lr);
    report.details.emplace_back("Caller", fmt::format("0x{:08X}", caller));
  }

  kernel_state()->emulator()->ShowCrashDialog(std::move(report));

  if (current_thread) {
    current_thread->Suspend(nullptr);
  }
}
DECLARE_XBOXKRNL_EXPORT2(KeBugCheckEx, kDebug, kStub, kImportant);

void KeBugCheck_entry(dword_t code) { KeBugCheckEx_entry(code, 0, 0, 0, 0); }
DECLARE_XBOXKRNL_EXPORT2(KeBugCheck, kDebug, kImplemented, kImportant);

// Etx is the kernel's event tracing: a producer registers a provider id and a
// description of its events, and logs only what a consumer has enabled in the
// registration block it hands over. Xenia has no consumers, so nothing is
// ever enabled. The Kinect NUI runtime registers from NuiInitializeInternal
// (0x82d26510, the call at 0x82d26630) with a 16-byte provider id, its
// description, 3, 0 and 64 - the size of the block it passes last, which it
// has just zeroed - and ignores the result. Its logging helper (0x82d27410)
// tests the enabled mask at +8 of that block before every EtxProducerLog, so
// leaving the block alone registers the producer with nothing enabled - the
// state of a producer nobody listens to - and the answer is success.
dword_result_t EtxProducerRegister_entry(lpvoid_t provider_id_ptr,
                                         lpvoid_t description_ptr, dword_t unk3,
                                         dword_t unk4,
                                         dword_t registration_length,
                                         lpvoid_t registration_ptr) {
  XELOGD("EtxProducerRegister({:08X}, {:08X}, {}, {}, {}, {:08X})",
         provider_id_ptr.guest_address(), description_ptr.guest_address(),
         unk3.value(), unk4.value(), registration_length.value(),
         registration_ptr.guest_address());
  return X_STATUS_SUCCESS;
}
DECLARE_XBOXKRNL_EXPORT1(EtxProducerRegister, kDebug, kStub);

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

DECLARE_XBOXKRNL_EMPTY_REGISTER_EXPORTS(Debug);
