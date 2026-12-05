SpyroNX test 14 - just the .nro and the .iso
=============================================

What changed
- The shaders are now inside spyronx.nro. spyro_shaders_nx.bin is not needed any more (the old
  one on your SD card is simply ignored; you can delete it or leave it).
- New PC program: SpyroNX-Setup.exe. Drop the game's .iso on it (or double-click it and pick the
  .iso). It checks the disc is the right version, unpacks the game and makes an "SD card" folder
  next to it with switch\SpyroRecomp\spyronx.nro and switch\SpyroRecomp\game\. Then you copy the
  "switch" folder to the top of the SD card. spyronx.nro has to be next to SpyroNX-Setup.exe
  (it is, in this folder).
- If the game's files are missing on the Switch, SpyroNX now says to use SpyroNX-Setup.exe.
- Nothing else in the game changed since test 13.

What was tested (on the PC)
- SpyroNX-Setup.exe on your real ISO: unpacked in about 1 minute; all 417 game files are
  byte-identical to your extracted copy (the Xbox 360 system update folder is left out on
  purpose - the game doesn't use it). The "wrong file", "nro missing" and "already unpacked"
  cases show the right messages.
- Not tested yet: the new spyronx.nro on the Switch (it should run exactly like test 13, with the
  shaders read from inside it), and the program's own windows by a person (the tests answered its
  questions automatically).

What to copy for your own test
- Your SD card already has the game in /switch/SpyroRecomp/game/, so you don't need the setup
  program: only spyronx.nro (from the SpyroRecomp folder here) into /switch/SpyroRecomp/.
  (Or just tell Claude "copy it".)
- Want to try the setup program anyway? Drop the .iso on SpyroNX-Setup.exe in this folder. It
  only writes into a new "SD card" folder here, never to the Switch.

How to run it: same as before (hold R on a game, pick "SpyroNX test 14").
Quit: hold Minus + Plus for 1 second.
