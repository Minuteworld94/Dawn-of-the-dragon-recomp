**The scuffed Switch port.** Spyro: Dawn of the Dragon running natively on a modded Nintendo Switch: the same recompiled game and plume renderer, drawing through deko3d. Very experimental.

It plays the game as it came on the Xbox 360: 720p, 30 FPS cap, no MSAA, the original effects. Tested on an original (Erista) Switch, docked, at 720p.

### How fast
- With **sys-clk at 1785 MHz CPU, 921 MHz GPU, 1600 MHz RAM**: 30 fps where not much is going on, dips into the 20s (as low as 18) when a lot is going on.
- At the stock 1020 MHz CPU: about 20 fps.

### You need
- A Switch that runs homebrew (Atmosphere), your own copy of the game as an Xbox 360 disc image (**.iso**, the USA/Europe disc), and a Windows PC for the one-time setup.

### Setting it up
1. Unzip the download and **drop your .iso onto `SpyroNX-Setup.exe`**. It checks the disc, unpacks the game and makes an `SD card` folder.
2. Copy the `switch` folder from inside `SD card` to the top of your Switch's SD card.
3. Hold **R** while starting any game, then pick SpyroNX in the Homebrew Menu.

The game's shaders for the Switch GPU are built into `spyronx.nro`, so there is nothing else to make or download. More details are in the `README.txt` in the zip.

### Known issues
- No sound yet.
- Frame drops in busy places, even overclocked.
- Intro videos and the main menu's moving background run below full speed.
- No achievements popup or list, no Customize controls screen.

Windows and Linux builds are unchanged: use the 2.5 hotfix (Windows) and 2.6 (Linux) downloads.
