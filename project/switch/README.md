# Nintendo Switch port (homebrew, Switch 1) - work in progress (WORK_LOG 165+)

Target: an original, unpatched Switch (Erista) running Atmosphere, launched with the RCM jig;
TV = 720p (the game's own resolution). Homebrew toolchain: devkitPro (devkitA64 GCC, libnx,
deko3d + uam), portable in `TOOLS\devkitpro` (`TOOLS\_scripts\fetch-devkitpro.py`), built with
plain Windows CMake + Ninja through `TOOLS\switch\toolchain-switch.cmake` (no MSYS2).

## Phases
1. **Toolchain + probe** (now): `probe\` = SpyroNX Probe - memory available (title takeover),
   placing memory at chosen spots of a 4 GB window (code memory / physical memory), SD space, and a
   speed test shared with a PC twin (`probe\source\bench.h`, `bench_pc.cpp`).
2. **Speed check without graphics**: the reXglue runtime + the recompiled game on Horizon with a
   placeholder renderer; log the game's frame times. Go / no-go point.
3. **Graphics**: a deko3d backend for plume; shaders converted on the PC (HLSL -> SPIR-V ->
   GLSL -> uam DKSH), fixed texture slots instead of bindless descriptors.
4. **Polish**: controls (Joy-Con / Pro Controller), audio, videos, settings on the SD card, speed.

## Build and test the probe
- Build: `project\switch\build-probe.ps1` -> `probe\out\spyronx_probe.nro` (+ `bench_pc.exe`).
- Send over Wi-Fi: on the Switch open the homebrew menu through a game (hold R while starting a
  game), press Y, then `project\switch\send-probe.ps1 [-Ip <the IP the Switch shows>]`.
- Or copy the `.nro` to the SD card's `switch` folder and start it from the homebrew menu (again
  through a game). Results: on screen and in `sdmc:/switch/SpyroRecomp/probe_result.txt`.
