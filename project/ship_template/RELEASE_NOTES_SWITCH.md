**The scuffed Switch port.** Spyro: Dawn of the Dragon running natively on a modded Nintendo Switch: the same recompiled game and plume renderer, drawing through deko3d. Very experimental.

It plays the game as it came on the Xbox 360: 720p, 30 FPS cap, no MSAA, the original effects. Tested on an original (Erista) Switch, docked, at 720p.

### How fast
- With **sys-clk at 1785 MHz CPU, 921 MHz GPU, 1600 MHz RAM**: 30 fps where not much is going on, dips into the 20s (as low as 18) when a lot is going on.
- At the stock 1020 MHz CPU: about 20 fps.

### You need
- A Switch that runs homebrew (Atmosphere), your own copy of the game (extracted Xbox 360 files), and **`spyro_shaders_nx.bin`**: the game's shaders converted for the Switch GPU. That file is made on a PC from your own copy with `project/switch/shaders/build_switch_shaders.py` and is **not included and never shared**, so for now this is for people who can build the project.
- Start it through a game (hold **R** while starting any game, then pick SpyroNX in the Homebrew Menu). Install steps are in the `README.txt` in the zip.

### Known issues
- No sound yet.
- Frame drops in busy places, even overclocked.
- Intro videos and the main menu's moving background run below full speed.
- No achievements popup or list, no Customize controls screen.

Windows and Linux builds are unchanged: use the 2.5 hotfix (Windows) and 2.6 (Linux) downloads.
