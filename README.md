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
- `tools/analyse_snap.py`: reads a capture and lists camera-matrix candidates.
  `python -I tools/analyse_snap.py <snap.bin> [--dump BUFHANDLE]`

## Build

Needs Visual Studio Build Tools with the C++ workload. Run `build.cmd`; it
makes `build\ams2-camera-recon.addon64`. Copy that next to AMS2's ReShade DLL
(the game folder) to load it.

## Third-party

`third_party/reshade` holds the ReShade add-on headers (BSD 3-clause, see its
`LICENSE.md`).
