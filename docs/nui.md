# NUI (Kinect) protocol notes

How Xbox 360 Kinect titles talk to the system, as recovered from Kinect
Adventures (title 4D5308ED, NUI runtime 2.0.11775.7 / ST 2.0.11775.5) while
adding Kinect support to xenia. Everything here was read out of the title's
decrypted `default.xex` (load address 0x82000000; the addresses below are code
addresses in that image) or observed in xenia's kernel log; nothing comes from
SDK headers. Where a statement is an inference it says so.

## Overview

A Kinect title never touches USB itself. It statically links Microsoft's NUI
runtime (`NuiApi`), which uses three channels:

1. **xam exports and app-0xFE messages** (`XamNui*`, `XMsgInProcessCall` /
   `XMsgSystemProcessCall` with message ids `0x0002Bxxx` and `0x0002Cxxx`) for
   device status, the camera keep-alive, tilt, the Kinect guide/HUD and
   identity. These are handled by `xe::kernel::xam::NuiState`
   (`src/xenia/kernel/xam/nui_state.cc`) and `xam_nui.cc`.
2. **`XamContentOpenFile`** to mount two STFS packages shipped in the disc root
   (`Database.xmplr`, `NuiIdentity.bin.be`) so that the skeletal tracker (ST)
   can read its exemplar database. Handled in `xam_content.cc`.
3. **The xboxkrnl export `PsCamDeviceRequest`** (ordinal 0x30D), the depth and
   colour camera transport. Every camera operation is one call with a pointer
   to a request block whose first dword is the request code. Handled by
   `xe::kernel::xam::NuiCamera` (`src/xenia/kernel/xboxkrnl/xboxkrnl_nui.cc`
   forwards to it through `NuiState::HandleCameraRequest`).

Body-part classification and skeleton fitting run inside the title (Xenos
shaders such as `ShadePixelExemplarClassify*`, see the strings at
0x82040000–0x82049000), so xenia only has to deliver raw depth frames and the
calibration data that turns them into millimetres; it never has to track
skeletons itself.

The host side of the sensor is `xe::nui::NuiSystem` (`src/xenia/nui/`), which
publishes 640x480 16-bit millimetre frames from a Kinect for Windows sensor.
`xe::kernel::xam::NuiCamera` (`src/xenia/kernel/xam/nui_camera.cc`) answers the
camera requests and feeds those frames into the title's rings, converting each
millimetre reading into an index of the lookup table the runtime builds from
the calibration answer (`xe::nui::kLutCalibration`).

Two further pieces of the console that the runtime relies on -- the xboxkrnl
LZX decompression exports (`LDI*`), which the ST loader uses to inflate its
database, and success answers to the identity messages -- are implemented, so
`NuiInitialize` now succeeds (see "Where the title stands today").

## Title startup sequence

The game's Kinect manager constructor (0x82a55b70) is the only place NUI is
brought up:

```
0x82a55be4: NuiInitialize(0x849, 5)                 ; 0x82d26c58
0x82a55bf4: XMsgSystemProcessCall(0xFE, 0x2B001, &120000, 4)   ; camera keep-alive
0x82a55c3c: g_KinectManager+20 = SUCCEEDED(hr) ? -1 : 0
```

**The title's whole notion of "Kinect available" is `SUCCEEDED(NuiInitialize)`.**
The keep-alive result is not even stored. `NuiInitialize` (0x82d26c58):

1. `XamContentOpenFile(0xFF, "stexemplar", "update:\Database.xmplr", 0x43, 0, 0, 0)`,
   falling back to `"game:\Database.xmplr"`; both failing returns
   `0x8301000D` (`E_NUI_DATABASE_NOT_FOUND`). Before the mount was implemented
   this is exactly where every run stopped: the title then sits on "Is anybody
   there?" forever, with no further NUI traffic apart from the keep-alive.
2. The same for `"nuiidentity"` and `NuiIdentity.bin.be`.
3. `NuiInitializeInternal(flags, maxPlayers, "nuiidentity:\", "stexemplar:\", 0)`
   (0x82d26510), which in order:
   - validates `flags` (`flags & 0x33FFE704` must be 0; 0x849 = the flags this
     title uses; bit 0x40 selects 640x480 colour, bit 0x2/0x40 enable colour
     at all, bits 0x1/0x8 mean depth/player index and skeleton, 0x80000000 is
     audio) and `maxPlayers` (must be < 6, -1 means 5);
   - `EtxProducerRegister` (unimplemented in xenia; result ignored);
   - `XamXStudioRequest(1, ...)` (X_E_FAIL in xenia, which is fine: success
     would route camera requests through XStudio playback instead);
   - `NtCreateEvent` for the worker's idle wait;
   - **camera open** (0x82d254f8): allocates the frame rings and request
     descriptors, see "Frame transport";
   - `ExCreateThread` of the camera worker (0x82d25e60), suspended, base
     priority 17, affinity 2;
   - loads the ST database `stexemplar:\database.gmsodf` (0x82d49a90 →
     0x82d65600): allocates a physical buffer for the decompressed data (the
     file's size, at least 35,579,018 bytes) and inflates the file block by
     block with the xboxkrnl LZX API (see "Block decompression"), 691 blocks
     and 22,614,016 bytes for this title;
   - allocates three 8192-entry 16-bit lookup textures (`g+8648`,
     `g+8704`, `g+8760`; `g` = the runtime's state block at 0x83896510);
   - sends **message 0x2B003** `{u64 5, u64 11775, u32 flags, u32 0}` (this
     and the two steps above are skipped when the database load fails);
   - identity init (0x82d35860, run when the title uses ST): reads
     `nuiidentity:\NuiIdentityDbVersion.txt`, registers about twenty identity
     features with **message 0x2C00C**, loads `NuiIdentityNN.bin.be` and
     `NuiIdentityPCA.bin.be`, calls `XamNuiIdentityGetSessionId`,
     `XamGetCurrentTitleId`, `XMsgStartIORequest(0xFE, 0x2A005 / 0x2A006, 0,
     buf, 0x18)`, starts an identity thread (0x82d35480) and finally sends
     **message 0x2C009** with its callback; the result of 0x2C009 is the
     result of the identity init (0x82d35948);
   - tilt init: `XamNuiCameraTiltSetCallback(0x82d2d150)`;
   - a first device probe (`PsCamDeviceRequest` code 0), sets
     `g_NuiInitialized`, resumes the worker, `XamXStudioRequest(769, {flags,
     maxPlayers})`.
   On failure it resumes the worker, sends `XamXStudioRequest(770, 0)` and
   **message 0x2B004** (no buffer), and tears down.
4. `XamContentClose("stexemplar")` and `XamContentClose("nuiidentity")`: the
   packages only need to be mounted for the duration of the call.

### Where the title stands today

`NuiInitialize` succeeds and frames flow (run `t7kinect` in the Kinect plan
workspace): the ST database inflates through the `LDI*` exports (691 blocks,
22,614,016 bytes), 0x2B003 is sent, the identity init registers its features
and its callback, the runtime reaches `XamXStudioRequest(769)` and its camera
state probe is answered with state 4. It then runs the configuration
(27, 24, 33, 13, 14, 25 and the asynchronous 35; it did not send 15 in that
run), queues its four depth and four colour buffers, and the kernel completes
each of them with a converted host frame -- 3277 depth frames in 110 seconds,
one per sensor frame and none dropped.

One more request appears in a sensor run: **code 36** (0x24), the read-back
counterpart of code 35. Both senders are inside the colour auto-exposure
manager (0x82d28508 and 0x82d28844): they set only `+0 = 36` and `+20 = 0` in
a 144-byte block, submit it synchronously, and copy the answer back into the
per-stream settings at `g+1712 + 388*i` and `g+1804 + 388*i`. Everything else
the kernel logs from that block is uninitialised stack, not arguments. The
kernel fails it with `STATUS_DEVICE_NOT_CONNECTED`; the caller turns that into
`ERROR_DEVICE_NOT_CONNECTED` and carries on, and the frame feed is
unaffected.

## Message table (app 0xFE)

| id | direction / call | buffer | meaning | xenia |
|---|---|---|---|---|
| 0x2B001 | `XMsgSystemProcessCall(0xFE, id, &ms, 4)` from the title (wrapper 0x831aef60) | `u32 timeout_ms` | keep the camera awake for `timeout_ms`; 0 releases it. Call sites use 120000 (startup, 0x82a55bf4), 60000 (0x82a6019c), 30000 (0x82b5d214), a value from a settings table (0x82a574a8) and 0 (release, e.g. 0x82b05540). The result is never used by this title. | `NuiState::HandleCameraKeepAlive`: `X_E_SUCCESS` with a sensor, `X_E_DEVICE_NOT_CONNECTED` without |
| 0x2B002 | `XMsgInProcessCall(0xFE, id, buf, 0)` (wrapper 0x831aef98, sent from 0x82d35a40) | 2784 bytes (0xAE0): `+0 u64 5`, `+8 u64 11775`, `+16..+48` floor clip plane and normal-to-gravity (two Vector4), `+48..+2736` six 448-byte `NUI_SKELETON_DATA`, `+2736 u64` timestamp, `+2748` depth texture `pBits`, `+2752` its pitch, `+2756` player-index texture `pBits`, `+2760` its pitch | hands the Kinect guide/HUD the latest skeleton frame plus the two locked textures it can draw a silhouette from; sent from the frame-processing path (0x82d23610) only once frames flow and the runtime's HUD flag is set. The runtime treats a return of **0x8301000B** as "HUD engaged" (`g+96 = 1`, 0x82d35ad8) and anything else as not engaged. | `NuiState::HandleHudSkeletonFrame` parses it as `NuiMsg2B002` (`nui_messages.h`: `X_NUI_VECTOR4` 16 bytes, `X_NUI_SKELETON_DATA` 448, the message 2784, every offset `static_assert`ed), keeps the six tracking states and ids for the log and the overlay, and returns **`X_E_SUCCESS`** — never 0x8301000B, see below |
| 0x2B003 | `XMsgInProcessCall(0xFE, id, buf, 0)` (wrapper 0x831aefb0, sent from 0x82d359f0 during init) | 24 bytes `{u64 version_major = 5, u64 version_build = 11775, u32 NuiInitialize flags, u32 0}` | registers the runtime version and init flags with xam (HUD init) | `NuiState::HandleHudInitialize` stores them; `XamNuiHudGetVersions` / `XamNuiHudGetInitializeFlags` read them back |
| 0x2B004 | `XMsgInProcessCall(0xFE, id, 0, 0)` (wrapper 0x831aefc8, from the shutdown path 0x82d22868) | none | NUI shut down / release | `NuiState::HandleCameraRelease` |
| 0x2B005–0x2B00B | **xam → title**: ids passed to the tilt callback registered with `XamNuiCameraTiltSetCallback` (`callback(id, float* data)`, 0x82d2d150 switches on `id - 0x2B005`) | 0x2B005: `data[0]` = requested angle (0x82d2d2f8); 0x2B00A: `data[0..2]` floats and an index (0x82d2d3fc) | tilt requests from the system to the title's tilt driver | never sent by xenia |
| 0x2B006, 0x2B00C | `XamNuiCameraTiltReportStatus(id, block)` from the title (0x82d2c49c, 0x82d2d20c, ...) | block `{u32 status (values 3, 5, 6, 7 seen in the code), ..., +12/+16 float angle}` at 0x83898e70 / 0x83898e80 | the title reporting tilt progress/completion back to xam | `NuiState::HandleTiltStatusReport` logs the first dword |
| 0x2A004, 0x2A005, 0x2A006 | `XMsgStartIORequest(0xFE, id, 0, buf, 0x18)` (wrappers 0x831b6988, 0x831b6918; sent during identity init) | 24 bytes `{u32, u64 at +8, u32 at +16, u32 at +20}` | identity/biometric profile data | `NuiState::HandleIdentityIoRequest` answers 0x2A005 and 0x2A006 with `X_E_SUCCESS` without reading the buffer; 0x2A004 has never been sent |
| 0x2C001 | `XMsgSystemProcessCall` (0x831b31c0) | 16 bytes `{u32 a, ...}` | identity | unhandled |
| 0x2C003, 0x2C004 | `XMsgSystemProcessCall` (0x831b31f0, 0x831b3238) | 24 bytes `{u32, u32, u32, u32, u64}` | identity | unhandled |
| 0x2C005 | `XMsgSystemProcessCall` (0x831b3280) | 12 bytes `{u32, u32, u32}` | identity | unhandled |
| 0x2C009 | `XMsgInProcessCall(0xFE, id, buf, 0)` (0x831b32c0, sent from 0x82d35948 at the end of the identity init) | `{u32 callback}` (0x82d31f18 in this title) | registers the identity event callback; **its result is the identity init's result**, so it must return `S_OK` for `NuiInitialize` to succeed | `NuiState::HandleIdentityRegisterCallback` stores the callback and returns `X_E_SUCCESS`; nothing calls it back yet |
| 0x2C00C | `XMsgInProcessCall(0xFE, id, buf, 0)` (0x831b32f8; ~20 calls during identity init from 0x82d2f140.., 0x82d3692c.., 0x82d3749c..) | 32 bytes `{u32 2, u32 flags (0x40000180, 0x11, 0x13, ...), u32 0, u32 0x0101, char* name, u32 name length, ptr, ptr}` with names such as `NuiV1FaceHiRes`, `NuiV1FaceSample`, `NuiV1BHSample` | registers an identity feature/classifier | `NuiState::HandleIdentityRegisterFeature` logs the name and returns `X_E_SUCCESS` |
| 0x2C00D | `XMsgInProcessCall` (0x831b3348) | 32 bytes `{u32, u64 at +8, u32 at +16, u32 at +20}` | identity | unhandled |

## Export table (as used by this title)

| export | signature (from the call sites) | behaviour |
|---|---|---|
| `XamNuiGetDeviceStatus(X_NUI_DEVICE_STATUS* out)` | called once at startup (0x82a5f8ec / 0x82b04320 via 0x831aefe0) | xenia: `status = 1` and `X_ERROR_SUCCESS` with a sensor, `0xC0050006` with a zeroed struct without. The title only looks at bits 0x2 and 0x4 of `status` (see below), which xenia never sets, so the call can land before or after the sensor becomes ready with the same outcome. |
| `XamContentOpenFile(0xFF, root_name, path, 0x43, 0, 0, 0)` | see startup | mounts the package at `path` under `root_name:`; xenia stages a copy of the guest file under `cache_root/content_files/<title>/<root>/<name>` and mounts it with the content manager (`X_ERROR_SUCCESS`, disposition 2, licence from the package header); `X_ERROR_FILE_NOT_FOUND` if the path does not resolve, `X_ERROR_ALREADY_EXISTS` if the root is in use. |
| `XamContentClose(root_name, 0)` | after init | closes the mount |
| `XamNuiCameraTiltSetCallback(void (*cb)(uint32_t id, float* data))` | 0x82d2d528, `cb = 0x82d2d150` | registers the title's tilt callback (see 0x2B005–0x2B00B). xenia takes the one argument, keeps it in `NuiState` (`tilt_callback()`) and logs it under `nui_log_messages`, and reports whether a sensor is present. It never calls it: the callback is xam's channel for telling the title that something outside it moved the sensor, and xenia never does. |
| `XamNuiCameraTiltGetStatus(X_NUI_TILT_STATUS* block)` | 0x82d2d4b8 and the auto-tilt driver's poll at 0x82d2dd3c; the block is 0x50 bytes with `+0 = 0x50` and `+4 = 'XtSs'` (0x58745373) written by the caller before the call | fills the block with an accelerometer that reads back as the host sensor's tilt angle, keeping the caller's size and signature (see below); `X_ERROR_SUCCESS` with a sensor, `X_E_DEVICE_NOT_CONNECTED` without one or when the angle cannot be read, in which case nothing is written |
| `XamNuiCameraTiltReportStatus(id, block)` | see message table | routed into `NuiState::DispatchNuiMessage` |
| `XamNuiCameraElevationGetAngle(LONG* angle_degrees, DWORD* status_flags)` | the runtime's tilt driver (0x82d2cd4c) through the forwarder 0x82d2c648, and the title's engagement state machine every frame (0x82a5f85c, 0x82a596ac, 0x82a5fbd0) | on success writes the host sensor's angle to the **first** argument and the tilt status word to the **second** (see below); `X_ERROR_SUCCESS` with a sensor, `X_E_DEVICE_NOT_CONNECTED` without, in which case neither is written. Either pointer may be null. |
| `XamNuiCameraElevationSetAngle/StopMovement/RememberFloor` | tilt driver (0x82d2c408, ...) | implemented against the host sensor (set angle) or presence stubs |
| `XamXStudioRequest(code, &args)` | codes 1, 769, 770, 0x1003, 0x1004 from the runtime | X_E_FAIL (the runtime treats failure as "no XStudio") |
| `XamNuiIdentityGetSessionId()` | identity init | returns a fixed session id |
| `LDICreateDecompression`, `LDIDecompress`, `LDIDestroyDecompression`, `LDIResetDecompression` (xboxkrnl) | ST database loader (0x82d65600, 0x82d64d90) and the game's own asset code (0x82c08060, 0x82c1f3c4) | implemented on mspack's LZX decoder, see "Block decompression" |
| `PsCamDeviceRequest(request)` | see below | camera transport |

Exports the title imports but has not called in any run: `XamUserNuiGetUserIndex`,
`XamUserNuiGetEnrollmentIndex`, `XamUserNuiEnableBiometric`,
`XamShowNuiTroubleshooterUI`, the `XamShowNui*UI` family,
`XamReadBiometricData`, `XamWriteBiometricData`.

### `X_NUI_DEVICE_STATUS`

The 24-byte block `XamNuiGetDeviceStatus` fills (`src/xenia/kernel/xam/nui_state.h`)
is six big-endian dwords: `unk0`, `unk1`, `unk2`, `status` (+12), `unk4`,
`unk5`. xenia zeroes it and sets `status = 1` when a sensor is present. The
title's wrapper (0x831aefe0) discards the return value and returns only
`status`; its two callers test `status & 0x2` (0x82a5f8f0: takes an alternate
path through 0x82a5fd30 and returns without setting up NUI) and `status & 0x4`
(0x82b04324: `XamShowNuiHardwareRequiredUI(1)` unless the `NOCAMERA` setting is
present). No other field is read by this title. From xenia's notes on the xam
decompile (`xam_nui.cc`, `nui_state.h`): `unk1` and `unk2` receive the NTSTATUS
of xam's camera (`PsCamDeviceRequest`) and microphone-array
(`McaDeviceRequest`) probes, `status` is set to 0x20 when XStudio is active and
takes the values 0x1, 0x4 and 0x40 elsewhere. The meaning of `unk0`, `unk4`,
`unk5` and of the status bits other than 0x2/0x4 is unknown.

### The tilt status word

The second output of `XamNuiCameraElevationGetAngle` is a bitfield about the
tilt motor, not a second copy of the angle. Kinect Adventures reads the two
apart at three call sites, which is how the order was settled: 0x82a5fbd0
compares the **first** output's magnitude against a configured threshold, while
0x82a5f85c and 0x82a596ac test single bits of the **second**. The two bits the
title tests are named in `src/xenia/kernel/xam/nui_tilt_status.h`:

| bit | name | what the title does with it |
|---|---|---|
| 0x1 | `kNuiTiltStatusBusy` | 0x82a596bc: the tilt driver gives up for this frame |
| 0x2 | `kNuiTiltStatusNeedsAttention` | 0x82a5f864: the engagement state machine is forced into state 4 ("check the sensor") and the timer that would let it decay back to 0 is reset every frame, so a tracked skeleton is discarded at 0x82a5f6f0 for as long as the bit is set |

xenia reports `kNuiTiltStatusOk` (0), because neither backend has a notion of a
tilt motor that is still moving or one that has run out of travel: a sensor
whose angle can be read at all is a sensor that is where it was asked to be.
Without a sensor the status is not written, so the guest reads back whatever it
put there, which is the zero it cleared the stack slot to (0x82a5f850).

### The tilt status block

The 0x50 bytes `XamNuiCameraTiltGetStatus` fills
(`X_NUI_TILT_STATUS` in `src/xenia/kernel/xam/nui_messages.h`) are the only
place the NUI runtime's auto-tilt driver looks to find out where the camera is
actually pointing. It does not trust the angle
`XamNuiCameraElevationGetAngle` reports; it reads two accelerometer longs back
out of this block instead.

| offset | field | read at | use |
|---|---|---|---|
| +0x00 | `cb_size` | written by the caller (0x82d2dd28/0x82d2dd38) | always 0x50 |
| +0x04 | `signature` | written by the caller (0x82d2dd24/0x82d2dd34) | `'XtSs'` = 0x58745373 |
| +0x20..+0x2B | `accel_x/y/z` | 0x82d2d4c8, handed on to the runtime's float4 accelerometer helper 0x82d2c938 | the sensor's accelerometer |
| +0x24, +0x28 | `accel_y`, `accel_z` | 0x82d2dd44 and 0x82d2dd40, both `extsw` | `atan2(accel_z, accel_y)` |
| +0x2C | `status_flags` | 0x82d2dd90, and the public "is the motor moving" accessor 0x82d2c6d8 | `& 3` moving, `& 4` the driver returns 25, `& 8` it returns 31; the rest are unknown, and 0 is idle |

The measured elevation is
`atan2(block[+0x28], block[+0x24]) * 57.2957763671875` (the constant at
0x82018068, rounded through the 0.5 at 0x82001178 and an `fctiwz` at
0x82d2dd94). The driver compares that with the angle it last commanded and
stops moving the motor when the difference is at most the 2.0 it keeps at
0x82001168 (0x82d2df54-0x82d2df84 and 0x82d2e048-0x82d2e078); otherwise it
re-issues `XamNuiCameraElevationSetAngle` through the wrapper at 0x82d2c668,
which clamps the angle to +-27.

xenia therefore synthesizes an accelerometer rather than blanking the block
(`FillNuiTiltStatus` in `src/xenia/kernel/xam/nui_tilt_status.h`):
`accel_x = 0`, `accel_y = round(981 * cos(angle))`,
`accel_z = round(981 * sin(angle))` for the angle the host sensor reports, with
the caller's size and signature kept and `status_flags = 0`. Only the ratio of
the two legs reaches the driver's `atan2`, so the 981 is arbitrary - it is one
gravity in milli-g, large enough that rounding costs under a tenth of a degree
- and the one thing that could be wrong is a sign, which the unit tests pin by
running the driver's own `atan2` over every angle in [-27, 27].

Blanking the block was worth a round of its own: it made the measured angle
`atan2(0, 0) = 0` whatever the sensor did, so the driver could never settle at
a non-zero target. Kinect Adventures commanded the motor nine times in a 150 s
replay - five of them the clamped 27 - and put up the "PRESS (X) ... TO LAUNCH
THE KINECT TUNER, OR (Y) TO DISABLE AUTO-TILT" hint; on a console the motor
would have been driven into its end stop again and again.

## Block decompression: the `LDI*` exports

`database.gmsodf` is one LZX stream cut into blocks, and the ST loader inflates
it with four xboxkrnl exports. The argument lists below are read off the two
call sites in the title (`0x82d659d4` and `0x82c08120` for the create; the
game's own asset loader at `0x82c08060` is the more talkative of the two):

```
int LDICreateDecompression(u32* pcbDataBlockMax,   // in: 0x8000 in both callers
                           void* pvConfiguration,  // in: +0 = LZX window size
                           void* pfnAlloc,         // both callers pass NULL
                           void* pfnFree,          //   "
                           void* pvWorkBuffer,     // caller-owned decoder memory
                           u32* pcbSrcBufferMin,   // out: source buffer needed
                           u32* pmdcContext);      // out: the context handle
int LDIDecompress(u32 context, const void* src, u32 cbSrc,
                  void* dst, u32* pcbDst);         // in: room, out: produced
int LDIResetDecompression(u32 context);
int LDIDestroyDecompression(u32 context);
```

All four return 0 on success; the callers only test for zero. The ST loader
passes a window size of 0x80000 and a work buffer of 0x83210 bytes (0x80000 of
window plus 12,816 of state); the asset loader passes 0x8000 and checks after
the call that `*pcbDataBlockMax <= 0x8000` and `*pcbSrcBufferMin <= 0x9800`.
Because xenia decompresses on the host, `pvWorkBuffer` is ignored and a context
is just a handle into a table in `xboxkrnl_lzx.cc`; the decoder itself is
`xe::kernel::xboxkrnl::LzxDecompressor` (`lzx_decompressor.{h,cc}`) on top of
mspack's `lzxd`.

The stream framing, as the loader walks it (0x82d64d90): a 443-byte header
(`u16 0x5C42`, `u16 version`, `u16 header size`, `u32 uncompressed size`, ...)
followed by blocks of `[u16 big-endian compressed size][compressed bytes]`.
Each block holds exactly one LZX frame, so `*pcbDst` going in is
`min(remaining, 0x8000)` and the loader fails the whole load unless exactly
that many bytes come back. The decoder state carries over from block to block
(`LDIResetDecompression` is never called on this stream; the game's asset
loader does call it after every block, so each of its blocks is its own
stream). Kinect Adventures' database is 690 full frames plus a final 4096-byte
one.

## Frame transport: `PsCamDeviceRequest`

`NTSTATUS PsCamDeviceRequest(NuiCameraRequest* request)` (xboxkrnl ordinal
0x30D). The runtime calls it through a function pointer at 0x8381e214 that is
initialised to the import thunk (0x835af854) and only replaced by an XStudio
playback shim when `XamXStudioRequest(1, ...)` succeeds. The common header
(`src/xenia/kernel/xam/nui_camera_request.h`):

```
+0  u32 code
+4  u32 arg0        code 0: receives the device state
+8  u32 arg1
+12 u32 arg2
+16 u32 context     opaque to the kernel
+20 u32 completion  guest routine(request, NTSTATUS status, u32 bytes)
+24 u32 image_type  code 5: 4 = depth, 2 = colour (YUV)
+28 u32 buffer      code 5
+32 u32 length      code 5
```

Return conventions (0x82d20e68, the runtime's synchronous submit helper): a
negative NTSTATUS fails the request; `0x103` (STATUS_PENDING) means the
completion routine will be called later with the final status; any other
non-negative value is treated as completed synchronously. The runtime maps
`0xC000009D` (STATUS_DEVICE_NOT_CONNECTED) and `0xC00000A3`
(STATUS_DEVICE_NOT_READY) to "camera went away" (0x82d28c78).

The completion routine is guest code, so xenia has to call it from a thread
that can run guest code: the audio system's pattern is the model
(`src/xenia/apu/audio_system.cc`: an `XHostThread` worker calling
`processor_->Execute(worker_thread_->thread_state(), callback, args)`), with
`request`, `status` and `bytes` as the three arguments and the frame bytes and
sequence number already in guest memory when the call is made.

### Request codes

| code | who | block | meaning (what the runtime does with the answer) |
|---|---|---|---|
| 0 | probe 0x82d24030 from the worker every 30 ms, **and re-probes from the completion routines** (0x82d24528 depth-failure, 0x82d24a48 colour, 0x82d242f4 stop) | `{0, out state}` | `arg0` = device state: 1 not present (keep polling), 2 ready, 3/5 present but unusable, 4 present and needing configuration, 6/7 send code 2 and retry. **4 and 2 are a sequence, not alternatives** - see below. |
| 27 | configuration step 1 | `{27, ...}` with `+28` = 1 plus 2 when the flags have 0x40 | enable streams: bit 0 depth, bit 1 640x480 colour |
| 35 | exposure manager 0x82d283f0 / 0x82d28d28 (async, completion 0x82d28ad0) | 92-byte block at `g+2484` copied from the per-stream settings (`g+1804 + 388*i`: `+4` = 2 for 640x480 else 1, `+32/+36` 0x1999, `+40/+44` 0xCCCC, `+48..+56` 0x10000, 16.16 fixed point; `+40` negated before sending); completion reads `+24` back as a byte counter; the block as observed is quoted below the table | colour auto-exposure control; not needed for depth |
| 13 | 0x82d23e78 | `{13, out}`; `+4` byte major, `+5` byte minor | firmware version: major >= 5 and minor >= 1 selects code 14, else code 11 |
| 24 | 0x82d23e78 | `{24, 1, buffer (`g+8760`), 8192}` | fill an 8192-entry u16 table with **the depth in millimetres each raw value stands for**. The skeletal tracker reads it with an unsigned halfword load (0x82d4f0b4) and uses the entry as its metric depth, with no scaling of any kind; 0 is "no reading" and anything above 3999 becomes the sentinel 8000. The kernel fills it from `xe::nui::LutDepthTableEntry`; on failure the runtime keeps the identity ramp it pre-filled, which is what a camera whose raw value already is a depth would want |
| 33 | 0x82d23e78 | `{33, ..., +28 = 1}` | issued after 24, before 13 (mode select) |
| 11 | 0x82d23658 (old firmware) | ~4.1 KB: `+8..+112` thirteen doubles, `+112` 2048 u16 entries, `+4212` u16 | depth calibration as a table; see "Calibration" |
| 14 | 0x82d23880 (new firmware) | ~4.4 KB: doubles at `+4232`, `+4240`, `+4256`, `+4264`, u16 at `+4248`, `+4250`; registration integers at `+12..+28`, `+76`, `+84`, `+96..+120` (0x82d23a9c..0x82d23c80) | depth calibration as parameters; see "Calibration" |
| 25 | 0x82d20d28 | 64 bytes, `+4..+56` fourteen u32, in microseconds | timing parameters, multiplied by 50 into `g+1160..g+1212` in order (0x82d20d90-0x82d20e34). **Only `+36` (`g+1192`) is ever tested**, and a zero there skips the tail of the state-4 configuration and with it code 15 (0x82d24118), the whole body of the per-frame graphics callback (0x82d259e0), the exposure scheduler (0x82d21580) and a branch of the colour completion (0x82d24b38). The kernel answers `+36` with 33,333 - one 30 Hz frame, x50 = 1,666,650 ticks, the runtime's own hard-coded modulus at 0x82d241f0 - and zero everywhere else: on those four paths every division is by a constant (10, 50, or that 1,666,666), so no other value is a divisor, a modulus or a loop count. `+20` and `+40` are read nowhere; `+4` and `+24` head two four-value groups, one per stream, that the scheduler walks in its two passes. |
| 15 | 0x82d21440 (async, completion 0x82d213a8) | 44 bytes `{15, .., +16 ctx, +20 completion, +24 u16, +28 u32, +32 u16, +36 u32, +40 u16}`; `+28` is code-25 `+4` and `+36` is code-25 `+24`, each multiplied by 50 and divided by 50 again (0x82d214c4-0x82d214d4), so both are zero as long as the kernel answers only code-25 `+36`. `+24` is 2 from the configuration | set timing; last step of the state-4 configuration (0x82d24268) and also sent by the exposure scheduler (0x82d21f38). Nothing acts on the values; the kernel completes it asynchronously, which is what clears the runtime's "a timing change is in flight" flag `g+1452` |
| 5 | 0x82d20fd0 (depth), 0x82d21298 (colour), re-queued from the completion routines | header above with `image_type`, `buffer`, `length`; `+40` points at `request+64`; `+92` buffer again, `+96` offset of the slot in the ring | **queue a frame buffer.** Return STATUS_PENDING; when a frame has been written into `buffer`, write its sequence number to `request+64` and call `completion(request, 0, bytes)`. `bytes` must be 0x96000 (640x480x16-bit) or 0x67200 (640x480 packed 11-bit, which the runtime then asks the kernel to unpack with code 30); any other size is recorded as STATUS_INVALID_BUFFER_SIZE. A negative status makes the runtime re-probe with code 0. |
| 30 | 0x82d24598 | `{30, buffer, 0x67200, buffer, &out}` with `out = 0x96000` | unpack a packed 11-bit frame in place; success and `out == 0x96000` clears the packed flag |
| 2 | 0x82d242c8 | ~0x30 bytes | stop after device states 6/7 |

**Device state 4 means "present, configure me"; state 2 means "configured and
streaming", and the runtime expects to see 4 once and 2 from then on.** Three
routines re-probe code 0 while frames are flowing, and their state tables are
not the probe routine's: the colour completion (0x82d24708, table at
0x82d24a64-0x82d24ab4) maps **only state 2** to `[g+92] = 1` and maps 1, 3, 4,
5, 6 and 7 alike to `[g+92] = 0`, i.e. "the stream is not live". It takes that
re-probe on its ordinary success path whenever `[g+2608]` - the "a code-35
exposure change is in flight" flag that 0x82d28e80 sets from inside the state-4
configuration itself - is non-zero.

So a kernel that answers 4 forever tears its own pipeline down: the
configuration sets `[g+92] = 1`, the worker enqueues a frame, the first colour
completion re-probes, reads 4, clears `[g+92]`, and the next wake stamps the
queued item as dead, skips frame processing, unregisters the graphics callback
and parks the worker in the drain loop at 0x82d2648c - which waits without a
timeout for in-flight requests that every completion re-queues, so it never
comes back. Answering 2 once the configuration has been run (xenia latches it
on code 25, the last request of the sequence) keeps `[g+92]` at 1 and the
worker processing frames. Answering 2 from the start is equally wrong: the
runtime would skip codes 27/24/33/13/14/25 and never build its depth table.

Because the runtime re-probes from inside its completion routines, **every
code-0 request is worth logging**: xenia logs the answer at Info only when it
changes, and at Debug every time. Three rounds of "the tracker never runs" came
down to re-probes that nothing recorded.

The code-35 block as the identity thread sent it in run `t5b` (big-endian
dwords; the completion routine at +20, the 0x80000000 stream flag at +28, the
640x480 mode at +32, then the 16.16 exposure limits):

```
00000023 00000000 00000000 00000000 00000000 82D28AD0 00000000 80000000
00000002 00000000 00000000 00000000 00000000 00000001 00000002 00001999
00001999 0000CCCC 0000CCCC 00010000 00010000 00010000 ...
```

### Buffers and rings (camera open, 0x82d254f8)

- Depth: one physically contiguous 0x258000-byte allocation (`g+104`, via
  0x82ae0658 → 0x831b2638 with attributes 0x8C9C0000, then
  `MmSetAddressProtect(..., 4)`), split into **four 640x480 16-bit frames of
  0x96000 bytes**; the whole allocation is also bound as **one 1-D
  `k_16_16_16_16` texture 307,200 texels wide** (0x82d25578, format word
  0x1A22005A) so the ST shaders can sample any slot. That width is what makes
  xenia's wide-1D row cap matter: at 8192 texels per row it needs 38 rows, and
  a cap below that leaves the tail of the ring unmaterialised
  (`kTexture1DWideMaxRows`, `src/xenia/gpu/xenos.h`). Four 128-byte descriptors
  at `g+128 + 128*i`
  hold the request block at `+8` (so `request = descriptor + 8`), the
  completion routine 0x82d24360 at `+28`, image type 4 at `+32`, the slot
  address at `+36` and `+100`, 0x96000 at `+40`, and the slot offset at `+104`.
- Colour (only when the flags ask for it; this title does): a second ring of
  four slots of `n*0x4B000` bytes (`n` = 2 for 640x480), bound as a
  `k_8_8_8_8` texture (0x1A220086); descriptors at `g+648 + 128*i` with
  completion 0x82d24708 and image type 2. 0x96000 = 640x480x2, i.e. YUV 4:2:2.
- All four depth requests (and four colour requests) are queued at once when
  the probe reports the camera usable; the runtime keeps one "latest frame"
  (`g+124`), re-queues the previous latest frame as soon as a new one lands
  unless a consumer holds it, and counts drops from the sequence numbers.
- Signalling: the completion routine sets the KEVENT at `g+36`; the worker
  (0x82d25e60) waits on `{g+52 frame returned, g+36 new frame, g+68 stop}`,
  takes the latest frame (0x82d25ca8), unpacks it if needed, and feeds it to
  ST (0x82d497d8 with the depth slot, the remap texture and the session id).
  There is no polling of a shared status block and no notification involved:
  **the transport is request/completion on `PsCamDeviceRequest`.**

### Pixel format

The ring holds 16-bit values that the ST shaders turn into depth through the
8192-entry lookup texture at `g+8648` (`g_SamplerShiftToDepth`), so a raw
value is a **table index below 8192**: the sensor's raw disparity ("shift"),
which is 11 bits (0..2047) on a Kinect. The packed 11-bit frame size
(0x67200 = 640 x 480 x 11 / 8) confirms 11 significant bits per pixel. How the
11 bits sit inside the 16-bit slot (low-aligned, or shifted) has not been
observed; the table lookup makes low-aligned the natural reading, and the
remap loop indexes the table with the raw value itself, so xenia writes the
index low-aligned (`xe::nui::kLutIndexSlotShift`). Orientation is row-major
640x480 (the texture width is 307,200 texels of 4 pixels).

The ring is also bound as a `k_16_16_16_16` texture whose format word
(0x1A22005A) has endianness 1 = 8-in-16, i.e. the GPU byte-swaps every
halfword on its way in, so the ring holds **big-endian** 16-bit values;
xenia writes it with `xe::copy_and_swap_16_aligned`
(`kRingIsBigEndian` in `src/xenia/kernel/xam/nui_camera.cc`). That fetch
constant also has `sign = kUnsigned` and `num_format = 1`, so a raw value
reaches the shader as a plain integer 0..65535 with no player-index field in
it; ST adds the player index downstream.

**The three 8192-entry lookup textures are fetched as *signed* integers.**
The two depth tables (`g+8652`, `g+8708`) are created with format word
0x1A22AA58, whose four sign fields are all `kSigned`, and the remap table
(`g+8764`) with 0x1A220058. So a table entry arrives at the shader as a value
in -32768..32767: **32767 is the ceiling, not 65535**, and the runtime's own
"no reading" marker 0x8000 (0x82d239a4, stored at 0x82d239f0) is simply the
most negative integer rather than a separate flag bit. The code-11 builder
confirms it by sign-extending each entry with `extsh` (0x82d237ec).

The lookup table's contents are built by the runtime from the calibration
answer, so xenia controls both sides: it delivers the table index for a
millimetre reading (`xe::nui::LutIndexFromDepthMm`) and hands back parameters
whose table maps that index to the same millimetres.

### Calibration source

The camera is asked for two quite different things, and they are worth
keeping apart.

**Code 24 fills the table the skeletal tracker's CPU reads** (`g+8760`): one
entry per raw ring value, each entry the depth in **millimetres** that value
stands for. The tracker's 80x60 pass loads an entry with an unsigned
halfword load (`lhzx` at 0x82d4f0b4) and hands it straight to its point
cloud as `z` - no shift, no `fcfid`, no multiply between the two - and the
tests it then applies are in millimetres accordingly: a standing player at
1800..2920, a torso 50..300 deep, a silhouette of 0.2 to 2 square metres
computed with the depth camera's focal length of 583.3 pixels. It reads 0 as
"no reading" and replaces anything above 3999 with the sentinel 8000, the
same rule the runtime applies when it composes this table with the next one
(0x82d239a8..0x82d239e4). So this table is the sensor's conversion from a raw
value to millimetres, which on real hardware comes from the camera's
firmware; the kernel fills it from `xe::nui::LutDepthTableEntry`, inverting
the ring encoding exactly - raw 2000..3999 carry 4000..400 mm, and every
other raw value, 0 included, reads 0.

**Code 14 (or code 11) supplies the parameters the runtime builds its own
8192-entry tables from** (`g+8648`, and the derived `g+8704`). Those are
bound as shader samplers, not read by the tracker's CPU, and the shader that
binds `g+8652` declares it `g_SensorDepthToRegistrationXShift`, so this pair
looks like the depth-to-colour registration path rather than a depth source.
That reading is not yet acted on: the answer below is unchanged, and the
unit question it raises is open.

Two paths, chosen by the code-13 version answer:

- **Code 11 (table)**: the kernel returns thirteen doubles at `+8`, a
  2048-entry u16 table at `+112` and a u16 `p` at `+4212`. The runtime builds
  `LUT[shift]` (0x82d23794..0x82d23828) by walking the table: entry `i`
  gives the shift at which depth step `i` starts, and all shifts up to the
  next entry get `value = (int16)(4 * f2 * ((i & ~3) - 4p))` where `f2` is
  the double at `+104`, i.e. `16 * f2 * (i/4 - p)`. Entries that are 0 or
  >= 0x2000 are skipped; shifts past the last entry get the last value.
- **Code 14 (parameters)**: with `a = +4240`, `b = +4232`, `c = +4256`,
  `d = +4264` (doubles), `w = +4248`, `h = +4250` (u16):
  `k = 1 / ((w/640) * h * a)`, then for `i` in 0..8191:
  `LUT[i] = (u16) trunc(16 * (d*k*h * (1 - b*k*h / (i*k)) + c))`
  (0x82d238d4..0x82d23994; the constant 16.0 is at 0x82017f20). The
  runtime then derives a second table `g+8704[i] = LUT[remap[i]]` for
  `0 < remap[i] < 4000`, else 0x8000 (0x82d23998..0x82d239f8), and computes
  the shader constants at `g+8568..g+8644` from the remaining parameters
  (0x82d23a98..0x82d23e60 via 0x82d20b98).

Both paths therefore produce depth in units of 1/16 of whatever unit the
parameters use, and an entry is read back signed, so the unit cannot be
millimetres: `mm * 16` caps the sensor at 2047.9 mm and makes 4000 mm arrive
as -1536. xenia uses **centimetres** (`kLutUnitsPerMm = 0.1`), which puts
4000 mm at 6400, a quarter of the ceiling, while still resolving 1/16 cm =
0.625 mm. Any unit of at least 1.96 mm would fit; centimetres are deduced from
the ceiling and from the millimetres the NUI skeleton API works in
(the runtime converts the floor plane's W from mm to m at 0x82d23230), not
observed. `XamNuiGetDepthCalibration` is not imported by this title.

xenia answers code 13 with version 5.1 and therefore takes the code-14 path.
Folding `k`, `w` and `h` into the expression leaves `LUT[i] = A - B/i`, a
hyperbola, so the parameters it picks (`xe::nui::kLutCalibration`, derived in
`src/xenia/nui/nui_depth_convert.h`) put the depth window 400..4000 mm on the
raw values 2000..3999: the far end halfway up the range is what makes the
widest table step as narrow as it can be, 3.6 mm at 4000 mm and 0.9 mm at
400 mm. Raw 0 and anything from 4000 up are "no reading" through the runtime's
own remap rule; raw values at or below 326 would overflow the 16-bit entry,
and the encoder never produces one - its window starts at 2000. The values are `a = 1`, `b = -30007.50375187594`,
`c = -320.2800900450226`, `d = 0.1`, `w = 640`, `h = 480` (`c` and `d` carry
the centimetre unit; `b` does not, because it multiplies `d`), and the
registration integers the
runtime turns into shader constants are zeroed, because nothing is known about
them. Zeroing them is safe: the helper that turns them into the twenty
constants at `g+8568`/`g+8608` (0x82d20b98) is multiply-and-add only, with no
division, so zeros cannot become NaN or infinity, and the code-11 path
deliberately `memset`s eight of those same constants to zero on every
old-firmware sensor (0x82d236a4, 0x82d236b4). They feed
`g_SensorDepthToRegistrationXShift`, which only appears in the `st\cdrp\`
depth-to-colour shaders, never in the `st\exemplar\` classifier.

### Notification bits

The title's notification handler (0x82aaa880) reacts to
`kXNotificationSystemNUIHardwareStatusChanged` (0x00060019) unless the
`NOCAMERA` setting is present: bit 0x4 of the parameter makes it call
`XamShowNuiHardwareRequiredUI(1)` (0x831af920 is a jump to that import), and
the parameter is then posted as an internal event (0x82aaa8fc..0x82aaaa28).
So bit 0x4 means "the sensor needs attention"; xenia only ever sends 1 or 0.
`kXNotificationSystemNUIPause` (0x0006001A) is handled at 0x82aaa9c4 and
`kXNotificationSystemAvatarChanged` (0x00040017) at 0x82aaa924. xenia
broadcasts the hardware notification with 1 (ready) / 0 when the backend's
status changes; nothing in the title waits for it before initialising NUI
(that is gated on `NuiInitialize`, above).

## Running

```
xenia_canary.exe <iso> --nui=kinect --nui_log_messages=true --log_level=3 --log_mask=10
```

`--nui=any` (default) uses a Kinect for Windows sensor when the SDK runtime
(`Kinect10.dll`) and a sensor are present and the nop backend otherwise;
`--nui=nop` never touches hardware; `--nui=kinect` aborts startup if the sensor
cannot be opened. `--nui_log_messages=true` logs every NUI export call, every
0x2Bxxx/0x2Cxxx message with a hex dump of its buffer, every `XamContentOpenFile`
and every camera request (code 0 only when its answer changes, because the
runtime polls it every 30 ms). `--nui_show_depth_preview=true` shows the host
depth stream, `--nui_tilt_override=<deg>` fixes the reported tilt and
`--nui_allow_tilt=false` ignores tilt requests.

### GPU read-back

The title's skeletal tracker classifies the depth image on the GPU and then
reads the results back on the CPU: its joint proposals come back through
resolve read-back and its HUD images through memory-export read-back. Both are
off by default in xenia (`readback_resolve = "none"`,
`readback_memexport = false`), and with them off the tracker locks and reads the
bytes its own allocation left behind, which is why it can report no player at
all while nothing in the log goes wrong.

Xenia therefore turns both on by itself, once, when a title registers its
skeletal-tracking runtime with message 0x2B003. Nothing else triggers it, so a
title that never sends that message is emulated exactly as before.

**The change lasts for the session only.** It is never written to the config
file, so the next title is back to whatever the config says, and running a
Kinect title once does not leave every other title paying the GPU-CPU
synchronisation these two settings cost.

**How to keep your own choice.** Xenia cannot tell a setting the user chose
from one nobody touched - no cvar records where its value came from - so what
it tests is whether the setting still holds its compiled default. A value that
differs from the default is treated as chosen and left exactly as it is, with a
log line saying so: `--readback_resolve=fast` or `--readback_resolve=full`, or
`--readback_memexport=true`, all survive, as do the same values written into
`xenia-canary.config.toml`. The two values that mean "off",
`--readback_resolve=none` and `--readback_memexport=false`, **are the compiled
defaults and cannot be told apart from them**, so they are raised anyway; there
is no way to ask for the tracker's read-back to stay off, and with it off the
tracker reports no player at all.

### Recording and replaying a session

A Kinect session needs somebody standing in front of the sensor, which makes
every experiment on the guest tracker cost a person. Record one session and
replay it instead:

```
xenia_canary.exe <iso> --nui=kinect  --nui_record=person.xdepth
xenia_canary.exe <iso> --nui=replay  --nui_replay=person.xdepth
```

`--nui_record=<file>` writes every depth frame the host publishes, whatever the
backend, to `<file>`; it costs about 18 MB/s, so a two minute session is a bit
over 2 GB. `--nui=replay` publishes the frames of `--nui_replay=<file>` back in
order, paced by their recorded timestamps and looping when the file ends, and
answers tilt requests as if a motor had obeyed them. The replay backend is only
"available" when `--nui_replay` names a file that exists, so `--nui=any` never
picks it by accident, and it refuses to start when both flags name the same file
(recording truncates, so that would destroy the recording being played).

The replay starts the recording over when the title starts consuming frames,
which is the first frame buffer its NUI runtime queues after it has configured
the camera. Without that the title would join the loop wherever it had reached
while the title was booting - about forty seconds in, on Kinect Adventures -
and which frames it saw first would be a matter of chance. A stop followed by
a new configuration counts as a new stream and starts the recording over
again. One frame of the old position can still reach the title: the frame feed
hands over whichever frame was published last as soon as the first buffer is
queued, before the replay has read the recording's first frame back.

A recording meant to produce a detection has to begin with nobody in the
scene. The title's skeletal tracker seeds its background model from the first
fifteen depth frames it processes, as a per-pixel minimum - the nearest depth
each pixel ever read - and no later frame can push that background further
away, so somebody who is already standing there when the tracker starts is
built into the background and is never released as a foreground object. Half a
second of the empty room in front of the person is enough. A recording that
was made without one can be turned into one after the fact: take its first
frame, replace the person's silhouette with the wall and floor depth around it
- the depth of the pixels either side of the person, row by row - and put a
run of copies of that frame in front of the recording.

A recording (`.xdepth`) is a 24-byte file header - `XNUIDEP1`, then the frame
width and height as two `uint32` and two reserved zero `uint32` - followed by
one 16-byte frame header (`uint64` sequence, `uint64` timestamp in
microseconds) and `width * height` `uint16` millimetre samples per frame. Every
field is host endian (little endian), a sample of 0 means the sensor had no
reading, and the file is valid after any number of complete frames: a reader
ignores a trailing frame that was cut short when the emulator was killed.
`src/xenia/nui/depth_recording.h` is the format; the recorder itself lives in
`NuiSystem::PublishFrame`.

Reverse-engineering helpers live in the Kinect plan workspace
(`.superpowers/sdd/.../xex_tools.py`, `ppcdis.py`, `stfs_list.py`) and are not
part of the tree.

## Open questions

1. The exact unit of the calibration parameters. The 32767 ceiling rules out
   millimetres and the shader's own scale is inside the compiled Xenos
   microcode (0x8203e033, 0x8203e7e3), so centimetres remain a deduction:
   `kLutUnitsPerMm` in `src/xenia/nui/nui_depth_convert.h` is the one line
   that expresses it. The ring's byte order and the raw value's placement are
   no longer open - both are decoded from the fetch constants above.
2. Why the title's skeletal tracker never processes a frame. With frames
   flowing and `NuiSkeletonTrackingEnable` called, the runtime still writes no
   `NUI_SKELETON_FRAME` (its ring at `g+2672` stays untouched) and the guest
   binds no 1-D texture at all, i.e. neither the depth ring nor the three
   lookup tables ever reach the GPU as a sampler.
3. What the code-25 timing values other than `+36` mean, and the thirteen
   code-11 doubles; the frame feed answers one frame period and zeros for the
   rest of the timing, and uses the parameter path (code 14) for depth.
4. What a system HUD would do with the two textures 0x2B002 hands over, and
   what it would write into the message's two engaged-tracking-id fields.
   Answering 0x2B002 with 0x8301000B is not an open question: it would make
   the title stop processing skeletons of its own, so xenia answers
   `X_E_SUCCESS`, which is what a console with the guide closed behaves like.
5. Message 0x2B00A's three floats and the meaning of tilt status values 3/5/6/7.
6. Whether the colour ring must be fed for the title to progress (the runtime
   queues it but the ST path only consumes depth); xenia feeds it a constant
   black YUV 4:2:2 image.
7. What xam answers to 0x2C00C, 0x2A005/0x2A006 and 0x2C009 beyond "success",
   and whether the identity thread needs anything else before the title
   tolerates a running NUI (the identity callback registered with 0x2C009 is
   0x82d31f18; it has not been exercised).
