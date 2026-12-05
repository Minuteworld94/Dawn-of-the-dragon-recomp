SpyroNX test 12 - FPS counter, Back fixed, faster videos, no more clock fight
==========================================================================

What test 11 showed (your runs)
- Normal clock (1020 MHz): 20.5 fps on average in the level (test 10: 16.6). Lighter areas 26-27.
- 1785 MHz (Minus + ZR): 28.8 fps (test 10: 26.2).
- With your sys-clk profile: SpyroNX kept forcing the CPU back to 1020 MHz every half second and
  sys-clk kept putting it back. sys-clk's log shows 703 clock changes in that one run. It still
  felt smooth to you, but the clock kept dropping.
- The intro videos: the renderer spent 32 ms of every video frame converting the video picture.
  On top of that the game decodes the video itself. Result: about 10 frames a second at 1020 MHz.

What's different in test 12
- SpyroNX no longer touches the clock at all. sys-clk (or the system) decides. The log and
  speed_report.txt now show the CPU, GPU and memory clocks. The results are split into "normal"
  and "overclocked" by the clock the CPU was really running at.
- Minus + ZR still switches 1020 / 1785, but only works when no sys-clk profile is on.
- Recomp Settings has a new row, "FPS counter" (Off / On, Off to start with). On shows the frame
  rate in the top-left corner of the picture.
- Back in Recomp Settings works now. It was being ignored on the Switch.
- The menu-walking test bot is gone: the game waits on the title screen for you. (Your old
  env.txt on the SD still turns it on, but test 12 ignores that line.)
- Intro videos and the main menu's moving background: the picture conversion is about 8 times
  faster (tested on the PC, same output byte for byte). It should take about 4 ms per frame on the
  Switch instead of 32.

Honest expectation
- Videos: smoother, but probably not full speed yet. Decoding the video (the game's own Bink
  code) still takes most of each frame at 1020 MHz. Overclocked should be clearly better.
  This test records where that decoding time goes (logs/profile_video.txt), so the next step
  can target it.
- In-game speed: the same as test 11 at the same clock. Overclocked it should now stay at
  sys-clk's clock instead of dropping.
- Not yet seen on the Switch: the FPS counter is the first thing drawn on top of the picture
  there. If it doesn't show up, say so.

What to copy
- spyronx.nro (from the SpyroRecomp folder here) into /switch/SpyroRecomp/ on the SD card.
- Optional: env.txt from here, to replace the old one (it only has comments now).
  (Or just tell Claude "copy it".)

How to run it: same as before (hold R on a game, pick "SpyroNX test 12").
Quit: hold Minus + Plus for 1 second (this also saves the profiles).

What to do
1. Watch the intro videos and sit on the main menu for 20 seconds (its background is a video).
2. Open Recomp Settings, turn on "FPS counter", then press Back. Both should work.
3. Play with your sys-clk overclock as usual.
4. Quit with Minus + Plus (not from the HOME menu), plug in, and say "check the log".
