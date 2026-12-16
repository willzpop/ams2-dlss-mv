# ams2-dlss-mv

Two things for Automobilista 2:

- **AMS2 Launcher**: picks AMS2's own anti-aliasing, with an explanation of each
  choice, then starts the game. No ReShade or DLSS needed.
- **DLSS 5 experiments (on hold)**: AMS2 has no DLSS of its own. Its neural
  rendering (NR) runs through ReShade + dlss5-bridge, which makes up its motion
  vectors. The add-ons here work out real ones from the game's cameras. They run
  in the game, but the image quality with NR was never good enough to keep.

Download both from [Releases](https://github.com/willzpop/ams2-dlss-mv/releases/latest).

## Launcher

Run `AMS2 Launcher.exe` with AMS2 closed, pick a preset or your own mix of MSAA,
temporal AA, SMAA/FXAA, supersampling and motion blur, then press **Start AMS2**.

- It writes those five values to `Documents\Automobilista 2\graphicsconfigdx11.xml`
  and starts AMS2 through Steam. Nothing else in the file changes.
- **It switches ReShade off**: if `dxgi.dll` is in the game folder, it's renamed to
  `dxgi.dll.off`. Rename it back to use ReShade again.
- Your own presets are saved in `my-presets.ini` next to the launcher.
- It expects AMS2 in Steam's default folder. For another one, start it with
  `--game "<AMS2 folder>"`.
- Build: `launcher\build.cmd` (the C# compiler that ships with Windows).

## DLSS 5 experiments

- `src/camera_mv.cpp` + `shaders/`: **AMS2 Camera MV**, a ReShade 6.8 add-on for
  triple screens. It reads each screen's camera and depth, and gives dlss5-bridge
  real camera motion vectors and a full-width depth buffer. Other cars only get
  the camera's motion, not their own.
  - **Ctrl+Shift+V** switches the motion vectors on/off to compare. Settings:
    `<AMS2>\ams2-camera-mv.ini`; log: `<AMS2>\ams2-dlss-mv\camera_mv.log`.
  - Install: `ams2-camera-mv.addon64` in the AMS2 folder and
    `shaders\AMS2_CameraMV.fx` in `reshade-shaders\Shaders`, with its technique
    enabled. Switch ReShade's own Generic Depth add-on off, and set `ofa_grid=0`
    in `dlss5-bridge.cfg`.
- `src/recon.cpp`: **AMS2 Camera Recon**, a ReShade 6.8 add-on (D3D11). It
  records two consecutive frames: every constant buffer write
  (Map/Unmap, UpdateSubresource), constant buffer binds, render target / depth
  binds, viewports, depth clears, pipeline binds and draws. Captures go to
  `<AMS2>\ams2-dlss-mv\snap_NNN.bin`.
  - **Ctrl+Shift+M** takes a capture. One is also taken every 60 s (at most 5)
    in case the key is missed.
  - Each constant buffer bind also records what the bound slice held at that
    moment (up to 4 KB per slice), read from the buffer's last Map. Buffers
    over 64 KB aren't recorded on Map.
- `tools/analyse_snap.py`: reads a capture and lists camera-matrix candidates.
  `python -I tools/analyse_snap.py <snap.bin> [--dump BUFHANDLE] [--dsv=HANDLE] [--rows=N]`
  - `--dsv=` picks the depth buffer (hex handle) instead of the largest one;
    `--rows=` sets how many candidates are listed (60 by default).
  - Older captures (recon v1) still read.
- `src/nr_hotkey.cpp`: **AMS2 NR Hotkey**, a small ReShade add-on that turns
  DLSS 5 neural rendering on and off in game. **Ctrl+Shift+N** toggles it
  (it flips `stage=` in `dlss5-bridge.cfg` like the script below), and
  "NR: on" / "NR: off" shows near the top of the centre screen for 2 s.
  - Settings: `<AMS2>\ams2-nr-hotkey.ini` (`ams2-nr-hotkey.ini` here is the
    default; the add-on writes it if missing), re-read about once a second:
    `Hotkey=` (toggle), optional `HotkeyOn=` / `HotkeyOff=`, written like
    `Ctrl+Shift+N`, `Alt+F9`, `F10` or `Ctrl+Num1`; `OsdSeconds=` (0 = no
    text); `OnStage=` (the stage written for on, 3).
  - **It also sets AMS2's own anti-aliasing** (`[antialiasing]` in the ini): all
    off for NR on, and supersampling 3 + FXAA high for NR off. AMS2 reads these at
    launch, so they apply from the next start. `Manage=0` leaves them alone.
  - dlss5-bridge only hooks in if `stage=` isn't 0 when the game starts, so if NR
    was left off the add-on sets it to 3 while loading, then back to 0.
  - Only fires while AMS2 is the window in front. Messages go to
    `ReShade.log` (`AMS2 NR Hotkey: ...`), including a WARNING for a shortcut
    it can't read.
  - The text is a separate click-through window that never takes focus; it is
    created on the first switch and costs nothing while hidden. AMS2 must be in
    borderless mode (it is: `windowed="2"`).
  - Install: copy `build\ams2-nr-hotkey.addon64` and `ams2-nr-hotkey.ini` to
    the AMS2 folder. Revert: delete the `.addon64`.
- `tools/dump_views.py`, `screens.py`, `trace_views.py`, `replay_copies.py`: more
  readers for the captures (which buffers and cameras each pass used, and a replay
  of the depth-copy rules). `tools/test_aa_profile.cpp` tests the anti-aliasing
  writer on a copy of the settings file.
- `tools/toggle-nr.ps1`: turns DLSS 5 (dlss5-bridge + neural rendering) on or
  off while AMS2 runs, by switching `stage=` in `dlss5-bridge.cfg` (3 = on,
  0 = off); the bridge re-reads it about once a second.
  `powershell -File tools\toggle-nr.ps1 [toggle|on|off]`. It expects AMS2 in
  Steam's default folder: edit `$cfg` at the top if yours is elsewhere.

## Build

Needs Visual Studio Build Tools with the C++ workload. Run `build.cmd`; it
makes `ams2-camera-mv.addon64`, `ams2-camera-recon.addon64` and
`ams2-nr-hotkey.addon64` in `build\`.
Copy an add-on next to AMS2's ReShade DLL (the game folder) to load it.

## Third-party

`third_party/reshade` holds the ReShade add-on headers (BSD 3-clause, see its
`LICENSE.md`).
