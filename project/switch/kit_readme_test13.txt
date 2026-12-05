SpyroNX test 13 - the FPS counter actually shows
================================================

What went wrong in test 12
- The FPS counter setting worked (it was saved as On), but nothing appeared. On the Switch the
  achievements overlay is a do-nothing stand-in, and the real one is what starts each frame of
  on-screen extras. So the counter drew into a 0 x 0 area (all of it cut away), and its pieces
  were never cleared. They piled up a little every frame: a slow memory leak while the counter
  was On.
- Test 13: the stand-in now starts that frame like the real one. Nothing else changed.

What test 12 showed (your run)
- Back in Recomp Settings works (you went in and out several times).
- SpyroNX no longer fights sys-clk: the clock went 1020 -> 1581 -> 1785 and stayed there.
- With 1785 MHz and memory at 1600 (you changed it during the run): 29.7 fps on average in the
  level, mostly a locked 30.
- Intro videos at 1581-1785 MHz: 26-34 frames a second, against about 10 in test 11 at 1020 MHz.

Honest expectation
- The counter should show in the top-left corner as "30 FPS" with a dark box behind it. It is
  still the first time anything is drawn over the picture on the Switch. If it still doesn't
  show, or shows in the wrong place, say so.

What to copy
- Only spyronx.nro (from the SpyroRecomp folder here) into /switch/SpyroRecomp/ on the SD card.
  (Or just tell Claude "copy it".)

How to run it: same as before (hold R on a game, pick "SpyroNX test 13").
Your FPS counter setting is still On from test 12, so it should appear by itself.
Quit: hold Minus + Plus for 1 second.
