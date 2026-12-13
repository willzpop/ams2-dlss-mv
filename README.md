# ams2-dlss-mv

Work in progress: groundwork for real DLSS inputs (camera matrices, then motion
vectors) in Automobilista 2, which has no DLSS of its own. Today AMS2's DLSS 5
neural rendering runs through ReShade + dlss5-bridge with synthesised motion
vectors; this project is the first step towards proper ones.

## What's here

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
- `tools/toggle-nr.ps1`: turns DLSS 5 (dlss5-bridge + neural rendering) on or
  off while AMS2 runs, by switching `stage=` in `dlss5-bridge.cfg` (3 = on,
  0 = off); the bridge re-reads it about once a second.
  `powershell -File tools\toggle-nr.ps1 [toggle|on|off]`. It expects AMS2 in
  Steam's default folder: edit `$cfg` at the top if yours is elsewhere.

## Build

Needs Visual Studio Build Tools with the C++ workload. Run `build.cmd`; it
makes `build\ams2-camera-recon.addon64`. Copy that next to AMS2's ReShade DLL
(the game folder) to load it.

## Third-party

`third_party/reshade` holds the ReShade add-on headers (BSD 3-clause, see its
`LICENSE.md`).
