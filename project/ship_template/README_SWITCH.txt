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
1. A Switch that runs homebrew (Atmosphere), with 7.3 GB free on the SD card.
2. Your own copy of the game: the Xbox 360 disc "The Legend of Spyro: Dawn of the Dragon"
   (USA, Europe) as a disc image (.iso).
3. A Windows PC for the one-time setup, with 7.3 GB free where you unzip this.
4. Recommended: sys-clk, with a profile for the game as above.

Installing
1. Unzip this whole zip on your PC (SpyroNX-Setup.exe and spyronx.nro must stay together).
2. Drop your game's .iso file onto SpyroNX-Setup.exe (or double-click SpyroNX-Setup.exe and pick
   the .iso). It checks the disc, unpacks the game (a minute or two) and makes a folder called
   "SD card" next to it, with everything the Switch needs.
   Windows may warn about SpyroNX-Setup.exe because it is new and not signed: click
   "More info", then "Run anyway".
3. Copy the "switch" folder from inside "SD card" to the top of your Switch's SD card (if Windows
   asks, say yes to merging the folders). You then have /switch/SpyroRecomp/spyronx.nro and
   /switch/SpyroRecomp/game/.
4. Start any game from the HOME menu while holding R, then pick SpyroNX in the Homebrew Menu.
   (The Homebrew Menu from the album does not have enough memory for it.)
If something is missing, SpyroNX says what on its screen. Afterwards you can delete the
"SD card" folder from the PC.
Already have the game's files extracted? Then skip the setup program: put them in
/switch/SpyroRecomp/game/ (default.xex directly in that folder) and copy spyronx.nro to
/switch/SpyroRecomp/.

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

The shaders
The Switch cannot translate shaders while the game runs, so they ship pre-translated inside
spyronx.nro (as the PC release ships them for Direct3D 12): the game's shader microcode ->
SpyroShaderRecomp -> SPIR-V -> GLSL -> deko3d shaders, made by
project/switch/shaders/build_switch_shaders.py in the repository.

Source, bug reports: https://github.com/Minuteworld94/Dawn-of-the-dragon-recomp
This is an unofficial fan project, not affiliated with or endorsed by Activision, Etranges
Libellules, Krome Studios, Microsoft or Nintendo. No game files are included: you need your
own copy.
