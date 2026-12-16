# Breezehand 0.10.6 - User Release Notes

## Highlights

- A cheat made with an off value (Breeze beta129.07, Breeze Studio 0.23) puts
  the game's own value back when you turn it off in Breezehand.
- Code-patch cheats under a C4 extended key now get the game's code back when
  turned off too.

## What You Will Notice

### Turning a cheat off can put the game's value back

A cheat that sets a speed or a multiplier holds it while it is on. Turned off,
dmnt only stops writing, so the game kept the cheat's value until something in
the game set it again. On Eclipse: Edge of Light, Move speed x2 left the
player's move scale at 3.0 after it was turned off; the game's own value is
1.5.

Such a cheat can now carry its off value in a block after its code that never
runs:

```
[Move speed x2 (off: normal)]
580F0000 0327D270
580F1000 000000A0
580F1000 00000020
400E0000 00000000 40400000
A4EF0200 000002D4
C046E5E0
400E0000 00000000 3FC00000
A4EF0200 000002D4
20000000
```

When you turn the cheat off, Breezehand follows the cheat's pointer chain as
the game is now (the player found now, not the one found when the cheat was
made) and writes the off value once: here 1.5. If the chain cannot be read (no
player in this scene), nothing is written. Breezehand uses the same code as
Breeze (`off_block.hpp`, copied from Breeze's core).

### Code-patch cheats under a C4 key

A code-patch cheat wrapped in a `C4` extended keypress (instead of an `8`
key) was not recognised, so turning it off left the patch in the game. It now
gets its instructions back like any other code-patch cheat.

## Compatibility Notes

- Cheats without an off block behave exactly as before; every cheat VM skips
  the block, so the cheat runs the same on older Breeze and Breezehand.
- Breeze beta129.07 and Breeze Studio 0.23 make cheats with an off value.

## Upgrade Note

Replace all six overlays: `breezehand.ovl`, `breezehand_light.ovl`,
`bookmark.ovl`, `breezehand_watch.ovl`, `editcheat.ovl`, `editcheatk.ovl`.
