SpyroNX test 9 - first speed work for the normal clock
=====================================================

What test 8 showed (your 27-minute run, up to level 2)
- Normal game speed: the clock fix worked.
- In the levels at 1785 MHz: 23 fps on average. Quiet spots reach 30; busy level 2 scenes with lots
  on screen drop to 14-16. The time per frame grows with how many things are drawn.
- Almost all of that time is the game's own code running on the Switch's CPU. The drawing part
  (our renderer) is about 7 ms of a 35-70 ms frame.

What's different in test 9
- It now STARTS AT THE NORMAL CLOCK (1020 MHz), because that's the goal. Minus + ZR still switches
  to 1785 and back.
- The game's code reads and writes its memory a little faster (every read and write of the game
  goes through this).
- The renderer reuses the texture answers from the draw before (that part was about 3 ms a frame).
- A profiler: while you play a level, it writes down where the game spends its time. It saves that
  to logs/profile.txt on the SD card. That file tells Claude which parts of the game to rewrite next.

Honest expectation
- This will NOT be a locked 30 at 1020 yet. Expect it to be faster than test 8 would be at 1020
  (test 6 got about 10 fps there), but probably somewhere around 12-18 in the levels.
- 30 at 1020 needs the game to do about 3 times less work per frame. The profile from this run is
  what shows where to cut.

What to copy
- Only spyronx.nro (from the SpyroRecomp folder here) into /switch/SpyroRecomp/ on the SD card.
  The shader file from test 7 stays. (Or just tell Claude "copy it".)

How to run it: same as before (hold R on a game, pick "SpyroNX test 9").
Quit: hold Minus + Plus for 1 second (this also saves the profile).

What to do
1. Play a level for at least 5 minutes at the normal clock (don't press Minus + ZR), ideally the
   same parts as last time, including a busy part of level 2 if you can get there.
2. Optional: afterwards press Minus + ZR and play a few minutes at 1785 to compare.
3. Quit with Minus + Plus, plug in, and say "check the log".
