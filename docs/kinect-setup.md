# Kinect setup

This guide covers the experimental Kinect support in Xenia Canary Kinect.
Live hardware is supported on Windows. Linux supports replaying a depth
recording or selecting the no-sensor backend. The detailed protocol, settings,
test results, and limitations are in [nui.md](nui.md).

## Live sensor on Windows

The live backend is Windows-only and targets Kinect sensors through the Kinect
for Windows 1.8 runtime. The verified hardware setup is a Windows build, an
Xbox 360 Kinect with its PC power/USB adapter, and the Kinect for Windows SDK
1.8 installation. That installation provides the runtime and drivers. A
runtime-only installation and other sensor models have not received the same
end-to-end verification. Building this emulator does not require Kinect SDK
headers or import libraries; it loads `Kinect10.dll` at runtime.

Use Microsoft's [Kinect for Windows SDK 1.8 distribution](https://www.microsoft.com/en-us/download/details.aspx?id=40278)
for the runtime and drivers. Do not get or redistribute driver or SDK files
from this repository. Close other software that may be using the sensor before
starting the emulator.

Place the sensor where its head can tilt freely, with the whole person visible
in the depth preview. The tested setup places the sensor about 0.6–1.2 m high
and the player about 2.0–2.5 m away. The motor can move the sensor head during
automatic tilt. Do not force it if it resists movement.

## Sign in, or nothing is saved

A title saves your progress only while a profile is signed in: create one, or
sign in, under **Profile > Show Profile Menu** in the emulator's window. The
settings file you pass with `--config` remembers it for the next start.

## Run a live test

Keep this build in its own directory, separate from an existing Xenia setup.
From PowerShell, use your own build and a game image you are authorized to use.
This example selects the tested D3D12 graphics path. The opt-in
[Kinect launch preset](../config-presets/kinect.config.toml) enables avatar
initialization without changing the general default. Xenia writes settings to
the file selected by `--config`, so copy the shipped template into a new test
folder before launching. Use a fresh folder for each test: an existing config
can set separate content or cache paths, affecting storage isolation. These
commands assume the extracted archive directory. For a source build, run from
the repository root and replace `.\xenia_canary.exe` with the path to your built
executable; the preset path is relative to the repository root.

```powershell
$testRoot = ".\kinect-test-data"
if (Test-Path -LiteralPath $testRoot) { throw "Choose a fresh test folder." }
New-Item -ItemType Directory -Path $testRoot -ErrorAction Stop | Out-Null
Copy-Item ".\config-presets\kinect.config.toml" "$testRoot\kinect.config.toml" -ErrorAction Stop
.\xenia_canary.exe "<path-to-game-image>" --storage_root="$testRoot" --config="$testRoot\kinect.config.toml" --gpu=d3d12 --nui=kinect --mute=true
```

The preset sets `allow_avatar_initialization=true`, which is needed for
body-controlled gameplay. You can instead pass
`--allow_avatar_initialization=true` explicitly if you do not use the preset.
For title ID `4D5308ED`, one tester reported live completion of all five
activities. For title ID `373307D9`, see [below](#dance-central-3). D3D12 is the recommended first graphics backend because it is the
route used for that gameplay evidence. For diagnostics, add
`--nui_log_messages=true`. See [nui.md](nui.md) for additional flags and
placement advice.

## Dance Central 3

Title `373307D9` runs from an image of the original disc. In addition to the
live setup above it needs a title-key file, because its songs are encrypted
with keys that a console derives by itself. The file is not included and the
project doesn't provide it; the `title_keys_file` setting describes its format.
Without it the title starts, but its songs don't play.

The settings are in the
[Dance Central 3 preset](../config-presets/dance-central-3.config.toml). From
the extracted archive directory:

```powershell
$dance = ".\dance-central-3"
New-Item -ItemType Directory -Path $dance -ErrorAction Stop | Out-Null
Copy-Item ".\config-presets\dance-central-3.config.toml" $dance -ErrorAction Stop
.\xenia_canary.exe "<path-to-game-image>" --storage_root="$dance" --config="$dance\dance-central-3.config.toml" --title_keys_file="<path-to-your-key-file>"
```

Run only the last line, with `$dance` set, from the second time on. Your progress
is in that folder, provided that you are
[signed in](#sign-in-or-nothing-is-saved). Connect an Xbox controller as well: the title can be steered
by hand, but a window of the emulator can only be closed with a controller,
keyboard or mouse.

### Slow and fast computers

The title aims at 30 frames per second. Two things matter: that the rate is
steady, and that the graphics card doesn't get so hot that it slows itself down.

| Computer | `framerate_limit` in your copy of the preset |
| --- | --- |
| Slow, or a laptop that gets hot | `20`, the preset's value. Tested on a laptop with a Core i7-8750H and a GeForce RTX 2080: a steady 20, while 30 overheated it. |
| Fast | `30`. If the graphics card stays cool, `0` removes the extra limit. Not tested yet on a faster computer. |

If the rate falls below your limit during a song, choose a lower limit and close
the browser and other programs first; the processor has little to spare on the
computer above. Below about 11 frames per second the music can't keep up. The
first time an effect appears, the picture may stand still for a moment while it
is prepared; the result is kept for the next time.

### Two players

Stand side by side, about 2.2 to 2.4 m from the sensor and 1.2 m apart, and
stand still until both boxes at the top have a color. During a song, raise one
hand above your head to join.

### Photos

The game takes photos of you with the Kinect's color camera and shows them after
the song. The camera is on only while a game asks for it, and goes off a few
seconds after the game stops asking. The emulator gives the pictures only to the
game and does not save them itself. Start it with `--nui_color_camera=false` to
keep the camera off; the photos are then black.

### Voice commands

On a screen that shows "Say Xbox", say "Xbox" and then one of the words on the
screen, such as "Dance" or "Perform". The music has to be clearly quieter than
your voice at the Kinect.

The microphones are on only while a game listens, and go off five seconds after
it stops. The emulator gives the sound only to the game and does not save it.
Start it with `--nui_microphone=false` to keep them off. If the game doesn't
react, see [Voice commands](nui.md#voice-commands) in the notes.

## Updating

`tools\kinect_update.ps1` in the package installs the newest release into the
folder it was unpacked to:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\kinect_update.ps1
```

It asks no questions, so a start script can call it before the emulator. It
installs a package only if it arrived completely and its SHA-256 matches the
release's checksum file. Without a network, or while the emulator is running, it
changes nothing. The version before is kept as `xenia_canary-previous.exe`; add
`-Back` to return to it. The version you left is then not installed again, but
the next newer one is. `-Look` only says whether there is a newer version (exit code
2), for a start script that wants to ask first. What happened is in `update\update.log`. Files from the
package are replaced, so change only copies of the presets.

## Replay a recording on Windows

Replay needs no Kinect hardware or runtime. Point `--nui_replay` at a depth
recording you created yourself, and copy the same preset into a different fresh
folder so replay settings, cache and saves stay isolated:

```powershell
$testRoot = ".\kinect-replay-data"
if (Test-Path -LiteralPath $testRoot) { throw "Choose a fresh test folder." }
New-Item -ItemType Directory -Path $testRoot -ErrorAction Stop | Out-Null
Copy-Item ".\config-presets\kinect.config.toml" "$testRoot\kinect.config.toml" -ErrorAction Stop
.\xenia_canary.exe "<path-to-game-image>" --storage_root="$testRoot" --config="$testRoot\kinect.config.toml" --nui=replay --nui_replay="<path-to-recording.xdepth>" --mute=true
```

On Linux, copy the preset into a fresh storage folder and run your built
`./xenia_canary` with `--config` pointing to that copy, alongside the same
`--nui=replay`, `--nui_replay=<path>`, and `--storage_root=<new-directory>`
options. The preset does not select a sensor backend; the `--nui` flag does.

To create a local recording, run the live example with
`--nui_record=".\person.xdepth"`. Recordings can be large (about 18 MB/s).
Depth recordings contain sensor data and may capture people. Keep them local
unless you have permission to share them. A recording does not include sensor
tilt; replay may require
`--nui_tilt_override=<pitch>` to match the recorded session. The recording and
replay commands are described in more detail in [nui.md](nui.md).

## Current limits

One tester reported live completion of all five activities in title
`4D5308ED`. The obstacle activity needs the version-matched external loading
patch described below. A separate optional startup workaround skips forced
selection of the introductory activity; enabling both patch entries together
has not been verified. Neither patch is bundled with the emulator.
The avatar is a translucent stand-in, and the tutorial movies run slowly.
[Voice commands](nui.md#voice-commands) have been checked in Dance Central 3
only. File > Stop Game closes a title without closing the emulator, and the same
title can be opened again afterwards. See [nui.md](nui.md) for the full evidence
and open questions.

## Optional title patches

The external [game-patches pull request #521](https://github.com/xenia-canary/game-patches/pull/521)
is open. Its exact patch payload is publicly readable at this pinned
[Rev 2 patch file](https://github.com/ryantimjohn/game-patches/blob/5a675635196223bb48c0a3e0e7769d67eb36bc36/patches/4D5308ED%20-%20Kinect%20Adventures!.patch.toml).
This is a version-matched external file, not a patch bundled with Xenia Canary
Kinect or a claim that upstream has accepted or released it.

Use it only with title ID `4D5308ED` and the Rev 2 image whose module hash is
`FEF1C9FF272B3BD9`. Download the file from that pinned link, keep the filename
`4D5308ED - Kinect Adventures!.patch.toml`, and place it in the `patches`
folder inside the selected storage root. In the live and replay commands above,
that is `$testRoot\patches` (the same directory passed as `--storage_root`), not
necessarily the executable's folder. Patch loading is enabled by default
(`apply_patches = true`); if the selected config overrides it, set it to `true`.
The file contains two disabled entries:

- Enable **Reflex Ridge loading figure** only if you need the obstacle activity;
  it lets the activity start while avatar assets are unavailable. A tester
  reached a score with this workaround, and a tester reported live completion
  of all five activities.
- **Skip forced River Rush introduction** is an optional startup workaround.
  Leave it disabled unless you want to go to the normal menu instead of the
  forced introduction.

The two entries have not been verified enabled together across all activities.
Both remain disabled in the supplied patch. Do not use it with another image
hash; that version needs a separately matched patch. The loading workaround
does not address the slow tutorial movies.
