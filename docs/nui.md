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
   - `EtxProducerRegister` (result ignored; see the export table);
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

**The title tracks a player, plays its whole play-space setup sequence,
reaches its main menu and draws a hand cursor that follows the player's
raised hand.**

`NuiInitialize` succeeds and frames flow: the ST database inflates through the
`LDI*` exports (691 blocks, 22,614,016 bytes), 0x2B003 is sent, the identity
init registers its features and its callback, the runtime reaches
`XamXStudioRequest(769)` and its camera state probe is answered with state 4.
It then runs the configuration (27, 24, 33, 13, 14, 25 and the asynchronous 35,
and 15 in most runs), queues its four depth and four colour buffers, and the
kernel completes each of them with a converted host frame -- one per sensor
frame and none dropped, 3277 in 110 seconds on the sensor and about 29 a second
on a replay.

The title's own skeletal tracker then runs on those frames. It segments the
recorded person out of its background model, fits a skeleton, reaches
`eTrackingState == 2`, publishes the frame to xam with message 0x2B002, and its
`USpringfieldPlayerManager` binds the tracked skeleton to one of its two player
feeds. With the feed bound the title leaves "IS ANYBODY THERE?" and walks the
setup sequence on its own, with no input of any kind: `FACE THE SENSOR!` ->
`IF SPACE ALLOWS, TWO PLAYERS CAN PLAY SIDE-BY-SIDE!` ->
`LET'S FIGURE OUT HOW MUCH ROOM YOU HAVE!` -> a live top-down play-space
diagram carrying a player token that follows the recorded person and a green
dwell ring that fills over about ten seconds ->
`MOVE BACK AS FAR AS YOU CAN.` -> `YOU HAVE SELECTED: GOOD SPACE! ONE PLAYER AT
A TIME.` and then the same page with the two patch buttons `TRY FOR "BEST"` and
`PLAY IN "GOOD"`, which is where a replay of `person_walk.xdepth` waits. No
player silhouette and no hand cursor is drawn on any of those pages, and after
the first bind the title asks xam for nothing new -- not one message id and not
one export appears that was not already being called before it.

A live session with a person in front of the sensor (2026-09-18) went the same
way and further: the title recognised the player, passed the play-space page
("Best Space") and reached its main menu. There it stopped answering: raising
a hand made the title play its feedback sound, but no hand cursor was drawn
and nothing could be selected.

**The cursor is drawn and follows the hand, on a replay of the user's
recording.** The menu reads its cursor from two NUI image streams, and both
were blocked by two gaps in xenia's Ob layer for object types a title
defines itself: every frame fetch was refused with
`STATUS_OBJECT_TYPE_MISMATCH`, and the type's close procedure never ran, so
the first close of the two streams (at the player-model promotion, about 40
s into the recording) left them "already open" for good. Both are fixed
(see "Guest object types: the Ob layer" and "Open questions", item 10). On
the 200-second replay of the user's recording (`t9a2b`, 2026-09-27) the
menu's streams open when the title reaches its `START` page and every frame
is fetched and released (795 of each per stream in 41 s, one per published
frame); the cursor appears on the `START` page, follows the recorded hand
around the screen, and hovering changes the emblem it rests on, going away
when the hand comes down. The title then closes and re-opens its streams
four more times as its UI comes and goes, and every close restores them.
Nothing is selected on that replay: in `t9a2b`, which predates the Kinect
Guide, the title stays on its `START` page to the end of the run.

**The Kinect Guide changes that replay.** The recording holds the guide
gesture, and with `nui_guide_gesture` on, as it is by default, the same
recipe runs differently (`t9d1`, 2026-09-27). The guide opens over the
title's `GUIDE GESTURE` page at about 109 s and pauses the title until the
same player's gesture closes it at about 113 s (about 114 s since the
stricter gesture; see "The Kinect Guide"), so the cursor reaches the
`START` page at about 130 s rather than 110-120 s. At about 166 s the player
makes the gesture again and the guide opens a second time; the player then
leaves the view, so nothing but Escape could close it, and it stays open,
with the title paused, to the end of the run. With
`--nui_guide_gesture=false` the replay runs as `t9a2b` did. See "The Kinect
Guide" for the gesture and the ways the guide closes.

**Code 36** (0x24), the read-back counterpart of code 35, is answered with
the exposure settings the title's own code-35 block sends (see "Request
codes"); the runtime asks for it twice after its configuration and then
never again, because the answer marks all four values valid.

## Message table (app 0xFE)

| id | direction / call | buffer | meaning | xenia |
|---|---|---|---|---|
| 0x2B001 | `XMsgSystemProcessCall(0xFE, id, &ms, 4)` from the title (wrapper 0x831aef60) | `u32 timeout_ms` | keep the camera awake for `timeout_ms`; 0 releases it. Call sites use 120000 (startup, 0x82a55bf4), 60000 (0x82a6019c), 30000 (0x82b5d214), a value from a settings table (0x82a574a8) and 0 (release, e.g. 0x82b05540). The result is never used by this title. | `NuiState::HandleCameraKeepAlive`: `X_E_SUCCESS` with a sensor, `X_E_DEVICE_NOT_CONNECTED` without |
| 0x2B002 | `XMsgInProcessCall(0xFE, id, buf, 0)` (wrapper 0x831aef98, sent from 0x82d35a40) | 2784 bytes (0xAE0): `+0 u64 5`, `+8 u64 11775`, `+16..+48` floor clip plane and normal-to-gravity (two Vector4), `+48..+2736` six 448-byte `NUI_SKELETON_DATA`, `+2736 u64` timestamp, the skeleton frame's `liTimeStamp` (copied from `NUI_SKELETON_FRAME+0` at 0x82d3599c): the depth frame's stamp from request code 5, on xenia the guest's uptime in milliseconds; `+2744 u32` 0 in every frame sampled on replays, so not the frame number, `+2748` depth texture `pBits`, `+2752` its pitch, `+2756` player-index texture `pBits`, `+2760` its pitch | hands the Kinect guide/HUD the latest skeleton frame plus the two locked textures it can draw a silhouette from; sent from the frame-processing path (0x82d23610) only once frames flow and the runtime's HUD flag is set. The runtime treats a return of **0x8301000B** as "HUD engaged" (`g+96 = 1`, 0x82d35ad8) and anything else as not engaged. | `NuiState::HandleHudSkeletonFrame` parses it as `NuiMsg2B002` (`nui_messages.h`: `X_NUI_VECTOR4` 16 bytes, `X_NUI_SKELETON_DATA` 448, the message 2784, every offset `static_assert`ed), keeps the six tracking states and ids for the log and the overlay, feeds the tracked skeletons to the Kinect Guide's gesture recogniser, and returns **`X_E_SUCCESS`** -- or, while the Kinect Guide is up and the frame holds the player who opened it, **0x8301000B** with that player's id written to `+2764` and 0 to `+2768` (see "The engagement chain" and "The Kinect Guide") |
| 0x2B003 | `XMsgInProcessCall(0xFE, id, buf, 0)` (wrapper 0x831aefb0, sent from 0x82d359f0 during init) | 24 bytes `{u64 version_major = 5, u64 version_build = 11775, u32 NuiInitialize flags, u32 0}` | registers the runtime version and init flags with xam (HUD init) | `NuiState::HandleHudInitialize` stores them; `XamNuiHudGetVersions` / `XamNuiHudGetInitializeFlags` read them back |
| 0x2B004 | `XMsgInProcessCall(0xFE, id, 0, 0)` (wrapper 0x831aefc8, from the shutdown path 0x82d22868) | none | NUI shut down / release | `NuiState::HandleCameraRelease` |
| 0x2B005–0x2B00B | **xam → title**: ids passed to the tilt callback registered with `XamNuiCameraTiltSetCallback` (`callback(id, float* data)`, 0x82d2d150 switches on `id - 0x2B005`) | 0x2B005: `data[0]` = requested angle (0x82d2d2f8); 0x2B00A: `data[0..2]` floats and an index (0x82d2d3fc) | tilt requests from the system to the title's tilt driver | never sent by xenia |
| 0x2B006, 0x2B00C | `XamNuiCameraTiltReportStatus(id, block)` from the title (0x82d2c49c, 0x82d2d20c, ...) | block `{u32 status (values 3, 5, 6, 7 seen in the code), ..., +12/+16 float angle}` at 0x83898e70 / 0x83898e80 | the title reporting tilt progress/completion back to xam | `NuiState::HandleTiltStatusReport` logs the first dword |
| 0x2A004, 0x2A005, 0x2A006 | `XMsgStartIORequest(0xFE, id, 0, buf, 0x18)` (wrappers 0x831b6988, 0x831b6918, 0x831b68c8; sent during identity init) | 24 bytes `{u32, u64 at +8, u32 at +16, u32 at +20}` | identity/biometric profile data | `NuiState::HandleIdentityIoRequest` answers 0x2A005 and 0x2A006 with `X_E_SUCCESS` without reading the buffer; 0x2A004 has never been sent |
| 0x2A008, 0x2A007 | `XMsgStartIORequest(0xFE, id, 0, buf, 0x18)` (wrappers 0x831b67f0 and 0x831b6860), sent in that order, with `XamReadBiometricData` between them, for each profile whose biometric data the runtime brings up to date (0x82d34270, once a profile is signed in) | 24 bytes. 0x2A008: `{u64 XUID, u64 address of a u64 stamp (a 32-bit pointer, sign-extended), u32 0, u32 address of a u32}`; 0x2A007: `{u64 XUID, u64 stamp, u32 data address, u32 data size}` | 0x2A008 asks whether xam already holds the profile's biometric data: a non-zero stamp written through the pointer at +8 ends the exchange. While the stamp is 0 the runtime reads its own copy with `XamReadBiometricData` and hands it to xam with 0x2A007 (stamp 0x80000000 and one byte when that read fails), ignoring the answer | `NuiState::HandleIdentityIoRequest` answers both with `X_E_SUCCESS` without reading the buffer. The runtime zeroes the stamp before asking, so leaving it alone says that xam holds nothing, and the runtime goes on as it did when both failed. On the enrolment path (0x82d32a70) the answer to 0x2A007 is checked before `XamUserNuiEnableBiometric`; no run has taken that path. 0x2A009 (wrapper 0x831b67a0, `{u64 XUID}`, sent from 0x82d32a58 on the same path) has never been sent |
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
| `XamContentOpenFile(0xFF, root_name, path, 0x43, 0, 0, 0)` | see startup | mounts the package at `path` under `root_name:`; xenia stages a copy of the guest file under `cache_root/content_files/<title>/<root>/<name>` and mounts it with the content manager (`X_ERROR_SUCCESS`, disposition 2, licence from the package header); every failure is `X_ERROR_FILE_NOT_FOUND` -- a path that does not resolve, a root that is already in use, a missing root name or path, a root name that is not a plain identifier (`IsSafeContentRootName`, since it becomes a host directory name), a directory, or a copy that could not be staged (`xam_content.cc:554-617`). |
| `XamContentClose(root_name, 0)` | after init | closes the mount |
| `XamNuiCameraTiltSetCallback(void (*cb)(uint32_t id, float* data))` | 0x82d2d528, `cb = 0x82d2d150` | registers the title's tilt callback (see 0x2B005–0x2B00B). xenia takes the one argument, logs it under `nui_log_messages` without keeping it, and reports whether a sensor is present. It never calls it: the callback is xam's channel for telling the title that something outside it moved the sensor, and xenia never does. |
| `XamNuiCameraTiltGetStatus(X_NUI_TILT_STATUS* block)` | 0x82d2d4b8 and the auto-tilt driver's poll at 0x82d2dd3c; the block is 0x50 bytes with `+0 = 0x50` and `+4 = 'XtSs'` (0x58745373) written by the caller before the call | fills the block with the host sensor's own accelerometer reading when the Kinect backend has one, and otherwise with an accelerometer synthesised from the reported tilt angle; the flags word says the motor is moving while a tilt is in progress; the tail (`+0x30..+0x4C`) hands back the floor the title last gave `XamNuiCameraRememberFloor`, with the accelerometer legs of that moment, once there is one, and is zero before; the caller's size and signature are kept (see below); `X_ERROR_SUCCESS` with a sensor, `X_E_DEVICE_NOT_CONNECTED` without one or when the angle cannot be read, in which case nothing is written |
| `XamNuiCameraTiltReportStatus(id, block)` | see message table | routed into `NuiState::DispatchNuiMessage` |
| `XamNuiCameraElevationGetAngle(LONG* angle_degrees, DWORD* status_flags)` | the runtime's tilt driver (0x82d2cd4c) through the forwarder 0x82d2c648, and the title's engagement state machine every frame (0x82a5f85c, 0x82a596ac, 0x82a5fbd0) | on success writes the host sensor's angle to the **first** argument and the tilt status word to the **second** (see below); `X_ERROR_SUCCESS` with a sensor, `X_E_DEVICE_NOT_CONNECTED` without, in which case neither is written. Either pointer may be null. |
| `XamNuiCameraElevationSetAngle/StopMovement` | tilt driver (0x82d2c408, ...) | implemented against the host sensor (set angle) or presence stubs |
| `XamNuiCameraRememberFloor(uint64_t plane_ab, uint64_t plane_cd, uint32_t flag)` | the tilt driver at 0x82d2cc1c and 0x82d2cc84, as `lwz r5, 48(r31); ld r3, 0(r30); ld r4, 8(r30); bl` followed by a store of 0 to `48(r31)`; 700-2,500 calls a session (4,922 in a 200 s replay) | the two 64-bit arguments are the title's floor plane as four big-endian floats: `a` and `b` in the high and low halves of the first, `c` and `d` in the second (`xe::kernel::xam::DecodeNuiFloorPlane`). `a`, `b` and `c` are the unit normal, and `d` is the sensor's distance from the floor in **millimetres**, where the HUD skeleton frame's `floor plane` carries metres (the runtime converts it for the frame): in a replay, 8 of the 10 distinct planes it handed over were, with `d / 1000`, a `HUD skeleton frame` line's plane to six digits (`-0.001, 0.989, -0.145, 1268.476` here against `-0.00094691565 0.9893744 -0.14538665 1.2684758` in the frame 15 and 16 lines), and the other two are fits between the frames that log (those lines appear only when the tracking states change). The flag is 1 on the first call and 0 on every later one in that replay, and its meaning is unknown. xenia logs `NUI: XamNuiCameraRememberFloor(a, b, c, d; flag N)` with three decimals under `nui_log_messages`, keeps the last plane and flag in `NuiState` (`remembered_floor()`) while a sensor is present, together with the accelerometer legs the tilt status block carries at that moment (`NuiState::RememberFloor`), and answers `X_ERROR_SUCCESS` with a sensor and `X_E_DEVICE_NOT_CONNECTED` without one. `XamNuiCameraTiltGetStatus` hands the plane and those legs back in the block's tail, which is where the runtime's tilt driver reads the floor it remembered: see "The block's tail: the remembered floor". The store is emptied when the title ends. |
| `XamXStudioRequest(code, &args)` | codes 1, 769, 770, 0x1003, 0x1004 from the runtime | X_E_FAIL (the runtime treats failure as "no XStudio") |
| `XamNuiIdentityGetSessionId()` | identity init | returns a fixed session id |
| `XamShowNuiDeviceSelectorUI(tracking_id, user_index, content_type, content_flags, total_requested, u32* device_id, XAM_OVERLAPPED*)` | one call site, 0x82aab9a4, through the bare jump 0x831af950: `r3` the tracking id (0 and 11 in `play_10`, 2 in `play_12`, 14 in a replay of it), `r4` the user index (it also indexes the title's per-user record at `base + (user + 50) * 28`), `r5 = 1` (content type 1, saved games), `r6` the content flags (0x100 or 0x300, built from two booleans), `r7` the total bytes requested (a qword the caller stores at sp+88), `r8` that record as the device id pointer, `r9` a 28-byte overlapped the caller zeroes first. The title accepts 0 or `ERROR_IO_PENDING` and treats anything else as failure. The title asked after the profile was signed in (`play_10`, log lines 231490, 359332 and 370389) | logs the seven arguments and forwards the last six to `XamShowDeviceSelectorUI`; with `storage_selection_dialog` off (the default) that completes the overlapped and writes the first storage device (the hard drive) into the device id, and returns `ERROR_IO_PENDING`. Declared without the leading argument it read the tracking id as the user index, the user index as the content type, the flags as the total, the total bytes (0) as the device id pointer and the device id pointer as the overlapped, so it returned `X_ERROR_INVALID_PARAMETER` (a null device id pointer, or a user index of 11) and wrote the extended error into the last dword of the title's per-user record; the title found no storage and could not save. With the arguments right, `play_12` (live, log line 186812) answered `0x3E5`, and the title went on to `XamContentGetDeviceData(1, ...)` and `XamContentCreateEx(savedrive, ...)` and wrote `savedrive:\GameProgress` (an `NtWriteFile` of 0x7E35 bytes); a replay of `play_12.xdepth` did the same and left a 32,309-byte `content\<xuid>\4D5308ED\00000001\GameProgress\GameProgress`. |
| `XamShowNuiAchievementsUI(tracking_id, user_index, title_id)` | one call site, 0x82b5eec4, through 0x831af938 (which adds `li r5, 0`): `r3` the tracking id, `r4` the user index (checked to be 0-3) | logs the three and forwards `(user_index, title_id)` to `XamShowAchievementsUI`. It used to take the tracking id as the user index and the user index as the title id. No run has called it. |
| `XamShowNuiMarketplaceUI(tracking_id, user_index, ui_type, offer_id, offer_type, content_category, title_id)` | two call sites through 0x831af940, which supplies the offer type (-1) and the title id (0) behind the five arguments the callers give: 0x82aabb58 (`ui_type` 1 when an offer is given, else 0; the offer id is `0x4D5308ED << 32 \| id`) and 0x82aabbc0 (`ui_type` 2, offer id 0, category -1) | logs the seven and forwards the last six to `XamShowMarketplaceUI`. It used to take every argument one register early. No run has called it. |
| `XamShowNuiDirtyDiscErrorUI(tracking_id, user_index)` | eight call sites through 0x831af958 (0x8234d730 and others), all with `r3 = 0`, `r4 = 255` | logs both and forwards the user index to `XamShowDirtyDiscErrorUI`, which puts up its message and exits xenia and ignores the argument, so the shift changed nothing here. No run has called it. |
| `XamShowNuiFriendsUI(tracking_id, user_index)`, `XamShowNuiControllerRequiredUI(tracking_id, user_index)` | 0x82aaba6c through 0x831af928 (user index checked to be 0-3), and 0x82b7a478 through 0x831af918 (`r3` the tracking id, 0 when the title has none looked up, `r4 = 255`) | log both arguments. Friends returns success; controller-required puts up an OK message box unless headless and returns success. Neither has a controller export to forward to and neither has been called in a run. |
| `XamShowNuiGamerCardUIForXUID(tracking_id, user_index, xuid, 0)` | 0x82aabac8 through 0x831af930, which adds `li r6, 0` (meaning unknown); `r5` is the XUID, loaded with `ld` from a pointer the caller holds | logs the four and returns success; there is no controller export to forward to. No run has called it. |
| `XamReadBiometricData(u64 xuid, u32* stamp, void* data, u32* size, XAM_OVERLAPPED*)` | 0x82d34318, between 0x2A008 and 0x2A007 (see the message table) once a profile is signed in, and 0x82d329f8 on the enrolment path: the profile's XUID, a 0x32000-byte buffer with its size in and out, and no overlapped. Both callers treat any non-zero result as "no data" | xenia stores no biometric data: it logs the arguments at Debug and answers `X_ERROR_NOT_FOUND` (through the overlapped when one is given) without writing the outputs, so the runtime hands xam its one-byte placeholder with 0x2A007, as it did when the export was missing |
| `LDICreateDecompression`, `LDIDecompress`, `LDIDestroyDecompression`, `LDIResetDecompression` (xboxkrnl) | ST database loader (0x82d65600, 0x82d64d90) and the game's own asset code (0x82c08060, 0x82c1f3c4) | implemented on mspack's LZX decoder, see "Block decompression" |
| `EtxProducerRegister(provider id, description, 3, 0, 64, registration block)` (xboxkrnl) | NuiInitialize (0x82d26630): a 16-byte provider id at 0x82017cf4, the runtime's event description at 0x8381e258 and the 64-byte block at `g+8424` (0x838985f8), which it zeroes just before; the result is ignored. The runtime's logging helper (0x82d27410) tests the enabled mask at `+8` of that block before every `EtxProducerLog` | logs the arguments at Debug and answers success without writing the block, so nothing is ever enabled and `EtxProducerLog` is never reached. `EtxProducerUnregister` is called only from the runtime's teardown (0x82d22a1c), which no run has reached, and is still missing |
| `PsCamDeviceRequest(request)` | see below | camera transport |

Exports the title imports but has not called in any run (`play_1` to `play_12`
and the replays): `XamUserNuiGetUserIndex`, `XamUserNuiGetEnrollmentIndex`,
`XamUserNuiEnableBiometric`, `XamWriteBiometricData`, and of the `XamShowNui*UI`
family `XamShowNuiHardwareRequiredUI`, `XamShowNuiFriendsUI`,
`XamShowNuiControllerRequiredUI`, `XamShowNuiGamerCardUIForXUID`,
`XamShowNuiAchievementsUI`, `XamShowNuiMarketplaceUI` and
`XamShowNuiDirtyDiscErrorUI`. Called: `XamShowNuiGuideUI(0, 255)` (`play_7`,
log line 399834), `XamShowNuiTroubleshooterUI(255, 0, 0)` (`play_9`, line
358287), `XamShowNuiSigninUI(2, 255, 0)` (`play_10`, line 196296) and
`XamShowNuiDeviceSelectorUI` (`play_10`, `play_12`). `XamReadBiometricData` is
called once a profile is signed in (`play_11`, `play_12`, and a replay with the
profile) and answered as the table above says.

### The `XamShowNui*UI` family: the leading argument

The exports of the family, apart from the Troubleshooter and the
hardware-required export, have an argument in front of the user index that the
controller export they mirror does not, and the title's wrappers
(0x831af900-0x831af950, and 0x831af958 for the disc error) leave `r3`, where it
arrives, untouched. It is not a user index, since the user index follows it: it
is 0, 2, 11 or 14 where it has been seen (Guide 0; Signin 2; the device
selector 0, 2, 11 and 14), the Signin call site maps -1 to 0 for it, the Guide
and Signin call sites read it from a per-player record's +156 field, and the
disc error call sites pass 0. It is most likely the NUI tracking id of the
skeleton that drives the UI **[inference]**; xenia logs it and nothing uses it.
The Troubleshooter takes the user index first
(`XamShowNuiTroubleshooterUI(255, 0, 0)`). xenia declared the device selector,
achievements, marketplace and disc error exports without it, so their
arguments arrived one register early (the device selector was the one that
mattered: see its row above). The disc error's `(0, 255)` is named the same
way on the strength of that pattern alone.

Checked against the call sites and left as they were:

* `XamShowNuiSigninUI(tracking_id, user_index, flags)`: declared with the
  leading argument already; seen as `(2, 255, 0)`.
* `XamShowNuiGuideUI`: two arguments, `r3` the tracking id (0x82b5de6c,
  0x82b74a24) and `r4 = 255` from the wrapper; declared as two unknowns; seen
  as `(0, 255)` in `play_7`.
* `XamShowNuiTroubleshooterUI(255, 0, 0)` (0x82d2eb30): matches the
  declaration `(user_index, tracking_id, flags)`; seen as `(255, 0, 0)` in
  `play_9`.
* `XamShowNuiHardwareRequiredUI`: both call sites (0x82aaa8f8, 0x82b04334) pass
  `r3 = 1` and ignore the result, while xenia refuses any argument other than 0
  with `X_ERROR_INVALID_PARAMETER`, so it never reaches the troubleshooter
  dialog it would show. That guard comes from a decompile, not from a call
  site, and is not changed here: no run has called it, and correcting it would
  put xenia's blocking Troubleshooter message box up.

### `X_NUI_DEVICE_STATUS`

The 24-byte block `XamNuiGetDeviceStatus` fills (`src/xenia/kernel/xam/nui_state.h`)
is six big-endian dwords: `unk0`, `unk1`, `unk2`, `status` (+12), `unk4`,
`unk5`. xenia zeroes it and sets `status = 1` when a sensor is present. The
title's wrapper (0x831aefe0) discards the return value and returns only
`status`; its two callers test `status & 0x2` (0x82a5f8f0: takes an alternate
path through 0x82a5fd30 and returns without setting up NUI) and `status & 0x4`
(0x82b04324: `XamShowNuiHardwareRequiredUI(1)` unless the `NOCAMERA` setting is
present). No other field is read by this title. From xenia's notes on the xam
decompile (`xam_nui.cc:88-97`, `nui_state.h:40-51`): `unk1` and `unk2` receive
the NTSTATUS of xam's camera (`PsCamDeviceRequest`) and microphone-array
(`McaDeviceRequest`) probes, `status` is set to 0x20 when XStudio is active,
and one branch ors it with 0x40 or 0x44. Those three are what the notes
support; an earlier reading of them that listed "0x1, 0x4 and 0x40 elsewhere"
as observed values was a guess and has been dropped. The meaning of `unk0`,
`unk4`, `unk5` and of the status bits other than 0x2/0x4 is unknown.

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

xenia reports `kNuiTiltStatusOk` (0). The Kinect backend does know when a tilt
is in progress, and says so in the tilt status block's own flags word (see
below), but not here: bit 0x1 would make the title give up for the frame on
every poll of a move, and nothing in xenia knows when the motor has run out of
travel, which is all 0x2 could honestly say -- and 0x2 parks the engagement
machine in "check the sensor". Without a sensor the status is not written, so
the guest reads back whatever it put there, which is the zero it cleared the
stack slot to (0x82a5f850).

### The tilt status block

The 0x50 bytes `XamNuiCameraTiltGetStatus` fills
(`X_NUI_TILT_STATUS` in `src/xenia/kernel/xam/nui_messages.h`) are the only
place the NUI runtime's auto-tilt driver looks to find out where the camera is
actually pointing, and where the floor is. It does not trust the angle
`XamNuiCameraElevationGetAngle` reports; it reads two accelerometer longs back
out of this block instead. And it reads the block's tail, `+0x30..+0x4C`, as
the floor the title handed `XamNuiCameraRememberFloor`, which decides every
target it aims the motor at (see "The block's tail: the remembered floor"
below). An earlier reading of the runtime found only the two accelerometer
readers and concluded that nothing reads the tail; the runtime reads it at
more than a dozen places, listed below.

| offset | field | read at | use |
|---|---|---|---|
| +0x00 | `cb_size` | written by the caller (0x82d2dd28/0x82d2dd38) | always 0x50 |
| +0x04 | `signature` | written by the caller (0x82d2dd24/0x82d2dd34) | `'XtSs'` = 0x58745373 |
| +0x20..+0x2B | `accel_x/y/z` | 0x82d2d4c8, handed on to the runtime's float4 accelerometer helper 0x82d2c938 | the sensor's accelerometer |
| +0x24, +0x28 | `accel_y`, `accel_z` | 0x82d2dd44 and 0x82d2dd40, both `extsw` | `atan2(accel_z, accel_y)` |
| +0x2C | `status_flags` | 0x82d2dd90, and the public "is the motor moving" accessor 0x82d2c6d8 | `& 3` moving, `& 4` the driver returns 25, `& 8` it returns 31, `& 0x10` its tilt call searches again (0x82d2cdf0); the rest are unknown, and 0 is idle |
| +0x30..+0x3F | `floor_plane[4]` | as two doublewords at 0x82d2d584/0x82d2d588 (the frame path), and by address at 0x82d2c548, 0x82d2e1a4 and 0x82d2e648 (the player-extents routine 0x82d49940) | the remembered floor, exactly as `XamNuiCameraRememberFloor` received it: the unit normal's `a`, `b`, `c`, then `d`, the sensor's height above the floor in **millimetres** |
| +0x3C | `floor_plane[3]`, the floor's `d` | 0x82d2c71c (the target routine), 0x82d2ca9c (the search), 0x82d2ce9c (the start), 0x82d2defc (the poll), 0x82d2cbc4 (the 0x2B006 report, x 0.001) and 0x82d2da30 (the title's result, x 0.001) | zero means "no floor": a blind search and relative targets; anything else, absolute targets |
| +0x40 | `floor_flags` | 0x82d2cd20 | bit 0 makes the runtime's tilt call return 5 before it starts, **[inference]** "auto-tilt is off"; xenia writes 0 |
| +0x44..+0x4F | `floor_accel_x/y/z` | 0x82d2c4f4 and 0x82d2c514 (`atan2(+0x4C, +0x48)`), and by address at 0x82d2d5ac, 0x82d2e180 and 0x82d2e624 | the accelerometer at the moment the floor was remembered, in the encoding and scale of +0x20..+0x2B |

The measured elevation is
`atan2(block[+0x28], block[+0x24]) * 57.2957763671875` (the constant at
0x82018068, rounded through the 0.5 at 0x82001178 and an `fctiwz` at
0x82d2dd94). The driver compares that with the angle it last commanded and
stops moving the motor when the difference is at most the 2.0 it keeps at
0x82001168 (0x82d2df54-0x82d2df84 and 0x82d2e048-0x82d2e078); otherwise it
re-issues `XamNuiCameraElevationSetAngle` through the wrapper at 0x82d2c668,
which refuses anything beyond +-27 with `E_INVALIDARG` without calling xam;
its callers clamp first.

xenia therefore never blanks the block. It fills it one of two ways
(`src/xenia/kernel/xam/nui_tilt_status.h`), always keeping the caller's size
and signature:

* **From the sensor's measured accelerometer** (`NuiTiltStatusLegsFromGravity`)
  whenever the Kinect backend has a reading (see "Where the angle comes from"
  below): `accel_y = round(981 * -y)` and
  `accel_z = round(981 * kAccelerometerElevationSign * z)` for the host
  reading `(x, y, z)` in g, which points at the floor. The driver's `atan2`
  then yields the elevation xenia reports, to a fraction of a degree.
* **From the reported angle** (`NuiTiltStatusLegsForAngle`) otherwise -- no
  accelerometer, `--nui_accelerometer=false`, `--nui_tilt_override` set, or a
  replay: `accel_y = round(981 * cos(angle))`,
  `accel_z = round(981 * sin(angle))`.

Either way `accel_x = 0`: the gravity axis the title builds from the block
(below) does use it, but which way the guest counts a sideways roll is not
known, and zero leaves the axis upright across the sensor. Only the ratio of
the two legs reaches the driver's `atan2`, so the 981 is arbitrary: it is one
gravity in milli-g, large enough that rounding costs under a tenth of a degree,
and a level reading gives a block byte-identical to the one for an angle of 0.
The one thing that could be wrong is a sign, which the unit tests pin by
running the driver's own `atan2` over every angle in [-27, 27] for both fills,
and which the live run described below confirms against the depth image.

`status_flags` is `kNuiTiltBlockMoving` (`& 3`) while the Kinect backend has a
tilt request waiting for its tilt thread or a `NuiCameraElevationSetAngle` in
flight, and 0 otherwise, so the driver waits for a move instead of judging an
angle the head has not reached yet. The `& 4` and `& 8` bits are never set:
they make the driver return 25 and 31, and what those mean is not known, so
nothing in the block can tell the driver "cannot get there, stop asking".

**[inference]** Which leg is which, and what a non-zero `status_flags` means,
are read out of the driver's arithmetic rather than measured on a console:
`accel_y` is the cosine leg at +0x24 and `accel_z` the sine leg at +0x28
because that is what the driver's `atan2(block[+0x28], block[+0x24])` needs to
yield the elevation it then compares with its own command, and the flag values
above come from the constants the driver returns, not from a sensor that was
ever seen to set them. xenia sets only the `& 3` moving bits. The legs and
their sign were confirmed on the replay -- at the recording's own pitch the
join cues collapse and the player binds, at +27 it refuses every time (see
"Playing" and "Recording and replaying a session") -- and agree live with the
tracker's floor fit (below); the flag values remain inferred. So does the
tail's layout: no console has been seen to fill it, and it is read off the
runtime's use of it, which is consistent at every read site in the table.

Blanking the block was worth a round of its own: it made the measured angle
`atan2(0, 0) = 0` whatever the sensor did, so the driver could never settle at
a non-zero target. Kinect Adventures commanded the motor nine times in a 150 s
replay - five of them the clamped 27 - and put up the "PRESS (X) ... TO LAUNCH
THE KINECT TUNER, OR (Y) TO DISABLE AUTO-TILT" hint; on a console the motor
would have been driven into its end stop again and again. That hint box is a
periodic hint and not an indicator of the driver looping, so it reappears in
runs made after the fix: do not read it either way.

#### The block's tail: the remembered floor

The driver keeps the floor in xam. On every poll that finds the motor still
it checks the floor plane its tracker has fitted (0x82d2cae8), and when the
plane is within 10 degrees of the block's gravity (the cosine at 0x82018078,
tested at 0x82d2c9e8) and the driver is either searching or the floor has
held steady for 60 frames, it hands the plane to `XamNuiCameraRememberFloor`
-- 700-2,500 times a session. Everything that needs the floor afterwards reads
it out of the block's tail, which a console's xam presumably fills with it
**[inference]**: no console capture of the tail exists. xenia used to leave
the tail zero, which to the driver means that no floor was ever remembered.
Now `XamNuiCameraRememberFloor` keeps the plane with the accelerometer legs
the block carries at that moment (`NuiState::RememberFloor`, the same
computation as `+0x20..+0x28`), and `XamNuiCameraTiltGetStatus` writes both
into the tail after the fill (`FillNuiTiltStatusFloor`): the plane as it was
received, `d` in millimetres, a flags word of 0, and the legs. Before the
title's first `XamNuiCameraRememberFloor`, and for a plane whose `d` is not a
finite positive number, the tail stays zero.

Every tilt target comes from one routine, 0x82d2c6f8, and it branches on the
tail's `d` (0x82d2c71c):

* **With a floor**, the target is absolute:
  `floor(atan((margin + H - d) / 2200) * 180 / pi - 22.3654 + 0.5)`, clamped
  to +-27. That puts the top of the view -- 22.3654 degrees above the axis
  (0x82018064), the runtime's half vertical field of view, `atan(240 / 583.3)`
  -- on the head of a player `H` = 1800 mm tall (0x82018070) standing 2200 mm
  away (1/2200 at 0x8201806c), with `margin` millimetres to spare above the
  head. `H` can come from the console's `XCONFIG_CONSOLE_NUI` setting, which
  xenia does not have (its xconfig has no such field, so the read leaves the
  runtime's zeroed buffer as it was), so it is always 1800. The margin comes
  from the title's request: 0 for the start-up target, and 150 mm for every
  request seen on the replays after the change -- each command from the
  title's own thread, the one after the Kinect Guide included, equals the
  150 mm column at the tail's `d` (-6 and -5 at `d` = 1271-1287 mm, where
  300 mm would give -2). 0, 150 and 300 mm are the three entries of the
  runtime's margin table at 0x8381e324; no request was seen to use 300. The
  search is skipped (0x82d2ca9c): a request with flag 8 is aimed by the
  formula at once (0x82d2ce30-0x82d2ce80) and then goes to state 6, and any
  other goes straight to its framing (0x82d2ce9c).
* **Without a floor** (`d` = 0), the driver searches blind -- -25 (0x82d2cac8),
  then steps of +10 to -17, -7, +3, +13 and +23 for as long as the measured
  angle is below 0 -- and then adds a **relative** offset,
  `target += round(atan2(margin, 2200))`: +4 for 150 mm and +8 for 300 mm. The
  base it adds to is reset to 0 on every poll that has the block's moving bit
  0x2 set (0x82d2cb60), so after any move the next request searches again from
  -25; while nothing moves, as on a replay, the steps pile up instead.

| sensor height `d` | margin 0 | 150 mm | 300 mm |
|---|---|---|---|
| 1400 mm | -12 | -8 | -5 |
| 1360 mm | -11 | -7 | -4 |
| 1238 mm | -8 | -4 | -1 |
| 1000 mm | -2 | +1 | +4 |

`d` has to be millimetres, as the title handed it over: the same floor in
metres, 1.36, would give +17, +19 and +21. The unit tests pin the tail's bytes
and run the driver's formula over them (`nui_tilt_status_test.cc`).

Not every command is a target from 0x82d2c6f8. With a player in view the
framing aims the tracked head about 22.8 degrees above the axis
(0x82d2e300-0x82d2e518), and a head cut off at the top of the view makes it
command the measured angle plus 34.2, truncated (`fctiwz`) and at most 27
(0x82d2e284-0x82d2e2fc). That rule acts only while the measured angle is below
27 (0x82d2e290), and at most five times per request: the request's start sets
a step counter at T+0x58 to 5 (0x82d2cef0), and the rule tests it (0x82d2e2a0)
and takes one off each time (0x82d2e2f0).

The replays show the change (2026-09-29, `person_walk.xdepth` with
`--nui_tilt_override=-12` for 180 s and `user_record_1.xdepth` with `-9` for
200 s, on the builds just before and just after it):

| run | commands |
|---|---|
| `person_walk.xdepth`, before | -25, 0, +4, +12, +22 x5 |
| the same, after | -25, +22 x3, -5, -7 |
| `user_record_1.xdepth`, before | -25, 0, +4, +12 after the guide, +20 after the second |
| the same, after | -25, -7, -6 after the guide, -6, -5 |

Before, the start-up 0 and the +4, +12 and +20 are the no-floor branch's
steps piling up on a base that nothing resets on a replay. After, the first
`XamNuiCameraRememberFloor` (`d` = 1200-1426 mm) comes right after the
start-up -25 and the driver never searches again. The start-up target is
within 2 degrees of the pinned angle on both recordings and is not
commanded. On the user's recording every later command equals the formula's
150 mm column at the tail's `d`, except a single +25 in one of the two runs
made. On `person_walk.xdepth` the -5 and -7 are the framing's aim at the
head. The +22 there and that +25 are the cut-at-top rule, -12 + 34.2 and
-9 + 34.2: they repeat because the pinned angle never lets the head arrive,
up to the rule's five steps per request, and they appear before the change
too (+22 x5, and +25 x5 in an earlier run, the five steps each time).

The tail feeds three more things. The frame path, when the tracker has no
floor in view and `NuiInitialize` was given flag 0x800 (this title passes
0x849), turns the remembered plane from the remembered accelerometer
(`+0x44`) to the current one (`+0x20`) and publishes it as the frame's floor
clip plane (0x82d2d540, 0x82d231c8-0x82d2320c) **[inference for the vector
arithmetic]**, so a frame without a floor in view need no longer carry
`(0, 0, 0, 0)`. The framing's player-extents routine 0x82d49940 takes the
plane as the floor it measures the player against. And the 0x2B006 status
report and the result the title gets back carry `d / 1000`.

Nothing checks that the pair still describes the room. The title remembers
the floor again whenever it can see one, so the pair follows the sensor, and
a head tilted by the motor or by hand is what the rotation above is for. If
the stand were moved -- raised, lowered, or set down at a slant -- while no
floor was in view, the tail would go on describing the old place until the
tracker fitted a floor again: the driver would aim for a floor at the old
height and the frame path would publish a floor where there is none. A
console presumably makes the driver search again after such a move (the
`& 0x10` bit of `status_flags`, +0x2C); xenia has nothing that notices one.

#### The block's second consumer: the skeleton frame's gravity vector

The auto-tilt driver is not the only thing that reads this block, and the other
reader matters much more to whether a title accepts a player.

`0x82d2d460` turns the same three accelerometer longs into
`normalize(-accel_x, accel_y, accel_z)` and the frame-processing path writes it
into every published skeleton frame as `vNormalToGravity` (`frame+32`,
`0x82d23234`) -- the message 0x2B002 field this document lists as
"normal-to-gravity". Kinect Adventures' own join classifier (`0x82b716b0`)
measures its body- and head-offset cues *perpendicular to that vector* (see
"Playing", under Running). So the angle xenia reports does not merely tell the
runtime where to stop the motor: it defines which way is down for the title's
skeleton geometry.

For a real sensor that is exactly right once the angle is the measured one: the
gravity vector then comes from the sensor's own accelerometer, so it matches the
depth image whether or not the motor went where it was told -- and on the
development sensor it never did (see "Where the angle comes from"). With the
requested-angle model it is right only while the motor obeys. For a
**replay** it is a trap: the recorded depth frames carry the pitch the sensor
physically had when they were recorded and cannot follow a motor, while the
replay backend answers "where are you?" with the angle the title last commanded
(`replay_nui_system.cc:312-325`). A recording is therefore faithful only while
the replayed tilt matches the pitch it was made at, and
`--nui_tilt_override=<deg>` is how to hold it there. See "Recording and
replaying a session".

One consequence of setting the override, worth knowing before it surprises
anybody: with the reported angle pinned, the runtime's auto-tilt driver never
sees its command obeyed, so it keeps re-issuing
`XamNuiCameraElevationSetAngle` (8-9 commands in 180 s at -12, 9 on
2026-09-29, 5 at +27, 6 with no override, measured before xenia handed the
remembered floor back; with it,
6 in 180 s at -12, three of them the framing's repeated +22; see "The block's
tail: the remembered floor"). That is harmless on a replay, where the backend
only records the requests. The override is a replay and diagnostic tool and
should never be set for a live sensor, where it would pin the axis while the
motor moves.

#### Where the angle comes from: the sensor's accelerometer

With a real sensor, the angle xenia reports and the block's accelerometer come
from the sensor's own accelerometer, which sits in the head the motor moves.
They say where the head really points, measured against gravity like the
elevation the title sets, rather than where it was last told to go.

* **The source.** `Kinect10.dll` has no flat entry point for the
  accelerometer; the 1.8 runtime offers it only as a method of the per-sensor
  interface. The Kinect backend resolves `NuiCreateSensorByIndex` as an
  optional ninth export, declares the interface's table up to the
  accelerometer's slot (`ISensor` in `src/xenia/nui/kinect/kinect_api.h`, slot
  33), and uses it only when the runtime also exports `NuiCreateDepthFilter`,
  whose methods the interface lays out after the accelerometer, so the table
  is known to reach that far. Before the first read it asks two questions with
  known answers, the instance index (0) and the flags the flat `NuiInitialize`
  gave the sensor (0x20), which catch a separate, uninitialised instance and a
  table whose slot 27 answers something else. The accelerometer's neighbour is
  the slot that switches the infrared emitter off. Without the export, or when
  either answer is wrong, one line says so and the requested-angle model below
  stays for the session.
* **Its own thread.** Everything the tilt motor does runs on `NUI Kinect
  Tilt`. The depth pump starts it on the title's first tilt call -- the first
  `XamNuiCameraTiltGetStatus`, `XamNuiCameraElevationGetAngle`,
  `XamNuiCameraElevationSetAngle` or `XamNuiCameraRememberFloor` to find a
  sensor present -- once the sensor is ready and depth is flowing, says so
  once at Info (`NUI: tilt thread started on the title's first tilt call`),
  and starts it again each time the sensor opens after that. A title that
  makes no tilt call, which is any title but a Kinect one, never has the
  motor or the accelerometer touched; the depth preview overlay, which shows
  the angle, counts as a tilt call. The calls only ask, because they run on
  the title's threads: starting the thread, like watching it, is the pump's.
  Until the first reading they are answered as without an accelerometer
  (below), from the angle read at open: Kinect Adventures' first status
  poll, just before its first command (-25), gets a block made from that
  angle, and the first reading follows once the thread has applied the
  command. The pump makes no motor call after the one
  `NuiCameraElevationGetAngle` at open. The thread applies the title's tilt
  requests as they come -- it looks every 50 ms, and a command blocks it, not
  the depth frames, for the second or so the motor takes -- and reads the
  accelerometer every 250 ms. A reading points at the floor in g on the
  sensor's axes -- y up, z the way it looks, so level is (0, -1, 0) -- and the
  elevation is `atan2(-z, -y)`, positive for "look up"
  (`kAccelerometerElevationSign` in
  `src/xenia/nui/nui_accelerometer.h` is the one sign). A reading that is not
  about one gravity pulling toward the sensor's underside is ignored. The
  whole-degree angle reported is held until the measurement is 0.75 degrees
  away from it, so a head resting near a half degree does not flicker. The
  first reading is logged at Info
  (`NUI: the Kinect accelerometer reads (x, y, z) g, an elevation of N ...`),
  and every whole degree of travel after it at Debug.
* **What wins.** `--nui_tilt_override` first, then the measured angle, then the
  angle the motor last accepted (or the one `NuiCameraElevationGetAngle`
  returned when the sensor opened). The block follows the same order: the
  measured vector, else the angle. The replay backend has no accelerometer and
  keeps answering with the angle the title asked for.
* **The hang guard.** The one `NuiCameraElevationGetAngle` per session stays,
  because a second has been seen to block in the motor driver for good, and the
  motor commands and accelerometer reads go to the same device. So every call
  the tilt thread makes into the sensor carries a due time -- 10 s for a motor
  command, which blocks for a second or so by design and has been seen past
  3 s beside the pump's frame fetches, 2 s for a read -- and the pump, which
  never waits for it, takes over a call that is overdue. A command slower than
  2 s is logged at Info with its duration, and should a call the pump gave up
  on ever come back, one Warning says so with its duration. The
  Warning `NUI: <call> has not returned within <N> ms. The Kinect tilt thread
  is left inside it ...` means: the tilt thread is left inside the driver and
  makes no other call; tilt requests are refused from then on, the
  accelerometer is no longer read, and the angle reported is the last one the
  motor accepted; the depth stream keeps running while it can, but when the
  sensor session ends the runtime is neither shut down nor initialised again
  and the device goes to error, so the sensor stays claimed until it is
  unplugged and plugged back in; and `Kinect10.dll`, the backend's events and
  the backend object itself are all kept alive. Closing the sensor gives up on
  the tilt thread the same way, with the same consequences, when a call is
  still in flight 3 s after the close asked it to stop
  (`NUI: <call> did not return within 3000 ms of the sensor closing. ...`) or
  when a thread taken over between calls still has not left a second later
  (`NUI: the Kinect tilt thread would not stop. ...`).
* **The switch.** `--nui_accelerometer=false` means no accelerometer, not no
  tilt thread: the thread still runs and applies tilt requests, but never asks
  for the sensor's interface -- no `NuiCreateSensorByIndex` -- and leaves the
  requested-angle model: every question is answered with the angle the motor
  last accepted, and the block is synthesised from it. It is read each time
  the thread starts, and is the thing to reach for if an accelerometer read is
  the call the Warning above names.
* **The tilt loop.** A measured block settles the runtime's auto-tilt driver
  only when the head really is within 2 degrees of its target. The block's
  moving bits keep the driver waiting while a move is in progress, and the
  backend drops a repeat of the target it last gave the motor for 3 s after
  that command returned (`TiltRequestGate`), reporting a refused command at
  most once in that window.

**Live, on the development sensor** (runs `t9elive` and `t9eliveoff`, 150 s
each with nobody in view, 2026-09-27):

* **The sign is right.** The first reading was (-0.027, -0.943, 0.343) g, an
  elevation of -20.0 degrees, and in the run with the accelerometer off the
  runtime's own `NuiCameraElevationGetAngle` said -20 at open.
* **The measured angle agrees with the depth image.** The tracker fitted the
  floor six times (it had locked on to something in the room), putting the head
  16.8-20.7 degrees down, mean 18.9. Against the reported -20 that is within 3
  degrees in five fits and 3.2 in the sixth; the elevation of a fitted floor
  `(a, b, c, d)` is `atan2(c, b)`. With `--nui_accelerometer=false` the one fit,
  -20.2, sat 13.2 degrees from the reported -7.
* **The motor never moved.** The title swept it through -25, -17, -7, +3, +13,
  +23 and back again -- 26 commands with the accelerometer read, 13 without it,
  every one accepted -- yet the accelerometer never moved by a degree and the
  floor fit stayed 16.8-20.7 degrees down throughout, including after the +23.
  The earlier live sessions' floor fit showed the same thing (it sat
  at about 8.5 degrees down while the reported angle followed the commands up to
  +27): the requested-angle model reported angles the head never reached, and
  the measured one does not. The standalone motor test later reproduced this
  with no xenia in the loop (open question 12).
* **No call hung**, including reads made while a `SetAngle` was in flight.
* **Moving the motor commands off the depth pump removed the stall.** When the
  pump made them, nearly every command cost a second of 2-7 frames. From the
  tilt thread:
  * `t9elive2` and `t9elive2off` (the host's audio had failed, so the title
    stopped after its first two commands): -25 and 0 took 1417 and 906 ms,
    the depth feed ran at 30.2 frames per second through the ten seconds after
    each and never below 29 in any second, and with `--nui_accelerometer=false`
    the same two commands were applied with no interface opened.
  * `t9elive3`: the first command, -25, had not returned after 3 s, the due
    time a command had then, and the tilt thread was given up on. The depth
    feed never dropped below 29 frames in any second even so; the command was
    given 10 s from then on.
  * `t9elive4`, the full sweep with the 10 s due time: 35 commands, every one
    applied from the tilt thread in 805-1008 ms, none slow, none given up on,
    and 30.1-30.3 frames per second in the ten seconds after each of them
    against 30.1 in a quiet ten.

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

## Guest object types: the Ob layer

A title can define kernel object types of its own. An `X_OBJECT_TYPE`
(`src/xenia/kernel/kernel.h`, 0x1C bytes) is a table of guest procedures --
`allocate_proc` at +0, `free_proc` at +4, `close_proc` at +8, `delete_proc`
at +0xC -- and a pool tag at +0x18. `ObCreateObject(type, attributes, size,
&object)` allocates the object through `allocate_proc` and puts an
`X_OBJECT_HEADER` (`src/xenia/kernel/xobject.h`, 0x10 bytes: pointer count,
handle count, `object_type_ptr` at +8, flags) in front of it.
`ObOpenObjectByPointer` hands out a handle to the object,
`ObReferenceObjectByHandle(handle, type, &object)` checks the handle's
object against the type the caller names, and `NtClose` closes the handle.
On the console the kernel runs the type's procedures along the way:
`close_proc(object, handle_count)` on every close, with the object's handle
count as it stood before the close (so 1 means "this was the last handle"),
and `delete_proc(object)` followed by `free_proc` when the last pointer
reference goes.

**What xenia does.** xenia keeps a host-side `XObject` for every object a
title holds a handle to, with a type of xenia's own. A guest object whose
body starts with a dispatch header is wrapped on first use by
`XObject::GetNativeObject`, which records the object's guest address on the
wrapper and stashes the wrapper's handle in the object's dispatch header.
On top of that, `xboxkrnl_ob.cc` handles a *title-defined* type: one whose
header names a readable `X_OBJECT_TYPE` that lies outside the block of ten
types xenia itself keeps in the kernel's guest globals (`ExThreadObjectType`
to `ObSymbolicLinkObjectType`) and that has an `allocate_proc`, as every
type `ObCreateObject` can create objects of must. The last test is also what
tells a header xenia allocated itself (`XObject::CreateNative`, whose
private type is zero-filled) from one a title's `ObCreateObject` wrote. The
decisions are plain functions in
`src/xenia/kernel/xboxkrnl/guest_object_type.{h,cc}`, tested in the kernel
suite.

- **Allocate:** `ObCreateObject` runs `allocate_proc`, as it always has.
- **Reference:** when xenia's own type for the object is not the caller's,
  `ObReferenceObjectByHandle` reads the object's own header and accepts the
  reference when that header names the caller's type (a Debug line,
  `ObReferenceObjectByHandle(<handle>): object <address> is of type <type> by
  its own header`). Anything else keeps its old answer.
- **Close:** `NtClose` (and XAM's `CloseHandle` and `XamTaskCloseHandle`,
  which close through it) runs `close_proc(object, count)` on the calling
  guest thread with no kernel lock held, on every close from a guest
  thread, with the handle's reference count before the close, and then
  releases the handle (a Debug line, `NtClose(<handle>): close procedure
  <proc>(<object>, <count>) of type <type>`). A close from a host thread
  has no guest thread to run the procedure on, so it skips it (a Debug
  line, `NtClose(<handle>) on a host thread: close procedure <proc> of type
  <type> is not run`) but releases the handle and sees to the dispatch
  header just the same (see "After the last handle" below); none does
  today, since xenia's own two callers of `NtClose` are exports that run
  on the title's threads. A `close_proc` that is not guest code -- not
  aligned, not readable, or outside every loaded module's code -- is not
  called and is reported once at Warning, since a header read in front of
  an object `ObCreateObject` did not make can name anything.
- **Open:** `ObOpenObjectByPointer` hands the wrapper's own handle to the
  title on the first open of such an object, whoever made the wrapper, and
  takes a reference of its own only on later opens (the wrapper records
  that its handle has been handed out, and savestates carry that), so the
  title's `NtClose` brings the count to zero.
- **After the last handle:** the object's dispatch header still names the
  closed handle, and xenia can give a freed handle slot to the very next
  object it creates. So, under the same lock as the release, the header is
  pointed at a handle the object still has, left alone when that slot
  already belongs to a new wrapper of the same object, or otherwise given
  back an empty wait list, and the next kernel call on the object wraps it
  afresh.
- **Delete:** not run (see "Known limitations").

Every other object -- xenia's own events, semaphores, mutants, threads,
files, and every object with no header xenia can read -- is referenced,
opened and closed exactly as before, with one correction: the wrapper
`GetNativeObject` makes for an event, mutant or semaphore in guest memory
now carries the object's guest address. So a host-typed
`ObReferenceObjectByHandle` of it returns that address, and the matching
`ObDereferenceObject` finds the wrapper and releases its reference; before,
the reference returned 0 and the dereference logged `Null native ptr in
ObDereferenceObject!`.

**Why it matters beyond one title.** A title's runtime can keep state that
only its own close procedure restores. Before this, a single open-close cycle
of such an object disabled it for the rest of the process: the state the
close should have reset stayed set, and nothing in the log said so, because
`NtClose` answered success.

**The worked example: the NUI image streams.** The NUI runtime linked into
Kinect Adventures creates its stream objects with its own type at
`0x8381E234` (pool tag `Nuio`: `allocate_proc 0x82D29DB0`, `free_proc
0x82D29DB8`, `close_proc 0x82D2AB00`, `delete_proc 0`); xenia wraps each as
an event, because the stream object begins with a synchronisation event the
runtime signals when it parks a frame. `NuiImageStreamOpen` hands the title a
handle with `ObOpenObjectByPointer`; `NuiImageStreamGetNextFrame`
(0x82d29f88) and `NuiImageStreamReleaseFrame` (0x82d2a298) begin with
`ObReferenceObjectByHandle(handle, 0x8381E234, &object)` (0x82d29fd4,
0x82d2a2dc); and the title closes a stream with `NtClose`. The close
procedure keeps the object in `r26` (`mr r26, r3` at 0x82d2ab0c) and its
second argument in `r31` (0x82d2ab10), returns at once unless the process is
a title and that argument is exactly 1 (`cmplwi cr6, r31, 1` at
0x82d2ab20), finds the object among the runtime's stream slots (0x82d2ab50),
drains its request queue and calls the stream teardown in mode 0
(0x82d2ac8c), the only code that puts the stream's slot count `[obj+24]`
back to its idle 2 (320x240 stream) or 3 (80x60 stream) and re-allocates the
idle ring. Before this change xenia rejected every one of those references
with `STATUS_OBJECT_TYPE_MISMATCH` (1,654 of 1,654 in one 200-second
replay), so no frame was ever fetched or released, and never ran the close
procedure, so the first close of the UI's two streams left their slot
counts at 3 and 4 and every later open answered `0x83010003` ("already
open"). With it, the same replay references the two streams 3,942 times,
every one accepted by the object's own header, runs the close procedure ten
times -- five closes of each stream, every one with a count of 1 -- and each
close puts the slot counts back to 2 and 3.

The title's main thread does not wait on the stream event as a result. The
runtime replaces the caller's wait only when it is infinite or above 8,000
ms (0x82d2a028-0x82d2a034), and the UI asks with 0 ms (`li r4, 0` at
0x82a54060), so each tick is a poll. On the replay the main thread ticks at
the rate the runtime publishes frames whether the streams are open or not
(20 to 29 a second, with the publisher: one closed window measured 248
ticks against 234 publishes in 8.4 s), no probe interval of about 220 ms
passed without a tick when the since-retired probe measured the `t9a2b`
replay, and every poll found a parked frame.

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
`request`, `status` and `bytes` as the three arguments and the frame bytes,
its sequence number and its timestamp already in guest memory when the call
is made.

### Request codes

| code | who | block | meaning (what the runtime does with the answer) |
|---|---|---|---|
| 0 | probe 0x82d24030 from the worker every 30 ms, **and re-probes from the completion routines** (0x82d24528 depth-failure, 0x82d24a48 colour, 0x82d242f4 stop) | `{0, out state}` | `arg0` = device state: 1 not present (keep polling), 2 ready, 3/5 present but unusable, 4 present and needing configuration, 6/7 send code 2 and retry. **4 and 2 are a sequence, not alternatives** - see below. |
| 27 | configuration step 1 | `{27, ...}` with `+28` = 1 plus 2 when the flags have 0x40 | enable streams: bit 0 depth, bit 1 640x480 colour |
| 35 | exposure manager 0x82d283f0 / 0x82d28d28 (async, completion 0x82d28ad0) | 92-byte block at `g+2484` copied from the per-stream settings (`g+1804 + 388*i`: `+4` = 2 for 640x480 else 1, `+32/+36` 0x1999, `+40/+44` 0xCCCC, `+48..+56` 0x10000, 16.16 fixed point; `+40` negated before sending); completion reads `+24` back as a byte counter; the block as observed is quoted below the table | colour auto-exposure control; not needed for depth |
| 36 | exposure manager, synchronously (submit helper 0x82d20e68): 0x82d28508 for stream `i`, issued by the getters at 0x82d28974, 0x82d28ff4, 0x82d29074, 0x82d290a8 and 0x82d290dc whenever the value they want is not cached, and 0x82d28844 (inside 0x82d286c8) | 144 bytes on the sender's stack with only `+0 = 36` and `+20 = 0` set (the submit helper installs completion 0x82d20e40 there); the answer is the 92-byte code-35 payload at `block+28` (`NuiCameraGetExposureRequest` and `NuiCameraExposure`, `nui_camera_request.h`) | the exposure read-back. 0x82d28508 copies the low nibble of `+28` into the four "cached" bits of `[g+1712 + 388*i]` and `[g+1804 + 388*i]` and `+76..+88` into `+48..+60` of both (bits 1-3 mark `+48..+56`, bit 0 marks `+60`; 16.16 fixed point); 0x82d28844 reads the single word at `+92`. A failure sets no state: every getter asks again and hands its caller `0x8007048F`, which the title itself sees at 0x82a58b40 and 0x82a84020. xenia (`NuiCamera::HandleGetExposure`) answers with the payload the title's own code-35 block sends, all four cache bits set: `+28 = 0x8000000F`, `+32 = 2`, `+36..+56 = 0` (the title sends 1 and 2 at `+52`/`+56`, which neither reader uses), `+60/+64 = 0x1999`, `+68/+72 = 0xCCCC`, `+76..+88 = 0x00010000` (1.0; the title sends 0 at `+88`, which would read back as no exposure at all), `+92 = 0`, and `X_STATUS_SUCCESS`; without a device it gets `X_STATUS_DEVICE_NOT_CONNECTED` like every other non-zero code |
| 13 | 0x82d23e78 | `{13, out}`; `+4` byte major, `+5` byte minor | firmware version: major >= 5 and minor >= 1 selects code 14, else code 11 |
| 24 | 0x82d23e78 | `{24, 1, buffer (`g+8760`), 8192}` | fill an 8192-entry u16 table with **the depth in millimetres each raw value stands for**. The skeletal tracker reads it with an unsigned halfword load (0x82d4f0b4) and uses the entry as its metric depth, with no scaling of any kind; 0 is "no reading" and anything above 3999 becomes the sentinel 8000. The kernel fills it from `xe::nui::LutDepthTableEntry`; on failure the runtime keeps the identity ramp it pre-filled, which is what a camera whose raw value already is a depth would want. xenia calls this request `kNuiCameraRequestGetRawToDepthTable` and logs it as `get raw-to-depth table` (`nui_camera_request.h`, `NuiCamera::HandleGetRawToDepthTable`); it is the table the title's shaders call `g_SamplerShiftToDepth`, and it is not the depth calibration of codes 11/14 |
| 33 | 0x82d23e78 | `{33, ..., +28 = 1}` | issued after 24, before 13 (mode select) |
| 11 | 0x82d23658 (old firmware) | ~4.1 KB: `+8..+112` thirteen doubles, `+112` 2048 u16 entries, `+4212` u16 | depth calibration as a table; see "Calibration" |
| 14 | 0x82d23880 (new firmware) | ~4.4 KB: doubles at `+4232`, `+4240`, `+4256`, `+4264`, u16 at `+4248`, `+4250`; registration integers at `+12..+28`, `+76`, `+84`, `+96..+120` (0x82d23a9c..0x82d23c80) | depth calibration as parameters; see "Calibration" |
| 25 | 0x82d20d28 | 64 bytes, `+4..+56` fourteen u32, in microseconds | timing parameters, multiplied by 50 into `g+1160..g+1212` in order (0x82d20d90-0x82d20e34). **Only `+36` (`g+1192`) is ever tested**, and a zero there skips the tail of the state-4 configuration and with it code 15 (0x82d24118), the whole body of the per-frame graphics callback (0x82d259e0), the exposure scheduler (0x82d21580) and a branch of the colour completion (0x82d24b38). The kernel answers `+36` with 33,333 - one 30 Hz frame, x50 = 1,666,650 ticks, the runtime's own hard-coded modulus at 0x82d241f0 - and zero everywhere else: on those four paths every division is by a constant (10, 50, or that 1,666,666), so no other value is a divisor, a modulus or a loop count. `+20` and `+40` are read nowhere; `+4` and `+24` head two four-value groups, one per stream, that the scheduler walks in its two passes. |
| 15 | 0x82d21440 (async, completion 0x82d213a8) | 44 bytes `{15, .., +16 ctx, +20 completion, +24 u16, +28 u32, +32 u16, +36 u32, +40 u16}`; `+28` is code-25 `+4` and `+36` is code-25 `+24`, each multiplied by 50 and divided by 50 again (0x82d214c4-0x82d214d4), so both are zero as long as the kernel answers only code-25 `+36`. `+24` is 2 from the configuration | set timing; last step of the state-4 configuration (0x82d24268) and also sent by the exposure scheduler (0x82d21f38). Nothing acts on the values; the kernel completes it asynchronously, which is what clears the runtime's "a timing change is in flight" flag `g+1452` |
| 5 | 0x82d20fd0 (depth), 0x82d21298 (colour), re-queued from the completion routines | header above with `image_type`, `buffer`, `length`; `+40` points at `request+64`, where the frame's 16-byte result goes: `+64 u32` sequence number, `+68 u32` the kernel does not write, `+72 u64` timestamp; `+92` buffer again, `+96` offset of the slot in the ring. The block is 8 bytes into a 128-byte descriptor (see "Buffers and rings") | **queue a frame buffer.** Return STATUS_PENDING; when a frame has been written into `buffer`, write its sequence number to `request+64` and its timestamp to `request+72`, and call `completion(request, 0, bytes)`. The frame processing (0x82d22ef0) makes `+64` the skeleton frame's `dwFrameNumber` and `+72` its `liTimeStamp` (0x82d2324c-0x82d2325c), and the image frames take their timestamps from the same word. xenia writes the guest's uptime in **milliseconds**, big-endian and never 0, into depth and colour frames alike, and leaves `+68` as the runtime left it (`WriteNuiCameraFrameResult`, `nui_camera_request.h`); it checks that the 80 bytes through the timestamp are writable when the request is queued, and the 16-byte result area (and the frame buffer) again when a frame is delivered. The unit is inferred from what the title does with it, and a stamp that never changes keeps the avatar's limbs still (see "The avatar"). `bytes` must be 0x96000 (640x480x16-bit) or 0x67200 (640x480 packed 11-bit, which the runtime then asks the kernel to unpack with code 30); any other size is recorded as STATUS_INVALID_BUFFER_SIZE. A negative status makes the runtime re-probe with code 0. |
| 30 | 0x82d24598 | `{30, buffer, 0x67200, buffer, &out}` with `out = 0x96000` | unpack a packed 11-bit frame in place; success and `out == 0x96000` clears the packed flag |
| 2 | 0x82d242c8 | ~0x30 bytes | stop after device states 6/7 |
| anything else | no run has produced one | -- | answered `X_STATUS_NOT_SUPPORTED` (0xC00000BB) with a device present, and `X_STATUS_DEVICE_NOT_CONNECTED` without one like every other non-zero code. Not `DEVICE_NOT_CONNECTED` while a device is there: the runtime maps that status to "camera went away" (above), so a request code xenia has not learned yet would tell the runtime its sensor had vanished. |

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
8192-entry lookup table whose data pointer sits at `g+8760` and whose texture
header at `g+8764` is bound to sampler 3 -- the **code-24 raw-to-depth table**,
and the table the title's own shaders call `g_SamplerShiftToDepth`
(`ShadePixelUpfilter` and `ShadePixelDepthOnly` are the only two that declare
it; the sampler assignment is read out of the image's CTABs). It is **not**
`g+8648`, which the title declares as `g_SensorDepthToRegistrationXShift` on
the colour-registration path; an earlier reading of this document had the two
slots' names the other way round. So a raw value is a **table index below
8192**: the sensor's raw disparity ("shift"), which is 11 bits (0..2047) on a
Kinect. The packed 11-bit frame size (0x67200 = 640 x 480 x 11 / 8) confirms 11
significant bits per pixel. How the 11 bits sit inside the 16-bit slot
(low-aligned, or shifted) has not been observed; the table lookup makes
low-aligned the natural reading, and the runtime's own remap loop indexes the
table with the raw value itself, so xenia writes the index low-aligned
(`xe::nui::kLutIndexSlotShift`). Orientation is row-major 640x480 (the texture
width is 307,200 texels of 4 pixels).

**Left to right: the guest gets each row reversed.** The host holds a depth
frame (`xe::nui::DepthFrame`) in the orientation the Kinect for Windows runtime
delivers its 640x480 depth in, and that is what the recordings hold and what
the depth preview overlay draws. The title's runtime expects the other one, so
the frame feed writes the conversion of the pixel at column `c` of a row to
column `639 - c` of the same row (`mirror_columns` in
`xe::nui::ConvertDepthFrame`, passed by `NuiCamera::FeedDepthFrame`, which is
the only place the guest is given depth). What showed it was the first live
session on a sensor whose motor works (`play_6`): fed the rows unreversed, the
title's hand cursor moved against the hand on X while Y was right, and the raft
game answered jumps but not a sideways lean. The cursor is `hand.x - hip.x +
0.5` in the title (`0x82a67a38`), the lean is the torso's X and the jump is Y,
so all three are the runtime's skeleton X and Y, and one orientation explains
them together. The guide overlay's cursor (`MapNuiGuideHand`) grows with
skeleton X in the same sense as the title's own, so the same change corrects
it and its mapping is unchanged. Host frames are untouched, so the recordings
stay valid and a replay is mirrored on its way to the guest like a live sensor.
The choice is one argument at the call in `FeedDepthFrame`. A replay can only
show that the cursor still appears and where it sits; that it now follows the
hand is what a live sensor confirms.

The ring is also bound as a `k_16_16_16_16` texture whose format word
(0x1A22005A) has endianness 1 = 8-in-16, i.e. the GPU byte-swaps every
halfword on its way in, so the ring holds **big-endian** 16-bit values;
xenia writes it with `xe::copy_and_swap_16_aligned`
(`kRingIsBigEndian` in `src/xenia/kernel/xam/nui_camera.cc`). That fetch
constant also has `sign = kUnsigned` and `num_format = 1`, so a raw value
reaches the shader as a plain integer 0..65535 with no player-index field in
it; ST adds the player index downstream.

**Two of the three 8192-entry lookup textures are fetched as *signed*
integers, and the third is not.** The two registration tables (`g+8652`,
`g+8708`) are created with format word 0x1A22AA58, whose four sign fields are
all `kSigned`; the raw-to-depth table the code-24 answer fills (`g+8764`) is
created with 0x1A220058, whose sign fields are zero, i.e. **unsigned** -- which
is what the tracker's own unsigned `lhzx` load of the same table expects. So an
entry of the *registration* pair arrives at the shader as a value in
-32768..32767: **32767 is the ceiling there, not 65535**, and the runtime's own
"no reading" marker 0x8000 (0x82d239a4, stored at 0x82d239f0) is simply the
most negative integer rather than a separate flag bit. The code-11 builder
confirms it by sign-extending each entry with `extsh` (0x82d237ec). That
ceiling is the constraint on the calibration unit below; it says nothing about
the code-24 table, whose constraint is the tracker's: unsigned, 1..3999
millimetres, 0 = no reading.

Both sides of the raw encoding are therefore decoded rather than open: the byte
order comes from the ring's own fetch constant and the index placement from the
table lookup the tracker performs, and xenia controls both ends of it -- it
delivers the table index for a millimetre reading
(`xe::nui::LutIndexFromDepthMm`) and answers code 24 with the table that maps
that index back to the same millimetres (`xe::nui::LutDepthTableEntry`).

### `k_DXT3A_AS_1_1_1_1`: the plane order, and the compare-and-pack resolve

The tracker's classification passes do not write an ordinary colour surface.
They resolve into `k_DXT3A_AS_1_1_1_1`, a DXT3 alpha block reused as **four
one-bit planes**: each 4x4 block is 64 bits, one nibble per pixel, one bit of
the nibble per plane. Getting the bit order wrong costs nothing visible and
everything functional, so it is worth stating exactly.

**Plane `c` is bit `c` of the pixel's nibble** -- plane 0 in the LSB, planes 1,
2 and 3 at bits 1, 2 and 3. Plane 0's position is **measured**: the body-part
vertex shader `E6997924C033DF9E` reads the destination back as
`k_16_16_16_16` and runs sixteen `trunc(2 * frac(lane * c5.k))` bit tests over
four 16-bit lanes with
`c5 = (2^-1, 2^-5, 2^-9, 2^-13)` (dumped live as
`3F000000 3D000000 3B000000 39000000`), i.e. bits 0, 4, 8 and 12 of each lane =
**bit 0 of every one of the block's sixteen nibbles**. Planes 1-3 are a strong
**[inference]** from the consumer: the classify pass forms
`label = x + 2y + 4z + 8w` out of the four planes, so the nibble read as a
4-bit integer *is* the label, which is what "a 4-bit class id split into four
one-bit planes" means. Only the plane-to-bit column is pinned; the
lane-to-row and nibble-to-column arrangement is xenia's existing one, which no
shader in this title can see. xenia had plane `c` at bit `3 - c` until commit
`4e7b0aa39`; under the old order the vertex shader's population count was zero
on every block and its `cndeq` substituted a QNaN into every vertex, killing
all 600 primitives before the clipper.

**How the planes get written: copy command 2 into a one-bit destination.** The
guest programs `RB_COPY_CONTROL.copy_command = kConstantOne` (2) with a
`k_DXT3A_AS_1_1_1_1` destination, which on hardware is not a constant fill at
all but a **compare-and-pack**: each source channel is compared against a
reference byte under a per-channel function and the boolean result becomes that
channel's plane bit. Three registers carry it, and only this copy programs
them:

| register | this title's value | meaning |
|---|---|---|
| `RB_COPY_FUNC` | `0x00001111` | four `kLess`, one nibble per channel |
| `RB_COPY_REF` | `0x80808080` | reference byte 128 per channel |
| `RB_COPY_MASK` | `0xFFFFFFFF` | all eight source bits per channel |

The operand order is `reference function source`, inferred from this title
alone: its producer writes only 0.0 and 1.0 and its classifier needs a 1.0
channel to come out 1, which is `128 less-than 255` and not `128 less-than 0`.
xenia implements the compare in `resolve_pack_1bpp.xesli`
(`XeResolvePack1bppPlaneBit` / `XeResolvePack1bppNibble`), reading the three
registers through their `reg::RB_COPY_FUNC` / `_REF` / `_MASK` unions in
`draw_util.cc` so the layout the shader decodes has one C++ declaration to
drift from.

**Which blocks are written** comes from the scissor, not from the copy
registers: the destination addresses 4x4 blocks while `RB_COPY_DEST_PITCH`
carries the *padded storage* extent and the vertex-derived rectangle counts
pixels, so neither describes the covered blocks. xenia takes the rasterized
area and rounds it **up** to whole blocks -- `(n + 3) >> 2` on each axis, since
a block is the smallest addressable unit and a partly covered block is only
reachable by packing all of it -- then bounds `blocks_x` by
`RB_COPY_DEST_PITCH`'s pitch and by the EDRAM surface pitch, and `blocks_y` by
`RB_COPY_DEST_PITCH`'s height alone, the EDRAM surface having no height to
bound it with. The write therefore stays inside the destination's own
allocation but can reach into its padding (see "Known limitations" for the
FGDataHi case, and the open question below).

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

Both paths therefore produce their table in units of 1/16 of whatever unit the
parameters use, and an entry is read back signed, so the unit cannot be
millimetres: `mm * 16` caps the sensor at 2047.9 mm and makes 4000 mm arrive
as -1536. xenia uses **centimetres**, and the one line in the tree that
expresses that choice is `constexpr double kLutUnitsPerMm = 0.1;`
(`src/xenia/nui/nui_depth_convert.h:82`), which every one of `kLutCalibration`'s
parameters is derived from. It puts 4000 mm at 6400, a quarter of the ceiling,
while still resolving 1/16 cm = 0.625 mm. Any unit of at least 1.96 mm would
fit; centimetres are deduced from the ceiling and from the millimetres the NUI
skeleton API works in (the runtime converts the floor plane's W from mm to m at
0x82d23230), not observed. `XamNuiGetDepthCalibration` is not imported by this
title.

xenia answers code 13 with version 5.1 and therefore takes the code-14 path.
Folding `k`, `w` and `h` into the expression leaves `LUT[i] = A - B/i`, a
hyperbola, so the parameters it picks (`xe::nui::kLutCalibration`, derived in
`src/xenia/nui/nui_depth_convert.h`) put the depth window 400..4000 mm on the
raw values 2000..3999: the far end halfway up the range is what makes the
widest table step as narrow as it can be, 3.6 mm at 4000 mm and 0.9 mm at
400 mm. Raw 0 and anything from 4000 up are "no reading" through the runtime's
own remap rule; raw values at or below 326 would overflow the 16-bit entry,
and the encoder never produces one - its window starts at 2000. The values are
`a = 1`, `b = -30007.50375187594`, `c = -320.2800900450226`, `d = 0.1`,
`w = 640`, `h = 480` (`c` and `d` carry the centimetre unit; `b` does not,
because it multiplies `d`), and the registration integers the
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

### The engagement chain: from a tracked skeleton to an engaged player

Delivering frames is not enough for a title to accept a player. Kinect
Adventures runs a chain of its own on top of them, and three of its links pass
through xam. They are worth knowing because each of them can silently stop the
title on its attract page with nothing wrong in the log.

**1. 0x2B002 must be answered `X_E_SUCCESS` while the guide is closed.** The
runtime reads the return of the HUD skeleton-frame message as "has the system
HUD taken this skeleton?": `0x8301000B` sets `[g+96] = 1` (0x82d35ad8) and the
title's own skeleton processing stops for as long as it is set, because a
console in that state has the guide open over the game. xenia answers
`X_E_SUCCESS`, which is what a console with the guide closed behaves like, and
the title keeps its skeletons. The one exception is xenia's own Kinect Guide:
while it is up, frames that hold the player who opened it are answered
`0x8301000B`, exactly as a console's guide takes that player's skeleton (see
"The Kinect Guide"). Any other `0x8301000B` would cost the entire tracker.

**2. `XamNuiCameraElevationGetAngle`'s two outputs must not be swapped.** The
first is the angle, the second a tilt status bitfield (see "The tilt status
word"). The title's engagement state machine (0x82a5f578) polls it every frame
and tests **bit 0x2** of the second output: if it is set, the machine is forced
into state 4 ("check the sensor") and the decay timer that would let it fall
back to 0 is reset every frame -- and the "a tracked skeleton was found"
transition is gated on the state being 0 (0x82a5f6dc-0x82a5f6f0), so a tracked
skeleton is discarded for as long as the bit is set. A second consumer tests
bit 0x1 and gives up for the frame (0x82a596b8). Writing the angle into the
second parameter was worth a whole round of confusion: once the title's own
tilt driver commanded -25, every poll read `0xFFFFFFE7`, whose bits 0 and 1 are
both set, and the machine could never leave state 4. xenia writes the angle to
the first and `kNuiTiltStatusOk` (0) to the second.

**3. The auto-tilt driver has to be able to settle.** It is the NUI runtime's,
not the title's, and it closes its loop on the tilt status **block**, not on
the reported angle -- see "The tilt status block". A block xenia leaves blank
makes the measured angle `atan2(0, 0) = 0` forever, so the driver re-commands
the motor without end. A block made from the sensor's measured accelerometer
settles it only when the head really gets within 2 degrees; one that cannot
get there leaves the driver asking again, which the Kinect backend bounds (see
"Where the angle comes from"). Nothing on the bind path reads the driver's state
directly, but the same block feeds the skeleton frame's gravity vector, which
the join classifier does read.

**What actually binds a player feed is title-internal.** The gate the
engagement object watches (`[obj+60]`, `[obj+61]` at 0x83ABA010) has exactly
two writers in the image: `USpringfieldPlayerManager::BindPlayerToFeed(idx)`
and `UnbindFeed(idx)`. Neither they nor their call sites read a `XamNui*`
result, a message answer, a notification or the tilt. A feed binds when

* the title's **own** per-feed skeleton copy (`0x83AD2790 + 480*i`, gated on the
  frame-valid byte at `0x83AD2750`) holds `eTrackingState == 2`
  (`FeedHasTrackedSkeleton`), **and**
* there is a join request on that feed, **and**
* the play-space test at `0x82b732d8` passes -- a distance window applied to the
  feed's smoothed distance curve, followed by the disengagement classifier
  `0x82b716b0` whose cues are described under "Playing".

So xam's contribution is exactly these three: answer 0x2B002 with success while
the guide is closed, keep the tilt status word's bits clear, and report a tilt
the runtime can settle on.
Everything after that is the title's own arithmetic over the skeletons its
tracker fits out of the depth frames.

## Running

**Install the Kinect for Windows Runtime v1.8 first.** The backend binds to
`Kinect10.dll` at run time with `LoadLibraryW`, so the *runtime* is what a user
needs -- the Kinect for Windows **SDK** is not required to build xenia and
nothing in the tree includes an SDK header (`kinect_api.h` declares the entry
points the backend resolves by name). With the runtime missing, the log says
so plainly: `NUI: Kinect10.dll could not be loaded. Install the Kinect for
Windows runtime, or pick another backend with --nui.` A Kinect for Xbox 360
sensor also needs its PC power/USB adapter; the runtime's own driver is what
enumerates it.

```
xenia_canary.exe <iso> --nui=kinect --nui_log_messages=true --log_level=3 --log_mask=10
```

`--nui=any` (default) takes the first backend that reports itself available,
and they are registered **replay, kinect, nop**. So naming a recording with
`--nui_replay=<file>` is enough to get the replay; otherwise `any` is the
Kinect backend when `Kinect10.dll` loads -- that probe is the **DLL only**,
not the sensor, so `any` can pick kinect on a machine with the runtime
installed and nothing plugged in, and the backend then reports no device --
and the nop backend when it does not.
`--nui=nop` never touches hardware; `--nui=kinect` **aborts startup** if the
runtime or the sensor cannot be opened, rather than degrading to nop, so that a
run meant to exercise hardware cannot quietly become one that does not.
`--nui_log_messages=true` logs every NUI export call, every
0x2Bxxx/0x2Cxxx message with a hex dump of its buffer, every `XamContentOpenFile`
and every camera request (code 0 only when its answer changes, because the
runtime polls it every 30 ms). `--nui_show_depth_preview=true` shows the host
depth stream, `--nui_tilt_override=<deg>` fixes the reported tilt (a replay and
diagnostic tool -- see "The tilt status block"), `--nui_allow_tilt=false`
ignores tilt requests and `--nui_accelerometer=false` stops the Kinect backend
reading the sensor's accelerometer (see "Where the angle comes from").
`--nui_guide_gesture=false` stops xam watching for the Kinect Guide gesture,
and `--nui_guide_arm=either` lets the right arm make it as well as the left
(see "The Kinect Guide"). `--nui_log_play_frames=<N>` logs what the title's own
tracker finds during play, every N-th skeleton frame (see "Logging what the
title sees during play"). `--allow_avatar_initialization=true`, xam's avatar
flag rather than a Kinect one, is what lets the games follow the body (see
"Playing").

The depth preview overlay also carries two status lines read out of the kernel
state: a camera line with the frame and request counters, and a `Tracker:` line
built from the last 0x2B002 message -- the six skeleton slots' tracking states
and ids, the two engaged ids and the floor clip plane to two decimals. Before
any skeleton frame has arrived it reads `Tracker: no skeleton frame yet` rather
than six zeroes, which would be indistinguishable from "nobody is there".

**The dashboard's Kinect switch is honoured, and no longer faked.** Two retail
flags in xconfig are involved and they are not symmetrical:

* `KinectInitialized` is **set by xenia** the first time a backend reports a
  sensor ready (`NuiState::MarkKinectInitialized`), which is what the console
  does after a successful sensor setup. It is a record, not a control.
* `KinectDisabled` is **read by xenia** on every presence test
  (`NuiState::IsDevicePresent`): with it set, a genuinely attached sensor is
  hidden from the guest, exactly as the dashboard's switch does on a console.

The earlier behaviour -- the xconfig checkbox synthesising a sensor that is not
there -- is gone. Presence means a backend with a sensor; the flags can only
hide one.

### Playing

Reaching the play-space page is not the same as being accepted on it. Kinect
Adventures runs a **disengagement classifier** (`0x82b716b0`) that scores ten
skeleton-geometry curves against its own settings thresholds, and because
`[settings+556] = 1`, **one cue past its threshold refuses the join** -- there
is no vote.

The two that decide it in practice are both the same measurement with a
different lever arm: the horizontal displacement -- perpendicular to the
skeleton frame's gravity axis -- of the **spine** joint, and of the **head**
joint, from the midpoint of the two foot joints, each divided by the torso
length. The thresholds are **0.8** and **1.1** torso-lengths, which for a 0.47 m
torso is about **38 cm** and **52 cm** of horizontal displacement between the
feet and the navel or the head. A person standing upright reads near zero on
both; a person leaning, lunging, or standing with the feet well in front of or
behind the torso reads high.

**So does a person standing perfectly straight while the gravity axis is
wrong**, and that is the whole reason this belongs in the run instructions. The
axis is the skeleton frame's normal-to-gravity vector, which the NUI runtime
derives at `0x82d2d460` from the tilt status block's accelerometer -- that is,
from the angle xenia reports. On a live sensor that angle is the one the
sensor's accelerometer measures, so the axis and the depth image agree whether
or not the motor went where it was told. On a **replay** it is the
angle the title commanded, while the recording carries whatever pitch its
sensor physically had; for `person_walk.xdepth` that is about -12 degrees, and
every degree of disagreement tips the whole body sideways in the cue's eyes.
That, and nothing else, is why the replay used to refuse: with
`--nui_tilt_override=-12` the two cues collapse to about **0.2-0.5**, which is
what a level, freely tilting sensor gives a live player.

What to tell a user setting one up, then:

* **Put the sensor where it can move.** Level side to side, on a flat
  unobstructed surface, nothing in front of or under the tilting head, and
  **0.6-1.2 m** high. The title commands the motor to ±20-27 degrees while it
  looks for the play space; it must be free to get there.
* **Stand back far enough that the feet are in frame.** Both cues are measured
  *from the midpoint of the two feet*: **2.0-2.5 m** from the sensor, facing it
  squarely, the whole body and both feet inside the depth image.
* **Know what the title aims for.** Once it has seen the floor, the runtime
  assumes a **1.8 m player standing 2.2 m away** and tilts the head so that
  the top of its view falls on that player's head, plus a margin of 0, 150 or
  300 mm, working from the sensor's height above the floor; its framing then
  aims from the tracked head down (see "The block's tail: the remembered
  floor"). Nothing in it aims at the feet, so a player much taller than
  1.8 m, or much closer than 2.2 m, can lose them at the bottom of the view
  **[inference]**. With the sensor 1.4 m high the targets are about -12 at
  start-up and -8 for the title's requests; at 1.0 m, -2 and +1.
* **Stand up straight, weight even, feet under the hips.** Not leaning, not
  lunging, not with one foot far forward.
* **Stand still while the tilt motor settles** after each of the title's
  commands.
* **If the head does not move when the title commands it, aim it by hand.**
  xenia reports the angle the head's accelerometer measures, not the one
  asked for, so the title works from the real angle either way. Level or a
  few degrees down is right at 0.6-1.2 m; `tools/kinect_motor_test.ps1`
  (under "Testing the tilt motor") shows in a minute whether the motor is
  dead, and (Y) at the title's auto-tilt hint turns its searches off.
* **No gesture is needed and no prompt is waited for.** The play-space page
  advances on its own dwell timer once the feed is bound.
* **Turn the avatar system on to play the games:
  `--allow_avatar_initialization=true`.** Without it `XamAvatarInitialize`
  fails and the title shuts its avatar system straight down (open question
  11). In session 10 (2026-09-29, the head at -7, the flag off) the runtime
  saw every sideways step -- the play frames' hip moved between -1.07 and
  +0.24 m -- yet the raft in River Rush did not steer, and a blank figure
  stood where the player's avatar should be. In session 12 (the head at about
  -10, the flag on) the user reported that the blank, semi-transparent avatar
  on the raft moved with them, that the raft steered with sideways steps and
  that everything went well; the game saved too. Rally Ball was not reached:
  the session ended early because the Kinect Guide opened by accident (see
  "The Kinect Guide"). In session 14 (the flag on) the raft steered and
  jumped with the player too, but the avatar never moved its arms and 20,000
  Leaks ignored the hands. On replays with the frames stamped the wrists now
  reach the leaks (see "The avatar" below for why the flag matters and how the
  stamp moves the limbs); session 16 then played it live (the next bullet).
* **Four of the five mini-games have been played on the live sensor; the fifth
  needs a title patch.** In session 16 (2026-09-30, the build with the frame
  stamp) the user played 20,000 Leaks, River Rush, Rally Ball and Space Pop, and
  in each of them the game followed the body, with the translucent stand-in
  figure visible **[the user's report]**. **Reflex Ridge** showed no figure and
  could not be started: it waits on "GRAB BARS" for both hands to take the two
  start bars, and on xenia its pawn has no mesh to grab with. It needs the
  title patch described under "The avatar" (a 4-byte change in Kinect
  Adventures' own code, installed by copying one file). With the patch it grabs
  the bars, starts and plays to its finish on a replay of the session-17
  recording; **the live check of Reflex Ridge is still pending**.
* **Sign a profile in if you want to save.** The title saves only to a
  signed-in profile: create or pick one in xenia's Profiles menu, and the game
  then picks the hard drive by itself (`XamShowNuiDeviceSelectorUI`, which
  xenia answers with the first storage device while `storage_selection_dialog`
  is off; `play_12` saved this way, see the export table).
* **If the play-space page keeps refusing, re-aim the sensor a few degrees**
  rather than moving further away. Distance matters only because it is what
  puts the feet in frame; the distance cue itself never fired in 261 refused
  samples.

Two things the cues are *not*: the refusals are not caused by the clipped lower
body and not by the depth calibration. Both were tested and refuted -- the cues
are a ratio of two lengths from the same skeleton, so any uniform scale error
cancels exactly, and the head/body ratio stayed at the body's own proportion
throughout rather than moving toward the 1.0 a mis-placed foot reference would
give.

The attract page's "PRESS (X) ... KINECT TUNER, OR (Y) TO DISABLE AUTO-TILT"
hint is a **periodic hint box**, not an indicator that the auto-tilt driver is
looping. It appears and disappears on its own schedule in runs made both before
and after the tilt-status work, so do not read its presence or its absence as
evidence of anything.

Once in the menus, the hand cursor follows the hand from left to right; a
cursor that moves against the hand means the guest's depth image is missing its
row mirror (see "Pixel format").

#### The avatar

**The games see the player through the avatar, not through the joints.**
Kinect Adventures moves the player's avatar pawn from the tracked skeleton,
and its games play with the pawn and its mesh: River Rush steers the raft from
the pawn's position, and 20,000 Leaks counts a leak as plugged when a line
trace through it hits one of the per-bone collision bodies of the pawn's mesh,
the hands being the two wrist bodies (`LF_W` and `RT_W`, joints 33 and 36 of
the avatar skeleton). That is why `--allow_avatar_initialization=true` is
needed to play. Without it `XamAvatarInitialize` fails, the title shuts its
avatar system down, and in session 10 the raft did not steer; with it the raft
steered with sideways steps in sessions 12 and 14 and jumped with the player
in session 14. The pawn's avateering engine (below) also cannot be created
until the avatar system's ready byte is set (0x82a4e3c0-0x82a4e4cc), which
**[inference]** needs the flag too.

**How the body reaches the avatar [read].** On every tick the pawn's poser
(`UMCMDPoser`, 0x82b33748) copies the tracked skeleton of the latest NUI
skeleton frame into a frame of its own and, **only when that frame's
`liTimeStamp` differs from the last one it fed**, hands it to the avatar
library's avateering engine (0x82b34400-0x82b34488), which solves rotations
for the avatar's 71 joints from the joint positions. The poser's own
camera-to-avatar solve then builds a pose from the 20 NUI joints, blends in
the engine's joints, places the root at the NUI hip, and pushes the result
into the pawn's AnimTree, whose "AvateeringPose" node carries it. The tree
takes each body region from that pose or from a fallback pose by the poser's
per-limb confidences (root, upper body, head, each arm, each leg), which rise
while the limb's NUI joints are tracked and the engine gives the limb's
joints a positive weight.

**The frame's timestamp is what makes the limbs follow.** The runtime takes
`liTimeStamp` from the depth frame's request block (`request+72`, see request
code 5), and xenia used to leave it at 0. Every skeleton frame's stamp was then
0 (201 of 201 frames on a replay), so the engine was never fed: its
fade-to-bind-pose weight stayed at its maximum, 0.3, and all 71 joints came
back as the bind pose, while the root still followed the hip. The avatar moved
and ducked with the player and never moved its arms or torso. xenia now
stamps every camera frame with the guest's uptime in milliseconds: 33.0 ms
apart on a replay, which feeds 30 frames a second. The title processes fewer
skeleton frames than that, so between the frames it sees the stamp advances
about 51 ms in the menus and 83 ms in the leak game (medians). Over 20,000
Leaks on replays of `play_14.xdepth` **[measured]** (without the stamp, four
replays: one gives the fade weight, the wrists and the 9 touches on e01, two
give the wrists and the 22 and 2 touches on e03, and the fourth gives only the
0 touches on e01; with it, seven):

| over the first leak level of each replay | without the stamp | with it |
|---|---|---|
| the engine's fade-to-bind-pose weight | 0.3 in every sample | 0 in 84-88 % of samples |
| spread (sd) of the separation of the two wrists, mesh units (x, y, z) | (0.4-1.2, 0.7-1.4, 1.6-2.0) | (8.2-9.2, 16.8-18.9, 19.6-20.9) |
| that spread as a share of the NUI hands' spread, at 88 mesh units per metre | 0.03-0.10 | 0.58-0.73 |
| correlation of the wrists' separation with the NUI hands', per axis | 0.12 or less | 0.41-0.75 |
| samples with a wrist in the leak pawn's touching list, per replay | 2-22 on level e03, 0 and 9 on e01 | 33-68 on e03, 17 on e01 |

One stamped replay went on from e01 to a second leak level, e02. Over its 112
samples the share was 0.53-0.59 and the correlation 0.29 on one axis (0.46 and
0.75 on the other two), the weakest correlation measured with the stamp.

The replay picks the leak game's level e01, the one played in session 14, or
e03, apparently at random. On the stamped replay that reached e01, a wrist
touched a leak during each of the recorded player's two reaches (recording
frames 10,756-10,992 and 11,386-11,689): the right wrist at frame 10,836 and
the left at 11,392. The two unstamped e01 replays managed one such touch
between them.

**What a player sees.** xenia has no avatar assets to give (open question
11), so in four of the five games the title keeps its loading stand-in,
`AvatarLoading_skelMesh`: the blank, semi-transparent figure, a 104-bone rig.
With the stamp its arms and torso follow the player's. The engine works from
the title's own default skeleton (71 joints at 0x82130900, which the poser
installs), so no asset is needed for that. An answer to the asset requests
built from that default skeleton was tried and is parked: the limbs do not
need it, and it would replace the stand-in in every game with a figure that
has no body, so River Rush's raft would go empty **[measured]**.

**Reflex Ridge is the one game that needs a title patch [read + measured].**
Its pawn (`MiniObstaclePawn`) is left with no mesh, because it reaches the
stand-in by a different route from the other games'. The title's
`ReinitializeCharacterModel` (0x82b63a48) installs the stand-in only when the
pawn's avatar metadata is still unset; when the metadata is set (the branch at
0x82b63f10) it fires `LoadAvatar` instead, and that is the request that fails
here, because `XamAvatarGetAssets` fails on every level. The failure path
(`LoadAvatarComplete`) installs no mesh, and nothing else in the title does.
The other four games give the pawn its avatar template in `PreBeginPlay` or
`PostBeginPlay`, before possession sets the metadata, so they take the
stand-in branch. Reflex Ridge sets its template in
`MiniObstaclePlayerPlatform.AttachToPlatform`, after possession. On xenia its
pawn therefore had no mesh in 98 of 98 samples on a replay; the native pawn
tick, which does nothing while the mesh is null, never ran the poser, so
`SkeletonLost` stayed set; and the two arm IK controls (`LeftArmIK` and
`RightArmIK`, which the title finds by name in the mesh's AnimTree) that must
attach to the start bars never existed. The level waited on "GRAB BARS"
through every reach the recording makes and never started, although the
player's body was tracked all the while.

**The patch.** `docs/patches/4D5308ED - Kinect Adventures.patch.toml` is one
patch in xenia's patch format with one word in it: the `beq cr6,0x82b63f60` at
0x82B63F18 (0x419A0048) becomes `b 0x82b63f60` (0x48000048), so
`ReinitializeCharacterModel` always takes its stand-in branch and no longer
fires `LoadAvatar` itself. Its callers are `ASpringfieldPawn::PostBeginPlay`,
`AttachToPlatform` and a debug exec, and at `PostBeginPlay` the metadata is
unset in every game measured, so only Reflex Ridge's pawn behaves differently.
With it on replays of `play_17.xdepth` **[measured]**, the pawn gets the
104-bone stand-in carrying the level's AnimTree, both bars are grabbed on the
first recorded reach (recording frames 4612-4621), and the level counts down,
starts on the recorded pull and plays to its finish with a score (58, 60 and 61
on three replays), while River Rush keeps its figure on the raft and the error
kinds are the same 13 as without it (the patcher's own line apart).
Without the file the same replay sits on "GRAB BARS" through every recorded
reach. What is lost is the obstacle pawn's own avatar request, which always
fails on xenia. A player sees the same faint figure as in the other games,
"GRAB BARS" until both hands reach forward at about chest height and half a
metre in front of the hips, then the hands snapping to the bars, "GET READY",
a four-second countdown and "PULL"; a pull back starts the platform, and
without one it starts by itself 20 seconds later **[read]**.

This is a game patch, not emulation: it rewrites one instruction of Kinect
Adventures' own code, it is bound to this XEX by the title id 4D5308ED and the
module hash FEF1C9FF272B3BD9 (the Rev 2 disc; another dump does not get it),
and no emulator code is involved. **Drop the file when xenia can serve real
avatar assets (open question 11)**: the title would then load Reflex Ridge's
avatar as the console does, and the patch would only keep it on the stand-in.

**Installing it.** Copy the file to `<storage_root>\patches\`, creating the
directory if it is missing; `<storage_root>` is the `Storage root:` the log
names on its second line, or the `--storage_root` given. xenia reads every
`*.patch.toml` there whose name starts with eight hex digits, unless
`--apply_patches=false`. Three things confirm it: the log's
`PatchDB: Loaded patches for 1 titles` at start-up, the
`Patcher: Applying patch for: Kinect Adventures!(4D5308ED) - Reflex Ridge: ...`
line when the title loads, and `[Patches Applied]` in the window title.
Without the file nothing changes: the game runs as before and Reflex Ridge
stays on "GRAB BARS".

**Limits.**

* The console's unit for the stamp is inferred, not measured. It is
  milliseconds because the poser scales the difference between two stamps by
  0.001 into seconds and clamps it to 0.008-0.066 s (0x82b3442c-0x82b34470),
  and the engine does the same and clamps it to 1/60-1 s (0x82bfa6b8,
  0x82c0d6e0). Only differences are used, so the clock's origin does not
  matter.
* That a hand plugs a leak is measured on replays only (the touching lists
  above). 20,000 Leaks played well on the live sensor in session 16 by the
  user's report, but no probe ran there.
* The Reflex Ridge patch has been verified on replays of `play_17.xdepth`, not
  on the live sensor; **that live check is pending**. The level's other
  variants (`h`, `m`) and its second-player path were not run; they use the
  same pawn class and the same `AttachToPlatform` **[inference]**.
* The figure is judged from half-size screenshots only, and is faint there
  (light streaks and two foot shadows on the platform), as it is on River
  Rush's raft.

#### The Kinect Guide

On a console, the Kinect Guide is the system's own HUD over a Kinect title,
and a player brings it up with the **guide gesture**: the **left** arm held
straight out to the side and down at about 45 degrees, the right arm hanging
at the side, held still for about a second **[from public Xbox 360
documentation; the user confirms the one-arm form]**. Kinect Adventures teaches
it on its "GUIDE GESTURE ... TRY IT NOW!" page. xenia's xam watches for the
gesture in the skeleton frames the title hands over with 0x2B002, and a
completed gesture opens a minimal guide.

**The gesture.** `NuiGuideGesture` (`src/xenia/kernel/xam/nui_guide_gesture.h`)
checks each tracked skeleton of each frame. With the guest's depth rows
mirrored as the runtime expects (see "Pixel format"), the skeleton's left arm
is the player's left: every gesture the user meant since session 7 was logged
as the left arm. An arm counts on a frame when all of these hold:

* It is the arm `nui_guide_arm` names: the left, as on the console, unless
  that is set to `right` or `either`.
* The shoulder-to-hand vector lies between `nui_guide_angle_min` and
  `nui_guide_angle_max` degrees from straight down. Down is the frame's
  gravity axis: the reverse of the floor plane's normal when the tracker has
  found the floor, and the camera's down axis when it has not.
* The hand is at least 0.9 of the arm's length from the shoulder, so the arm
  is straight.
* The arm points out to its own side. Seen from above, its heading lies within
  60 degrees of the body's outward axis, so a hand pointed at the sensor does
  not count.
* The arm's shoulder, elbow and hand are tracked, not just inferred.
* The other arm hangs at the side: its shoulder-to-hand vector is at most
  `nui_guide_rest_angle_max` degrees from straight down, it is not in the band
  itself, and its hand is below the hip centre. So both arms held out together
  do not count, whatever the band makes of the second one, and neither does a
  hand raised to steer the cursor.
* While a hold is under way, the body is still: the arm's direction,
  shoulder to hand, turns at most **10 degrees** from the one it had when the
  hold began (0.10 m at the hand of a 0.55 m arm), and the hip centre stays
  within **0.15 m** of where it was. A frame that has moved further counts as
  off-pose. So a player who steps, leans into a turn or swings an arm through
  the band during a game does not hold the gesture, however like it the pose
  looks for a moment. The direction is measured rather than the hand's
  position because the tracker's arm joints jitter in length: on
  `user_record_1` the hand jumps 0.05-0.25 m from one frame to the next with
  the arm held still, its angle changing by less than a degree.

The pose has to be held for `nui_guide_hold_ms`, and a stretch of missed or
off-pose frames longer than `nui_guide_gap_ms` ends the hold; the next frame in
the pose starts a new one, from wherever the arm and the hip then are. An arm
that has completed the gesture counts again only after it has been *seen* out
of the band for longer than the gap tolerance. A tracking flicker or a pause in
the frame feed does not count as leaving.

**Why the gesture is this strict.** Until 2026-09-29 either arm could make it,
the other arm only had to be out of the band, and nothing looked at movement.
That opened the guide by accident in the middle of the games: five times in
session 7 (three left arm, two right) and twice in River Rush in session 12
(`play_12`, both left arm), where the user confirmed that neither was meant.
The user saw it open with both hands out at about 45 degrees; the one play
frame logged before the second opening (frame 3750) has the left hand about
45 degrees out and the right hanging about 9 degrees from vertical, with the
player leaning, so the pose alone, caught for a second in a game, can look
like the gesture. Every gesture on record that was meant, from
`user_record_1`'s tutorial page on, was made with the left arm.

The limits come from the trace (below), recorded on 2026-09-29 by replaying
both recordings on the build that added it, which still had the old rules:
`play_12.xdepth` twice (`--nui_tilt_override=-11`, the avatar flag on) and
`user_record_1.xdepth` once (`-9`).

| | accidental (`play_12`, 4 holds: 5 completions over two runs, one movement completing in both) | deliberate (`user_record_1`, 3) |
|---|---|---|
| arm | left 3, right 1 | left 3 |
| other arm, degrees from straight down | 22.4-36.8 (left-arm holds, first second) | 6.7-13.6 (16.6 at most while the arm was held on afterwards) |
| hip centre moved in the first second | 0.18-0.30 m, past 0.15 m after 0.34-0.61 s | 0.02-0.08 m |
| trunk lean (first second) | 4-22 degrees | 6-9 degrees |
| arm angle, held | 30-45 degrees, 1.0-2.6 s | 30-59 degrees, 1.3-6.4 s |

In the holds that completed, the other arm's angle is what tells the two
apart, so `nui_guide_rest_angle_max` defaults to 20, between them: 6 degrees
above the deliberate gestures (3 above the arm held on afterwards), and below
every frame of the first second of the accidental left-arm holds. Replaying
the three logs' traces with only the arm and rest rules, none of the
accidental holds lasts longer than 0.22 s at 20 (0.58 s at 25), and every
deliberate one completes. It is not the only thing that tells them apart:
during River Rush the other arm also dips to 18-20 degrees for a few frames
with the left arm in the band, and those holds end because the arm leaves the
band first or the hip moves. Stillness is the second line: the hip passed
0.15 m in every accidental hold. The arm's direction limit keeps an arm that
sweeps through the band from completing, but it stops no accidental hold on
its own: the other rules end each one first. The hand's position would have
been a poor measure: in one accidental hold (the movement seen in both runs)
the hand stayed within 0.07 m of where it started, while the deliberate
gestures' hands jittered by more than that. The band and the hold time are
unchanged: both kinds sit low in the band and last well over a second. The
lean separates the two as well, but no rule reads it.

If a deliberate gesture will not open the guide and the trace shows
`fails other-arm-at-rest` with `other arm` between 20 and 25,
`--nui_guide_rest_angle_max=25` is the fallback. On both recordings that still
keeps every accidental hold under 0.6 s, and the hip rule stops them.

**The cvars** are all in the Kinect category:

| cvar | default | what it does |
|---|---|---|
| `nui_guide_gesture` | true | false means xam never looks for the gesture |
| `nui_guide_arm` | left | the arm that makes it: `left`, `right` or `either`; any other value logs one Warning and means `left` |
| `nui_guide_angle_min` | 30 | the lowest angle from straight down, in degrees |
| `nui_guide_angle_max` | 60 | the highest angle from straight down, in degrees |
| `nui_guide_rest_angle_max` | 20 | the other arm's highest angle from straight down, in degrees |
| `nui_guide_hold_ms` | 1000 | how long the pose must be held |
| `nui_guide_gap_ms` | 200 | the gap tolerance; values below 50 count as 50 |

The other thresholds are constants of `NuiGuideGesture`: the 0.9 extension
(`kMinimumExtension`), the 60-degree heading (`kMinimumSidewaysFraction`, its
cosine) and the stillness limits, 10 degrees for the arm's direction and
0.15 m for the hip (`kMaximumArmTurnDegrees`, `kMaximumHipMovement`). On
`user_record_1` the holds that completed turned the arm by at most 7.6 degrees
against the limit of 10, at the second opening (the first opening turned 5.6
and the close 3.4), so the smallest margin is 2.4 degrees. A deliberate hold
that turns past the limit costs one restart of the hold, not a miss.

**The trace.** With `--nui_log_messages=true` and Debug logging
(`--log_level=3`), xam logs what the recogniser measured: one line for each
arm of each tracked skeleton on every frame on which that arm is in the band,
or its hold starts, breaks or completes. Nothing is logged for an arm that is
out of the band with nothing happening to its hold, so a run without the
gesture logs few of these lines.

```
NUI: guide trace frame 1832: id 78 left arm: angle 30.8 extension 1.00 sideways 0.99 other arm 13.4 other hand -0.283 lean 7.1 arm turned 0.0 hip moved 0.000 held 0 ms; fails none; hold started
NUI: guide trace frame 1853: id 78 left arm: angle 36.1 extension 1.00 sideways 1.00 other arm 11.2 other hand -0.280 lean 7.4 arm turned 5.6 hip moved 0.038 held 1028 ms; fails none; completed; disarmed
NUI: guide trace frame 3800: id 13 left arm: angle 35.7 extension 0.94 sideways 1.00 other arm 27.6 other hand -0.331 lean 19.5 arm turned nan hip moved nan held 0 ms; fails other-arm-at-rest
```

The first two are the deliberate gesture on `user_record_1`'s tutorial page;
the third is River Rush on `play_12`, four seconds before the moment where
the old rules opened the guide.

* `frame` is the HUD skeleton frame's number, the one the `HUD skeleton frame`
  and `play frame` lines count; `id` is the skeleton's tracking id, then the
  arm the line is about.
* `angle` is the arm's shoulder-to-hand angle from straight down, in degrees
  (the band is 30-60); `extension` the hand's distance from the shoulder as a
  fraction of the arm's length (at least 0.9); `sideways` the cosine of the
  arm's heading from the body's outward axis, seen from above (at least 0.5,
  and `nan` for an arm pointing straight down).
* `other arm` is the other arm's angle from straight down (at most
  `nui_guide_rest_angle_max`), and `other hand` the other hand's height above
  the hip centre along gravity, in metres (it must be negative).
* `lean` is the trunk's lean from vertical, hip centre to shoulder centre, in
  degrees. No rule reads it; it is there because leaning is what a player in a
  game does and a player making the gesture does not.
* `arm turned` is how far the arm's direction, shoulder to hand, has turned
  since the hold began, in degrees (at most 10), and `hip moved` how far the
  hip centre is from where it was then, in metres (at most 0.15); both are
  `nan` without a hold. `held` is how long the hold has lasted, in
  milliseconds.
* `fails` lists the rules the frame broke for the arm, or says `none` when it
  qualified: `seen` (the frame does not show the arm), `angle`, `extension`,
  `sideways`, `tracked` (a joint of the arm is only inferred), `arm` (not the
  arm `nui_guide_arm` names), `other-arm-out-of-band`, `other-arm-at-rest`,
  `other-hand-lowered`, `arm-still` and `hip-still`.
* Last come what happened to the hold: `hold broken` (the gap tolerance went
  by without a qualifying frame), `hold started`, `completed`, and `disarmed`
  while an arm that has completed waits to be seen out of the band.

A value the frame does not show reads `nan`. There is one line per HUD frame,
about 30 a second live and 12-20 on a replay, so a guide opening shows as a
second's worth of lines of `fails none` for one arm, from a `hold started` to a
`completed`, with `held` reaching 1000. A line or two failing a rule inside
the gap tolerance does not break the hold. A near miss is a run that ends in
`hold broken` first; the rule that stopped it is in the `fails` of the lines
after its last `fails none`.

**Opening.** When a player completes the gesture while the guide is closed,
the guide opens for that player:

* xam records the player's tracking id as the HUD's engaged id, which
  `XamNuiHudGetEngagedTrackingID` answers.
* It broadcasts `kXNotificationSystemNUIPause` (0x0006001A) with 1, which the
  title handles as a pause (0x82aaa9c4).
* It logs `NUI: Kinect Guide opened by tracking id N`.
* The overlay appears.

**While the guide is up**, xam answers every 0x2B002 frame that holds the
engaged player with `0x8301000B`, the console's "the system HUD has taken this
skeleton". It also writes the player's id into the frame's first engaged-id
field (`+2764`) and 0 into the second, because the runtime reads both back
after that answer. Frames without that player are answered `X_E_SUCCESS`. With
`--nui_log_messages=true`, the log says when the guide takes the frames and
when it gives them back.

**The overlay** is a centred window titled "Kinect Guide". It shows:

* the sensor's backend and status;
* the engaged tracking id;
* a cursor where the engaged player's higher hand points, with a box 0.5 m wide
  and 0.4 m high, centred on the shoulders, mapped onto the overlay;
* one action, "Return to game";
* the line "Hold your hand over Return to game, press Escape, or repeat the
  gesture".

The overlay exists only while the guide is up, so a title that never opens the
guide runs exactly as before.

**Three ways to close.** Each one broadcasts the notification with 0, clears
the engaged id and logs `NUI: Kinect Guide closed by <reason> (tracking id N)`:

1. `gesture`: the same player makes the gesture again, after lowering the arm.
   A gesture by anybody else is ignored, and that includes a player the tracker
   lost and found again under a new id.
2. `escape`: the player presses Escape while the overlay is up. While the guide
   is up, Escape closes it and does not leave fullscreen; the next Escape, with
   the guide gone, leaves fullscreen as usual.
3. `hover`: the player holds the cursor over "Return to game" for two seconds.
   A bar fills as they do.

Nothing else closes the guide, apart from the title ending.

**A frame changes the guide at most once** (`AdvanceNuiGuide` in
`src/xenia/kernel/xam/nui_guide_session.h`).

* While the guide is up, only the engaged player's completion counts.
* If another player completes the gesture on the same frame as the engaged
  player closes the guide, that completion is ignored, as it would be on any
  frame while the guide is up. The guide stays closed and is not reopened for
  the other player.
* While the guide is closed, the first completion in slot order opens it, and
  any other completion on the same frame is ignored.

**Limits.**

* The guide has no dashboard, settings, sign-in or any other console guide
  function. The overlay's one action is "Return to game".
* The two textures in 0x2B002 are not drawn.
* If the engaged player leaves the sensor's view while the guide is up, neither
  the gesture nor the hover can close it any more, because a player who comes
  back gets a new id. Press Escape.
* The recogniser times the hold with the host's clock, not with the frame's own
  timestamp (`+2736`). That stamp is the guest's uptime in milliseconds, which
  xenia writes into every camera frame (request code 5); the unit a console
  uses is inferred from the title's own use of it (see "The avatar"), not
  measured on one.
* While the guide is up, typed characters (character events) do not reach the
  keyboard input driver: the overlay's ImGui layer takes them. Key presses and
  releases still reach it.
* `XamShowNuiGuideUI` is still a stub. Kinect Adventures reaches it only from
  its own script; `play_7` called it once, as `(0, 255)`.

**What a replay shows.** Take `play_12.xdepth`, session 12's recording, with
`--nui_tilt_override=-11 --allow_avatar_initialization=true` and a profile
signed in (without one the title stops at its SIGN IN? prompt, while the
recorded player goes on moving through the game). On the old rules the guide
opened in River Rush at 186.9 s and 211.4 s (`t9i-replay12`, at -10), as it
did live. Now River Rush runs from about 170 s until the recorded player
leaves the view at about 216 s, where the title pauses itself, and the guide
never opens: at 182.5-188.0 s and 208.0-212.8 s the trace shows the left arm
in the band on 135 frames, of which 126 fail `other-arm-at-rest` and the other
9 start three holds that end within 0.35 s. Without a profile, the old
rules completed one accidental hold in a 240 s run and four in a 320 s run;
the new ones complete none in 320 s.

Take `user_record_1.xdepth`, the recording of the live session, with
`--nui_tilt_override=-9`:

* At about 109 s the player holds the gesture on the title's GUIDE GESTURE
  page, and the guide opens over it.
* At about 113-115 s the same player's gesture closes it (114.4 s on
  2026-09-29). The arm is still rising into place when its hold begins, so
  the stillness rule starts the hold again once, a few tenths of a second
  later, when the arm stops turning.
* The title goes on to its START page, and its own hand cursor comes back.
* At about 166 s the player makes the gesture again, and the guide opens a
  second time.

With `--nui_guide_gesture=false` the same replay never opens the guide, and the
title passes the GUIDE GESTURE page on its own.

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

**The change lasts as long as the title, and it is never written to the config
file.** So the next *launch* of xenia is back to whatever the config says, and
running a Kinect title once does not leave every other title paying the GPU-CPU
synchronisation these two settings cost. A title opened into the **same running
process** after a Kinect title does not inherit the raised values either:
`NuiState::OnTitleTerminated` puts back exactly the settings the registration
raised, and a setting somebody had chosen was never raised, so it is not
touched on the way out any more than it was on the way in.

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
frame, replace the person's silhouette with the wall and floor depth around
it (the depth of the pixels either side of the person, row by row), and put a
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

#### A recording carries no tilt: pass `--nui_tilt_override`

`XNUIDEP1` stores depth samples and timestamps and nothing else, and in
particular not the angle the sensor was pitched at. The replay backend answers
`XamNuiCameraTiltGetStatus` and `XamNuiCameraElevationGetAngle` with the angle
the title last commanded (`replay_nui_system.cc:312-325`) -- reasonable, since
there is no motor to read -- but the depth frames cannot follow that command.
The title's join classifier measures its cues against the gravity axis built
from the reported angle (see "The block's second consumer" and "Playing"), so
**a recording is faithful only while the replayed tilt matches the pitch it was
made at**.

Hold it there with `--nui_tilt_override=<deg>`, where the degrees are the
recording's own pitch: `atan2(-c, b)` in degrees of the floor clip plane
`(a, b, c, d)` the tracker fits, which the 0x2B002 message carries at `+16`.
For `person_walk.xdepth` that is about **-12** -- the tracker's fitted plane
sits 11.4-13.7 degrees down at `d = 1.45 m` for the whole run, so the
recording's sensor was 1.45 m high and never reached the -25 the title
commanded it to.

The effect is not subtle. With no override, the same recording binds the
player, loses it, and re-binds depending on which tilt the title happens to be
commanding at the time; with `--nui_tilt_override=-12`, the feed binds at about
58 s and stays bound until the recorded person walks out at about 147 s, while
a control run at `--nui_tilt_override=27` refuses in **every** sample and never
binds at all. The tracker itself is equally healthy in all three: the person is
tracked in about 70% of samples and the joint counts agree, so the tilt is the
only variable.

#### Repeatable verification

The reference clip is `person_walk.xdepth`: 4,290 frames -- an empty room for
about 14 s, the person enters, stands still, moves, stands still, exits and
re-enters -- about 2.6 GB. It is kept in the Kinect plan workspace and **is not
committed**. To make an equivalent one, record a session with the room empty at
the start (`--nui=kinect --nui_record=<file>`, the empty stretch first because
the tracker seeds its background model from the first fifteen frames, as above),
then read the pitch out of the resulting run's floor plane and replay with it:

```
xenia_canary.exe <iso> --nui=replay --nui_replay=person_walk.xdepth \
    --nui_log_messages=true --nui_tilt_override=-12
```

The pass criteria need no instrumented build and no scratch probe -- every one
of them is a committed log line or the screen:

1. **The seven GPU markers are absent from the title's log**: `Resolve without
   a vertex buffer`, `Unsupported resolve`, `not a ColorFormat`, `Draw refused
   by`, `Failed in backend`, `GPU packet failed`, `Wide 1D texture`. (`Resolve
   without a vertex buffer` appears once as a one-shot Warning on this title
   and is counted as such; the markers are for *title* logs --
   `xenia-gpu-tests` logs two `Unsupported resolve` lines on purpose, from its
   negative cases.)
2. **`NUI: HUD skeleton frame N: tracking states [...]`** shows a slot at **2**
   while the person is in frame and all zeros after they leave.
3. **`NUI: XamNuiCameraTiltGetStatus: angle -12`** in every one of those lines
   (the poll is logged on a change of angle and otherwise at most once a
   second), i.e. the override is in force and the angle never follows the
   title's commands.
4. **The title leaves `IS ANYBODY THERE?`** for the play-space page and is still
   there at the end of the run: `YOU HAVE SELECTED:` with `GOOD SPACE!` and the
   `TRY FOR "BEST"` / `PLAY IN "GOOD"` buttons.
5. **Close the title and launch it again** in the same process (File > Close,
   or a save-state restore -- both need a build with `DEBUG` defined, see the
   known limitations). The log shows `NUI: title terminated: frame feed
   stopped, N depth and M colour requests dropped.`, no completion runs after
   it, and the second launch reaches the same screen as the first: the camera
   is probed at state 4 again rather than at 2, so the runtime runs its
   configuration and builds its depth table a second time.
6. **The first `NUI: XamNuiCameraRememberFloor` line follows the start-up
   `XamNuiCameraElevationSetAngle(-25)`** (`d` about 1400-1500), and after it
   the driver neither searches nor steps up: the start-up `0` and the `+4` and
   `+12` of the no-floor branch are gone (see "The block's tail: the
   remembered floor"). The framing's `+22`, -12 + 34.2 for a head cut off at
   the top, can still repeat, as it did before the floor was handed back.

The investigations behind this document used an uncommitted,
environment-gated probe in `nui_state.cc`. That probe has been retired and is
gone from the tree, so where this document quotes what it measured, that is
history, and no line number here points into it.

Errors and warnings are compared against a baseline run of the same recipe, not
against zero. xenia prefixes error lines with `!>` (not `e>`), and the criterion
everywhere in this document is **no new kind and no changed count** against the
baseline. This replay carries 4 pre-existing error lines of 3 kinds -- two
`ResolvePath(UPDATE:\) failed` from the guest's own update-directory probe and
two `undefined extern call` lines -- and 8 warning lines of 6 kinds.

Reverse-engineering helpers live in the Kinect plan workspace
(`.superpowers/sdd/.../xex_tools.py`, `ppcdis.py`, `stfs_list.py`) and are not
part of the tree.

### Logging what the title sees during play

A step to the side, a lean or a ball hit is not something xam is asked about.
The title works it out from what its own runtime hands it: the skeleton's
joints with their depth, the floor plane, and the player mask, the silhouette
of whoever is tracked. The runtime hands the same things to xam with message
0x2B002 (see "Message table"), so xenia can show what the title is being given
without touching the title. When a game does not read a movement, this is the
log that says whether the runtime saw it. The Kinect Guide's recogniser keeps a
trace of its own, at Debug with `--nui_log_messages=true` (see "The Kinect
Guide").

`--nui_log_play_frames=<N>` (default 0, which is off) logs, on every N-th
0x2B002 frame, at Info, one group of lines; 30 is about one group a second.
With it off nothing is read or logged, and the answer to the message, the
Kinect Guide and the `HUD skeleton frame` lines are the same either way. The
lines carry the frame's number, the same one the `HUD skeleton frame` lines
count. There is one line for each skeleton the tracker holds as tracked, then
the floor's, the player mask's and the depth's:

```
NUI: play frame 2730: id 45 position (0.057, 0.116, 2.011) hip (0.046, 0.167, 2.067) head (0.049, 0.727, 1.979) hand L (-0.173, -0.114, 2.087) R (0.316, 0.563, 1.456) foot L (-0.143, -0.609, 2.293) R (0.115, -0.538, 2.214)
NUI: play frame 2730: floor (-0.021, 0.988, -0.152, 1.285) gravity (-0.000, 0.988, -0.156, 0.000) tilt -9
NUI: play frame 2730: mask 320x240 pitch 768: 12346 pixels, centroid (168.8, 100.7), indices 0 0 0 0 0 12346 0
NUI: play frame 2730: depth 80x60 pitch 256: 4340 non-zero pixels, mean 23736.3, indices 0 0 0 0 0 824 0
```

* **The skeleton line** gives the skeleton's own position and six joints, the
  hip centre, head, both hands and both feet, in the sensor's camera space and
  in metres as the runtime hands them: x to the right, y up, z away from the
  sensor. In the replay the hip is 1.2-2.9 m away, the head 0.53-0.62 m above
  it and the lower foot 0.4-1.0 m below. A joint the tracker did not find
  reads `(0.000, 0.000, 0.000)`; the replay's frame 4080 has the hip so.
* **The floor line** is the floor clip plane the tracker fitted, the unit
  normal and the sensor's height above the floor in metres, then the gravity
  normal and the tilt angle xenia reports to the title at that moment. The two
  normals come from different places, the floor's from the tracker's fit to
  the depth image and the gravity normal from the tilt angle, and they should
  nearly agree, as here (a tilt of -9 degrees gives y 0.988 and z -0.156). A
  floor that drifts far from the gravity normal means the tilt xenia reports
  is not the pitch the sensor had (see "A recording carries no tilt"). When
  the tracker has no floor in view, the runtime should publish the floor it
  remembered instead, turned to the current tilt, where it used to publish
  zeros for want of one (see "The block's tail: the remembered floor").
  That is **[inference]**: a replay cannot show it, because the recordings
  keep the floor in view. Two replays of `user_record_1.xdepth` after the
  change logged no all-zero floor line in 266, against 1 in 153 before, and
  238 of the 266 are planes the title also remembered, so a published
  remembered floor cannot be told apart from the tracker's own fit there.
* **The mask line** counts the pixels of the player-index texture that hold a
  player, gives the mean column and row of those pixels, and counts how many
  pixels hold each index from 1 to 7. With nobody in view it reads
  `0 pixels, no centroid`. A player the tracker only has a position for is
  in the mask too, so a mask line can count pixels in a frame that prints no
  skeleton line.
* **The depth line** does the same for the depth texture, but counts the
  pixels that are not zero, gives the mean of those pixels' words, and counts
  the pixels whose low three bits hold each index.

A line that names a texture but no summary says why there is none: the
texture has no bits, its pitch is too narrow for either stream, or its memory
cannot be read.

**How to read them.** Stand in front of the sensor and move.

* A step to one side should move `hip` x and the mask's centroid column
  together, both rising or both falling; a lean should move the head's x
  before the hip's.
* A jump should move `hip` y, and the head's and the feet's with it, and the
  centroid's row. The columns and rows count from the top left of the image,
  so a body that goes up has a smaller row.
* z is the distance from the sensor in metres. It grows as the person steps
  back, and the mask's pixel count falls.
* The mask's centroid is that of the whole silhouette, so it lies a little
  below the hip in the image; the hip projects to about
  `column = 160 + 290 * x / z, row = 120 - 290 * y / z` in the 320x240 image.
  What matters is that the two follow each other. If the joints move and the
  centroid does not, the mask is not following the body; if the mask moves and
  the joints do not, the skeleton is not. If neither moves, the body did not.

**What the textures are.** Both are locked by the runtime and handed over as
a pointer and a pitch, and both hold 16-bit words, big endian, with each row
padded up to a multiple of 256 bytes. The pitch is all that says which stream
a texture is:

* a pitch of 640 or more (768 in the replay) is the 320x240 depth-plus-index
  image: the depth in millimetres in the high 13 bits and the player index in
  the low three, as a Kinect's own depth frame packs them;
* a pitch of 160 to 639 (256 in the replay) is an 80x60 image of the same
  kind of word, which also carries the index in its low three bits, and
  which was the depth texture in the replay.

In the replay the player mask was the 320x240 stream and the depth texture the
80x60 one; nothing in the message says which texture takes which, so the lines
name the stream (`mask 320x240`, `depth 80x60`) each time. A pitch under 160
fits neither and the line says so. The index in a mask was the skeleton's slot
plus one, not its tracking id, in every play frame of the replay that had a
mask: the person tracked in slot 4 (ids 20, 50 and 92 at different times) was
index 5, and in slot 5 (id 45) was index 6.

**The layout is linear, not tiled.** The tracker's textures could have been
stored in the console's tiled order, which a read row by row would show as a
scatter. They are not: over the 114 play frames of the replay that held both a
tracked skeleton and a mask, the centroid's column follows the column the hip
projects to with a correlation of 0.996 and a mean difference of 3 pixels, and
its row follows with a correlation of 0.935 and sits 9.5 pixels below it on
average, the silhouette's centroid against a joint. No frame was more than 25
pixels off in either.

**A caution.** The summary reads the title's texture memory as it is at that
moment, from the thread that handles the message, while the title's tracker and
the GPU may be writing it. A frame's mask can therefore be a frame behind or
half written, and one count that is off means nothing; look at a run of lines.
The textures are in graphics memory, at addresses such as `0xD44C0000`, a view
of the physical memory whose heap does not report those pages as readable, so
xenia asks the physical heap whether they can be read and reads them from
physical memory. For those views `NuiState::IsGuestRangeReadable`, which the
camera transport uses, is not asked; an address in any other heap falls back
to it. It is unchanged.

### Running without host audio

**No recipe in this document needs sound**, and the verification recipes run
muted (`--mute=true`) anyway. What a title does need is its audio clients
served: Kinect Adventures registers a render driver client during its intro,
and the audio worker calls a client back only while its semaphore has counts,
which the driver gives back one per frame played. Without a driver the client
does not register and the title never leaves its intro movies (a black
screen).

`--apu=nop` gives every client a pacing driver: it has no device behind it,
throws the samples away and releases one frame every 256 / 48000 s (5.333 ms),
as a device playing the frame would. The title runs as with a working, muted
device -- the replay recipe above, for instance, reaches the same screens with
the same error and warning kinds as with XAudio2:

```
xenia_canary.exe <iso> --apu=nop --nui=replay --nui_replay=<file> \
    --nui_log_messages=true --nui_tilt_override=<deg> --mute=true
```

Each such client logs `APU: pacing client without a host device at 48000 Hz,
256 samples per frame` (Info).

The same driver is the fallback for each audio render client whose driver the
chosen backend cannot create, for example when the Windows audio engine is down
and XAudio2 logs `IXAudio2::CreateMasteringVoice failed`. Instead of failing
the registration, xenia paces that client silently and logs one Warning per
client:

```
APU: XAudio2 could not create a driver for client 0 (the host's audio device is unavailable); pacing the client silently instead
```

The media player that plays a title's XMP music falls back the same way when
the driver it sets up for a song does not start, so the title's music does not
stop the title either. It logs one Warning each time:

```
APU: XAudio2 could not create a driver for the media player (the host's audio device is unavailable); pacing its music silently instead
```

Either Warning means that run has no sound and nothing else is wrong with it:
compare its errors and warnings with a baseline after setting aside these
Warnings and the backend's own failure lines (the `CreateMasteringVoice` error
above), or pass `--apu=nop` to take the host's audio out of the run
altogether. When the backend's driver is created, nothing changes.

### Testing the tilt motor

`tools/kinect_motor_test.ps1` tells a working motor from a dead one in about
a minute, with no xenia involved (close xenia first: the runtime lets one
process own the sensor). It opens the sensor through `Kinect10.dll` the way
the backend does, sweeps the motor through 0, +15, -15, +27, -27 and 0 (or
the angles given with `-Angles`), and after each command prints what the
runtime answered, how long the call blocked, the angle the runtime reads back
and the head's accelerometer sampled every 250 ms, so a twitch shows as well
as a move:

```
powershell -NoProfile -ExecutionPolicy Bypass -File tools\kinect_motor_test.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File tools\kinect_motor_test.ps1 -NoCommands -Watch 20
```

The second form commands nothing and only prints the accelerometer for 20 s:
press the head up or down gently while it runs. A healthy head sits on a worm
drive and barely gives, so stop if it resists; one that swings freely and
holds wherever the hand leaves it has lost its gear train, and one that
resists and never moves on a command has a dead motor or drive stage. The
transcript goes to the TEMP directory (`-LogDir` moves it).

On the development sensor (2026-09-28) every command was accepted after
0.9-4.6 s, the accelerometer stayed at -19.8 degrees through the whole sweep
and the runtime's own read-back said -20 after each, while the hand moved the
head from -19.2 to -7.6 and it settled at -14.8 where it was left (open
question 12). xenia reports the accelerometer's angle, so a title still works
from the truth with such a sensor: aim the head by hand before starting
(level, or a few degrees down at 0.6-1.2 m), and press (Y) at the title's
auto-tilt hint if its searches are in the way.

For comparison, an Xbox 360 Kinect on the same host the same day answered
each command after 1.0-3.4 s (the runtime blocks for the move, so the longer
waits are the longer moves) with the head within a degree of the target: the
sweep 0, 15, -15, 27, -27, 0 read back -0.7, 13.7, -14.6, 27.2, -27.6 and
-0.5 degrees from the accelerometer, and -1, 14, -15, 26, -27 and 0 from the
runtime's own read-back. That sensor opened and ran with the SDK installed;
whether the runtime alone accepts an Xbox 360 sensor was not tested.

## Known limitations

Things that work, with a bound on how well they are known. None of these stops
the title; each is a place where the evidence runs out.

* **The count a title-defined close procedure is handed can be wrong in
  both directions.** xenia counts a reference taken with
  `ObReferenceObjectByHandle` against the object's first handle, where the
  console keeps pointer references apart from handles. A close that races
  such a reference on another thread therefore hands the close procedure a
  count above 1, and the NUI runtime's procedure takes its "not the last
  handle" early return and skips the stream teardown. Kinect Adventures
  fetches and releases its frames on its main thread and closes its streams
  afterwards from two worker threads, and on the replay every one of the
  ten close-procedure calls received 1; another title could meet the race.
  The count can also undercount: `NtDuplicateObject` gives a second handle
  its own table entry and count, so closing either of two handles to one
  object passes the close procedure a 1 ("last handle") while the other is
  still open, when the console's per-object count would be 2.
* **A title-defined type's delete procedure is not run, and neither is its
  free procedure.** xenia keeps no pointer count for guest objects, so it
  never learns when the last reference to one goes; the first such type
  with a non-zero `delete_proc` that is closed says so once at Debug. The
  object's memory is never given back, as before. The NUI stream type's
  `delete_proc` is 0.
* **The LZX decompressor has been exercised on exactly one real stream.** The
  ST database inflates to **691 blocks and 22,614,016 bytes**, identically in
  every run ever made, and that figure is the whole of the `LDI*` exports'
  real-data coverage. The unit tests cover the shim's edges, not another
  title's stream.
* **The runtime's camera stop path has never run.** Kinect Adventures issues
  camera request **code 2 in no run, ever** -- the runtime sends it only after
  device states 6 or 7, which xenia never reports -- and xenia's window close is
  `std::quick_exit` with the orderly shutdown `#if 0`-ed out upstream
  (`xenia_main.cc`), so `~Emulator()` and `NuiState::Shutdown()` never run
  either. A `WM_CLOSE` at 60 s exits in 0.473 s with code 0, but it does not
  reach the guest's drain loop at 0x82d2648c. What can be said is an argument
  from the code and is offered as one: a stop takes both rings back with
  `TakeAll`, which leaves the queues open, and every taken-back request is
  completed with `X_STATUS_CANCELLED` in `CompletePendingRequests`, so the
  runtime's in-flight counters do reach zero. **Ending the title is a second
  way in, and it is covered**, in two halves either side of
  `KernelState::TerminateTitle`'s guest-thread kill loop. **Before** the loop,
  `NuiState::OnTitleTerminating` puts the camera into its terminating state --
  every new request is answered `X_STATUS_DEVICE_NOT_READY` rather than
  `X_STATUS_PENDING`, and no feed may be started -- and then stops and joins
  the frame feed. The join has no timeout, so it has to happen while the
  title's threads are still alive: a thread the loop has terminated at a guest
  safe point can still own a guest lock, and a feed inside a completion routine
  that blocked on such a lock would never come back. **After** the loop and
  before the modules are unloaded, `NuiState::OnTitleTerminated` drops what the
  title left queued *without* completing it, puts the camera and the per-title
  state back so the next title configures from scratch, and leaves the
  terminating state. The dropped requests are never completed on purpose: the
  completion routine lives in the module being unloaded, and its thread is
  already gone. Because the feed is joined before the kill loop, nothing calls
  into the guest after the kernel has started shutting the title down. The
  whole path is reached by File > Close and by a save-state restore -- both of
  which are `#ifdef DEBUG` in `emulator_window.cc`, so a release build has no
  menu item and no hotkey for either, and the app's own window close still
  bypasses the lot.
* **Linear filtering of a wide 1-D texture is half a texel off hardware.** The
  texel-centre correction that makes point sampling of the 307,200-texel ring
  exact shifts linear filtering by half a texel; it is inherent to the approach
  and evidenced on one title. A pre-divide remap would make both exact.
* **The CPU-written mask ones are argued to be GPU-visible, not traced.** The
  `kConstantOne` fill's visibility to the next draw follows from the call chain;
  no GPU capture has confirmed it directly.
* **Reading the packed one-bit destinations back costs about 25% of NUI-loop
  throughput** (the 0x2B002 rate falls from 7,662 to 5,761 a second), and it is
  not yet known to be unnecessary: no guest CPU code was found reading
  `ExemplarFGData`, but three `LockRect`'d textures remain unidentified, so the
  read-back stays.
* **The Vulkan one-bit packing path has never been run.** It compiles and
  mirrors the D3D12 path line for line; every Kinect run to date is D3D12.
* **The shared-GPU changes are exercised by one title.** The branch changes two
  paths every title can reach: the wide 1-D texture remap and clamp, whose row
  cap was raised to 128 (`texture_cache.cc`), and the rule that keeps a
  memory-exporting pixel shader's draw under multipass (`draw_util.cc`). A
  census of every other title on the development machine -- Halo: Reach,
  Perfect Dark Zero, Fuzion Frenzy 2, Rio, GoldenEye 007, Hydro Thunder
  Hurricane, Raskulls and Doritos Crash Course, 60 s each to their first
  screen, plus Halo 3 for 90 s -- found **no** 1-D texture wider than 8,192
  texels and **no** kept memexport pixel draw, measured with a temporary log
  line on every entry into the wide 1-D path (it fired on Kinect Adventures
  alone, at 14,400, 307,200 and 786,432 texels). None of those titles enters
  the changed code, so none can show a regression in it, and none did. The
  paths are therefore verified only by Kinect Adventures' ST shaders, the one
  workload known to reach them; a title elsewhere that binds a 1-D texture
  wider than 8,192 texels, or exports from a pixel shader under multipass,
  would be the first to exercise the change outside this title.
* **The plane order is verified for this title only.** Plane 0's nibble bit is
  measured from 4D5308ED's own vertex shader and planes 1-3 are inferred from
  its classifier (above). The other title xenia names for
  `k_DXT3A_AS_1_1_1_1`, **4D53085B** (Halo: Reach), authors blocks with planes
  1-3 set and would confirm or refute the inference; the census booted it to
  its title screen for 60 s without a single one-bit-plane resolve, so the
  inference stands unconfirmed.
* **The tilt status block's axes and non-zero flag values are inferred.** Which
  accelerometer leg sits at +0x24 and +0x28, and what a non-zero `status_flags`
  means, come from the driver's arithmetic rather than from a console. xenia
  sets only the `& 3` moving bits; no known bit says "cannot get there". The
  tail's layout (the remembered plane, a flags word, the remembered
  accelerometer) is read off the runtime's use of it the same way.
* **A remembered floor is not dropped when the stand moves.** The tail hands
  back the last floor the title remembered, with the accelerometer of that
  moment, until the title remembers another, and the title does so only while
  its tracker sees a floor. A stand raised, lowered or set down at a slant
  while no floor is in view leaves the driver aiming for the old floor until
  one is seen again (see "The block's tail: the remembered floor").
* **The tilt is measured only with the Kinect backend and a 1.8 runtime.**
  xenia reads the sensor's real accelerometer through the per-sensor interface,
  on a thread of its own (see "Where the angle comes from"). When the interface
  is missing or fails its check, after any call of the tilt thread has hung
  (a motor command included), or with
  `--nui_accelerometer=false`, it falls back to the requested-angle model: the
  angle the motor last accepted, and a block synthesised from it, which the
  runtime's driver sees "arrive" one poll after every command -- so a motor that
  stalls, is blocked or is rate-limited is then invisible to both xenia and the
  title. The symptom in a live log is the floor plane's pitch disagreeing with
  the reported angle by more than a few degrees.
* **A head that cannot reach the title's targets keeps the auto-tilt driver
  sweeping.** On the development sensor it reaches none, and with the measured
  angle the driver sweeps further: 26 commands in 150 s against 13 with the
  accelerometer off. Those runs were made while xenia still left the block's
  tail zero, and the sweeps were the driver's no-floor search, which the
  driver skips once it has a remembered floor; whether a head that cannot
  reach the absolute targets still draws repeated commands from the framing
  has not been seen live. Each command blocks the tilt thread for about a
  second, whether or not the head moves; that used to stall the depth pump
  too (about 26 of that second's 30 frames, 26.7 frames per second over the
  sweep), and since the commands moved to the tilt thread it costs the depth
  feed nothing (`t9elive2`, `t9elive2off`, `t9elive3` and the full sweep in
  `t9elive4`: 35 commands, 30.1-30.3 frames per second after each). What
  remains is that the accelerometer is not read while a command is in
  flight, which the block's moving bits cover, and the settle window only
  stops a repeat of the same target inside 3 s, while the title changes
  target on most steps and repeats one only about 7 s later.
* **Closing the sensor can wait for the tilt thread**: up to 3 s when a motor
  command is in flight, and up to 1 s more if the thread then fails to leave,
  inside the pump's own 5 s bound. After a hang the sensor is not shut down at
  all (see the hang guard).
* **Under `--nui=any` an attached sensor is opened for every title.** The
  Kinect backend opens the depth stream as soon as the sensor is ready,
  whatever is running: its frames are published whether anything reads them
  or not, the angle is read once at open, `KinectInitialized` is set and the
  guest is told that a sensor is ready. Only the tilt motor and the
  accelerometer wait for a title to ask for them (see "Where the angle comes
  from"). Opening the sensor on a title's first use instead is left open: a
  title asks whether a sensor is present before it uses one, and opening one
  takes seconds. `--nui=nop` keeps the sensor closed.
* **On a replay, whether and when the player binds depends on the tilt.**
  Without `--nui_tilt_override`, the reported angle follows the title's own
  commands while the recording's pitch is fixed, so the bind comes and goes:
  observed runs promoted the engagement machine at about 60 s, at about 80-85 s,
  or not at all, on builds before and after unrelated GPU changes alike. That
  timing is therefore **not** a verification criterion. With the override set to
  the recording's pitch the bind is held from about 58 s until the recorded
  person leaves. A recording that carried its own tilt would remove the need for
  the override altogether, and that is the open follow-up.
* **The HUD skeleton-frame parse has no unit test.** `HandleHudSkeletonFrame`
  needs a `KernelState` and the kernel suite links only fmt, mspack and
  xenia-base; the message's layout is pinned by `static_assert` and by
  `nui_messages_test.cc`, and the parse itself is covered by the replay run's
  `NUI: HUD skeleton frame` lines.

## Open questions

1. The exact unit of the calibration parameters. The 32767 ceiling of the
   *registration* pair rules out millimetres and the shader's own scale is
   inside the compiled Xenos microcode (0x8203e033, 0x8203e7e3), so centimetres
   remain a deduction: `kLutUnitsPerMm = 0.1` in
   `src/xenia/nui/nui_depth_convert.h` is the one line that expresses it. The
   ring's byte order and the raw value's placement are no longer open - both
   are decoded from the fetch constants above.
2. **Answered, and kept here as the summary it turned into.** The tracker does
   process frames: it segments, fits skeletons, reaches `eTrackingState == 2`
   and publishes them with 0x2B002, and the title binds them to a player feed
   and leaves its attract page (see "Where the title stands today"). Three
   things had to be right for that, and any one of them alone stops it dead:
   `XamNuiCameraElevationGetAngle`'s two outputs in the right order, 0x2B002
   answered `X_E_SUCCESS`, and the read-back the tracker's GPU results come
   home through (see "The engagement chain" and "GPU read-back"). The live
   session answered what the title does after the play-space page: it
   reaches its menu (the cursor is covered in item 10, confirmed only on a
   replay of this recording, not on the live session itself).
3. What the code-25 timing values other than `+36` mean, and the thirteen
   code-11 doubles; the frame feed answers one frame period and zeros for the
   rest of the timing, and uses the parameter path (code 14) for depth.
4. What a console's Kinect Guide does with the rest of 0x2B002. Mostly
   answered: the message's fields are decoded, and xenia now has a minimal
   guide (see "The Kinect Guide").
   - It answers `X_E_SUCCESS` while the guide is closed.
   - For the guide's lifetime it answers `0x8301000B`, "the system HUD has
     taken this skeleton", on the frames that hold the player who opened it.
   - In that case it writes that player's id into the first engaged-id field
     and 0 into the second.

   Three things are still unknown:
   - What a real xam draws with the locked depth and player-index textures.
     They are presumably the silhouette its guide shows; xenia draws neither.
   - Whether a console fills the second engaged-id field. The runtime keeps
     both in globals that no code in this title was found to read.
   - What the title's own path to the guide expects of xam. That path is its
     script's `ShowSystemGuide`, which ends in `XamShowNuiGuideUI` and is
     still a stub; `play_7` called it once.
5. Message 0x2B00A's three floats, and the tilt status block's unmeasured
   parts: the values 3/5/6/7 the title reports through
   `XamNuiCameraTiltReportStatus`, the meaning of `status_flags & 4` and `& 8`,
   the accelerometer axis assignment at +0x24/+0x28, and the tail's layout
   and what its flags word's bit 0 means, all of which are read off the
   driver's arithmetic rather than a console (see "Known limitations").
6. Whether the colour ring must be fed for the title to progress (the runtime
   queues it but the ST path only consumes depth); xenia feeds it a constant
   black YUV 4:2:2 image.
7. What xam answers to 0x2C00C, 0x2A005 to 0x2A008 and 0x2C009 beyond
   "success" (for 0x2A008, what stamp a console hands back once it holds a
   profile's biometric data), and whether the identity thread needs anything
   else before the title tolerates a running NUI (the identity callback
   registered with 0x2C009 is 0x82d31f18; it has not been exercised).
8. Whether the hardware packs a partly covered block row of a one-bit
   destination. The FGDataHi L1 and L2 destinations are packed as **20x7**
   blocks because the guest's own `RB_COPY_DEST_PITCH` says pitch 32 by height
   7 while its scissor is 80x60, for a level whose texture is really 10x8 -- and
   the true 10x8 lives only in the texture's fetch constant, which the resolve
   path never sees. So the height register bounds the count before the
   round-up to whole blocks can matter, and whether a console packs that eighth
   block row from the register's semantics for block formats, or sees the same
   seven, is unknown. The tracker works either way.
9. Which three textures the tracker `LockRect`s. Until they are identified, the
   packed one-bit destinations have to be read back, at the throughput cost
   recorded under "Known limitations"; if none of them is one of the 22 one-bit
   masks, the read-back for GPU-packed one-bit destinations can go.
10. **Answered: why the hand cursor was never drawn.** The cursor's position
    writer (`0x82a67a38`) runs only after the title has fetched a frame from
    each of the two NUI image streams its UI opens -- a 320x240
    depth-plus-player-index stream and an 80x60 stream -- and two gaps in
    xenia's Ob layer stopped that. The runtime creates its stream objects
    with an object type of its own (`0x8381E234`), and xenia (1) refused
    every `ObReferenceObjectByHandle(handle, 0x8381E234, ...)` that
    `NuiImageStreamGetNextFrame` and `NuiImageStreamReleaseFrame` begin
    with, because it compared the caller's type only with its own host
    types (1,654 of 1,654 fetches in one replay), and (2) never ran the
    type's close procedure `0x82D2AB00`, the only code that puts a closed
    stream's slot count back, so the streams' first close, at the
    player-model promotion, left every later open answering "already open"
    (`0x83010003`). Both are fixed for every title-defined type (see "Guest
    object types: the Ob layer"). On the replay the menu's streams open,
    every fetch succeeds, the position writer runs from the moment they
    do, and a hand cursor follows the recorded hand on the `START` page and
    highlights the emblem it rests on. Whether a hold-to-select works is
    untested: nothing is selected on the replay, which ends on the `START`
    page, and the recording holds the arm out horizontally rather than
    doing the tutorial's reach-forward hold.
11. **Future work, a project of its own: the Xbox avatar.** Kinect Adventures'
    menus are built around the player's avatar (`USpringfieldUIReflection`,
    the mirrored figure), and xenia has none to give: `XamAvatarInitialize`
    fails unless `--allow_avatar_initialization=true`, and every `XamAvatar*`
    export is a stub (`xam_avatar.cc`). With the flag the title keeps its
    avatar, asks for assets (`XamAvatarGetAssetsResultSize` answers 0/0,
    `XamAvatarGetAssets` fails) and carries on without faulting, so the avatar
    is cosmetic for this title's menus: the hand cursor never depended on it
    (item 10). The games are another matter: River Rush steered only with the
    flag on (sessions 10 and 12, see "Playing"), where a blank avatar stands
    in, so the flag is needed to play even without assets. A real avatar
    needs the console's asset packages --
    meshes, textures and animations that are system content xenia does not
    ship -- delivered in the binary format the title's own statically linked
    avatar library parses, through the twelve exports this title imports
    (Initialize, Shutdown, GetManifestLocalUser, GetAssetsResultSize,
    GetAssets, LoadAnimation, GenerateMipMaps, ManifestGetBodyType,
    SetCustomAsset, GetMetadataRandom, GetMetadataSignedOutProfile and its
    Count). Either the user's own console's packages or clean-room assets in
    that format would do; both are a project of their own and are not
    attempted here. Serving real assets would also retire the title patch
    that Reflex Ridge needs today (see "The avatar" under "Playing").
12. **Answered: the development sensor's tilt drive is broken**, not the
    runtime and not xenia. Through 26 commands from -25 to +23 the head
    stayed at about -20 degrees by both the accelerometer and the tracker's
    floor fit (`t9elive`), and the standalone `tools/kinect_motor_test.ps1`
    (2026-09-28, "Testing the tilt motor") showed the same with no xenia in
    the loop: every `NuiCameraElevationSetAngle` from -27 to +27 returned
    success after 0.9-4.6 s, the accelerometer never left -19.8 degrees, and
    the runtime's own `NuiCameraElevationGetAngle` answered -20 after each
    (it reports the measured angle). The accelerometer itself works: pushed
    by hand, the head's reading followed it from -19.2 to -7.6 degrees and
    settled at -14.8, where the hand left it. A head that holds whatever
    angle it is put at is no longer coupled to its motor, which also explains
    the rest angle drifting between sessions (8.2-8.8 degrees down on
    2026-09-18, 16.8-20.7 now). What that leaves unseen on a live sensor is
    the tilt loop's settling, which so far has only been seen on the replay.
    An Xbox 360 Kinect whose motor does work (its sweep is under "Testing
    the tilt motor") is now at hand for that check; its sweep also confirmed
    the tilt sign in motion, commanded +27 reading +27.2 through the same
    formula.
13. **Answered: the tilt targets after the play space is found were the
    driver's no-floor fallback.** The first live session on a sensor whose
    motor works (`play_6`, the user about 2.7 m away) swept the head once
    (-25, -17, -7, +3, +4, +4) and settled, where the earlier sessions swept
    -25, -17, -7, +3, +4 or +8 and started again from -25 without end. After
    that the runtime commanded +12 after the first guide, +8, and +16 at the
    raft game's start, where the feet leave the frame and the user tilted
    the stand by hand. Every one of those targets is what the driver does
    when the tilt status block's tail says no floor was remembered, which it
    always did while xenia left the tail zero (see "The block's tail: the
    remembered floor"): it searches blind, then adds
    `round(atan2(margin, 2200))` to a base that every move resets to 0,
    with a margin from the runtime's table at 0x8381e324 (0, 150, 300 mm):
    +4 for 150 mm and +8 for 300. So +4 = 0 + 4, +8 = 0 + 8 or 4 + 4,
    +12 = 4 + 8 and +16 = 8 + 8, and none of them depends on the user or
    the room; worked through on paper, this reproduces every command of
    sessions 6 and 8. Whether the +8 steps are the 300 mm margin or two
    150 mm steps in one request is not settled **[inference]**: after the
    change every request seen on the replays aims with 150 mm. With the
    floor the title had just handed `XamNuiCameraRememberFloor` (`d` =
    1238-1433 mm in sessions 8 and 9), the same code aims absolutely,
    `floor(atan((margin + 1800 - d) / 2200) * 180 / pi - 22.3654 + 0.5)`:
    at `d` = 1400 that is -12 at start-up, -8 for 150 mm and -5 for 300 mm
    (at `d` = 1238, -8, -4 and -1), and it does not search again. xenia now
    hands the floor back, and on the replay of the user's session the
    command after the guide is -6 where it was +12 (see "The block's tail:
    the remembered floor"). The remembered floors of sessions 7-9 also put the
    sensor 1.16-1.44 m above the floor, not about 1 m, and a floor fitted
    straight to session 8's recorded millimetre depth agrees (1.40-1.44 m).
    What the session measured beside that: the floor fit's pitch sits 1-3
    degrees shallower than the accelerometer's at -7 and -17, and reads about
    +2 at +12, where no floor is in view. Still to be seen live, on the
    Xbox 360 sensor: one -25 at start-up, then about -12, no further
    searches, about -8 after the guide (-5 if that request used 300 mm), and
    the feet staying in the frame.
