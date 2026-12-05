SpyroNX test 10 - 480p and more speed work
==========================================

What test 9 showed (your 10-minute run)
- At the normal clock (1020 MHz): 18 fps on average in the levels; 26-28 in lighter areas, 12-14 in
  busy ones. At 1785: 22 fps in a busy part.
- About 25-30% faster than test 8 at the same clock. Test 9 at the normal clock ran about as fast as
  test 8 did at 1785.
- The profile showed the game's own code spread over hundreds of functions, plus the game's main
  thread waiting on a shared lock about 4% of the time.

What's different in test 10
- 480P: the game is drawn at 853x480 and scaled up to the screen. The picture will be softer.
  Honest note: the Switch's graphics chip was only busy a fraction of each frame before, because the
  slow part is the CPU running the game's code. So 480p by itself probably won't raise the fps much -
  but it's there, and this run will show it.
- The game's code reads and writes its own stack memory without an extra safety check (about 1 in
  5 of its memory accesses; that check was about 2/3 of the work of each of those accesses).
- The game's clock no longer makes threads wait for each other (the main suspect for that lock).
- The renderer skips a memory check per texture per draw, and its once-a-frame texture check
  fetches its data in parallel.
- The profiler now records the whole chain of "who called whom", so this run names the lock and
  the slowest parts of the game.

Honest expectation
- Maybe 10-20% faster than test 9. Not a locked 30 at 1020 yet.

What to copy
- Only spyronx.nro (from the SpyroRecomp folder here) into /switch/SpyroRecomp/ on the SD card.
  The shader file from test 7 stays. (Or just tell Claude "copy it".)

How to run it: same as before (hold R on a game, pick "SpyroNX test 10").
Quit: hold Minus + Plus for 1 second (this also saves the profile).

What to do
1. Play a level for at least 5 minutes at the normal clock (don't press Minus + ZR), including a
   busy part of level 2 if you can.
2. Optional: then press Minus + ZR and play a few minutes at 1785 to compare.
3. Look out for: anything drawn wrong at 480p (gaps, lines, wrong edges, flicker).
4. Quit with Minus + Plus, plug in, and say "check the log".
