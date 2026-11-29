# Progression cached after Baal (1.14d)

The lobby's create-game form (`GAMELIST_CreateGameForm`, `0x445FF0`) enables the difficulty buttons from the selected character's cached save flags (`+0x1EF`, progression in bits 8..12): an expansion character needs progression 5 for Nightmare and 10 for Hell (classic: 4 and 8). The client writes that cache in only a few places: character select (`MAINMENU_StartSelectedCharacter`, from the realm's character list), a downloaded save (`SCMD_SaveCharacter`, open and TCP/IP games only), classic Diablo (`CGAME_SetClassicGameCompleted`, 4 x (difficulty + 1)), and, on leaving an expansion game whose Baal end cinematic played, `CGAME_AppModeEnterGame` at `0x44F6DB`:

```
shl eax, 0Ah        ; eax = difficulty
add eax, 500h       ; progression = 5 + 4 * difficulty
```

That uses classic's four acts per difficulty. The server (`CLIENTS_UpdateCharacterProgression`, `0x538680`) stores act + 5 x difficulty for an expansion character: 5 / 10 / 15 after Baal against the client's 5 / 9 / 13. Normal matches (difficulty 0), so Nightmare unlocks at once; after Nightmare Baal the client holds 9, and a character that stays in the Battle.net lobby cannot create a Hell game until it is re-selected. The Battle.net chat and realm packets never refresh the cache.

At startup the eight bytes are checked and replaced in place, through `WriteN`, with

```
lea eax, [eax+eax*4+5]   ; 5 + 5 * difficulty
shl eax, 8
nop
```

so the cache matches the server. Nothing jumps into the replaced range; hook removal restores the original bytes. Scripts that re-select the character after Nightmare Baal keep working.

The congrats-screen intercept (P9 in `hooks/Intercepts.cpp`, `SetMaxDiff`, after reference d2bs) also writes progression 10 after a non-Hell Baal, but only from the screen's `D2GFX_EndScene` call (`0x44EBEF`). `CGAME_CongratsLoop` reaches that call only on a pass that draws (`D2GFX_EndCutSceneReturnSceneState` is 0 and `D2GFX_BeginScene` succeeds), and P8 makes the loop leave after its first pass, so a first pass that does not draw leaves the 9 in place. The patch above fixes the value at its source either way.

Validation: site, encodings and the server formula inspected in IDA; a 1.14d simulator party run where a character finishes Nightmare Baal and creates a Hell game from the lobby without re-selecting.
