SpyroNX - Spyro: Dawn of the Dragon Recomp on Nintendo Switch
{VERSION} - "the scuffed Switch port" (VERY experimental)
=================================================================

A homebrew build of the recomp for a modded Switch: the same recompiled game and plume renderer,
drawing through deko3d. It plays the game as it came on the Xbox 360: 720p, 30 FPS cap, no MSAA,
the original effects.

Tested on: an original (Erista) Switch, Atmosphere, firmware 23.5.0, docked, 720p TV.

How fast
- With sys-clk at 1785 MHz CPU, 921 MHz GPU and 1600 MHz RAM: 30 fps where not much is going on,
  dips into the 20s (as low as 18) when a lot is going on.
- At the stock 1020 MHz CPU: about 20 fps.

What you need
1. A Switch that runs homebrew (Atmosphere).
2. Your own copy of the game: the Xbox 360 disc "The Legend of Spyro: Dawn of the Dragon"
   (USA, Europe), as extracted game files (default.xex, the Data folder, ...).
3. spyro_shaders_nx.bin: the game's shaders converted for the Switch's GPU. NOT included: it is
   made on a PC from your own copy of the game and is never shared (see "The shader file").
4. Recommended: sys-clk, with a profile for the game as above.

Installing
1. Copy the SpyroRecomp folder from this zip into the switch folder of the SD card, so the app
   is at /switch/SpyroRecomp/spyronx.nro.
2. Copy your game's files into /switch/SpyroRecomp/game/ (default.xex directly in that folder).
3. Put spyro_shaders_nx.bin into /switch/SpyroRecomp/.
4. Start any game from the HOME menu while holding R, then pick SpyroNX in the Homebrew Menu.
   (The Homebrew Menu from the album does not have enough memory for it.)
If something is missing, SpyroNX says what on its screen.

Playing
- The controller works as an Xbox 360 controller.
- Recomp Settings (main menu: Options > Display Options > Recomp Settings) has VSync, Bloom,
  Lock-on camera and an FPS counter (top-left corner, off to start with).
- Quit: hold Minus + Plus for 1 second. (Results go to speed_report.txt, logs to logs/.)
- Minus + ZR switches the CPU between 1020 and 1785 MHz - only when no sys-clk profile is set.

Known issues
- No sound yet.
- Frame drops to 18-25 fps in busy places, even overclocked.
- Intro videos and the main menu's moving background run below full speed.
- No achievements popup or list, no Customize controls screen.
- Only the first levels have been played on the Switch.

The shader file
The Switch cannot translate shaders while the game runs, so they are converted on a PC:
the game's shader containers (captured while playing the PC build) -> SpyroShaderRecomp -> SPIR-V
-> GLSL -> deko3d shaders, packed into spyro_shaders_nx.bin by
project/switch/shaders/build_switch_shaders.py in the repository. For now that means setting up
the build tools from the repository's README ("Building from source"), plus devkitPro
(TOOLS/_scripts/fetch-devkitpro.py). An easier way is planned.

Source, bug reports: https://github.com/Minuteworld94/Dawn-of-the-dragon-recomp
This is an unofficial fan project, not affiliated with or endorsed by Activision, Etranges
Libellules, Krome Studios, Microsoft or Nintendo. No part of the game is included.
