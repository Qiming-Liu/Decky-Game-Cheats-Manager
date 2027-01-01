# Original trainers on a real device

A cheat can show as on and do nothing: under FEX on ARM every one that changed code did,
until 1.0.7. So before a release, check on a PC (or Deck) and on an ARM device that
trainers and tables change what they should. This needs no save, no play and little space:
only the game's main program is copied.

1. Take games you own, of different kinds, and original trainers of different makers from
   the catalog: FLiNG's, others' programs, and cheat tables.
2. `python3 hold.py game.exe held/game.exe` makes a copy that opens but never runs. For a
   Unity game with `GameAssembly.dll`, name that file after it and copy it beside.
3. Build `watch.c` (see its top) and put `watch.exe` and a `watch.cfg` beside the copy.
4. Add the copy to Steam as a non-Steam game, set the trainer in DeckyGCM, start it.
5. Do the same on the PC and compare both `watch.txt`: the same places must change on
   each key. Jump targets differ, as memory is given out differently. Give a large game's
   trainer time to search: two minutes for 270 MB of code on a tablet.
6. For a table, put `CMD` in `watch.cfg`, switch each entry in the panel and write a new
   number to `watch.cmd` after each switch. On: the place its script searches for changes,
   without an error in the panel. Off: the original bytes are back.

This shows that the right places are changed. That a change also takes effect needs code
that runs: `tests/native/notice.c` has such a game for Wine. On ARM, use a real game and
look at health or money.
