SpyroNX test 11 - back to 720p, more speed work
================================================

What test 10 showed (your run)
- At the normal clock (1020 MHz): 17.3 fps on average in a busy section (about 14-18 there),
  24-26 in lighter areas. At 1785: 25.8 on average (20-30).
- About 10% faster than test 9 at the same amount on screen.
- 480p made no difference, as expected: the graphics chip was idle most of each frame. The slow
  part is the CPU running the game's code and preparing the draws.
- The profiler named the lock the game's main thread kept waiting on: the memory allocator's
  lock. Most of that came from the renderer making and freeing a small list for every texture it
  looked up, plus the controller code re-checking for controllers on every input read.

What's different in test 11
- 720p again, as the 360 drew it.
- The renderer no longer makes and frees that list for every texture, and the controller
  re-check runs at most twice a second. That should remove most of the lock waiting.
- Textures: a shared table remembers recent lookups. A texture that hasn't changed for 300
  frames (10-20 seconds) gets re-checked every 4th frame instead of every frame.
- Models: animated models are no longer fully re-checked on every draw (that work was thrown
  away). A model drawn many times in one frame is checked once that frame instead of every time.
- The renderer's "is this memory readable" check remembers the last answer, so most draws skip
  a slower lookup.

Honest expectation
- Maybe 5-15% faster than test 10. Still not a locked 30 at 1020 in busy areas.

What to copy
- Only spyronx.nro (from the SpyroRecomp folder here) into /switch/SpyroRecomp/ on the SD card.
  The shader file from test 7 stays. (Or just tell Claude "copy it".)

How to run it: same as before (hold R on a game, pick "SpyroNX test 11").
Quit: hold Minus + Plus for 1 second (this also saves the profile).

What to do
1. Play a level for at least 5 minutes at the normal clock (don't press Minus + ZR), including a
   busy part of level 2 if you can.
2. Optional: then press Minus + ZR and play a few minutes at 1785 to compare.
3. Look out for: textures that don't update (a wrong or old picture on something that should
   change), or models frozen in a wrong pose. Those would point at the new checks.
4. Quit with Minus + Plus (not from the HOME menu), plug in, and say "check the log".
