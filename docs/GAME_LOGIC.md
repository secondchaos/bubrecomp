# Game logic of BUBBLE.EXE (reverse engineering notes)

The game logic is executed from the recompiled original code; these notes
document what it does, for understanding and debugging. Addresses refer to
BUBBLE.EXE (PAL, SLES-00448); the function database is
`symbols/BUBBLE_EXE.toml`. Pseudo code was obtained with
`tools/decompile.py` (Ghidra headless) and checked against the
disassembly and against the running program.

## Program structure

`start` (0x80041D80, crt0) → `main` (0x8001C4B4 region): allocates its
buffers with the BIOS heap, initialises graphics, sound and CD, then runs a
**state machine**:

```c
state = title_screen_loop;            // function pointer at 0x80178E24
while (!quit) state();
```

| State function | Screen |
|---|---|
| 0x8001CF5C `title_screen_loop` | logo, colour cycling, cheat input, Start |
| 0x8001E434 | "PUSH 1 OR 2 PLAYER START BUTTON", bonus info, credits |
| 0x80024070 | "BEST 5" high score table |
| 0x80024544, 0x8002478C, 0x8001C6D4, 0x8001D778, 0x8001EA90, 0x800220A0 | attract demo, game, menus/options, round transitions (names to be refined) |

If the menu program passes 1 or 2 as `argv[0]`, `main` starts a game
directly (1 or 2 players).

Every state renders with Psy-Q libgpu (double buffered draw/display
environments, ordering tables) and waits for the next vertical blank with
`VSync(0)`, so the game logic advances once per PAL frame (49.76 Hz).

## Title screen

`title_screen_loop` calls `rand()` once per iteration (the RNG keeps
running while the title is shown) and watches three button sequences with
`fn_8001EA08` (a sequence matcher over the newly pressed button,
0x80178F14). The game's pad word is the BIOS pad buffer read big-endian
(bit 15 Left, 14 Down, 13 Right, 12 Up, 11 Start, 8 Select, 7 Square,
6 Cross, 5 Circle, 4 Triangle, 3 R1, 2 L1, 1 R2, 0 L2). The sequences
(0x80055F3C/4C/5C) are d-pad codes entered on the title screen:

| Message | Sequence |
|---|---|
| "ORIGINAL GAME..." | Right, Left, Up, Down, Up, Down, Up |
| "POWER UP!" | Left, Up, Right, Up, Down, Right, Left |
| "DEBUG ENABLED" | Down, Up, Down, Up, Right, Down, Left, Down, Up, Down |

With debug enabled, pressing **R2** during a round opens the original
*Debug Menu* (`fn_8002D460`, 0x800568BC = enabled flag): Up/Down select a
parameter, Left/Right change it, L2 closes. Changing "Map number" warps to
that round when the menu is closed (used by the tests to reach later
rounds, e.g. round 100).

## Random numbers

The game uses the BIOS `rand()` (LCG `x = x·0x41C64E6D + 0x3039`, result
`(x >> 16) & 0x7FFF`, seed at kernel address 0x9010).

* `new_game_init` (0x800297D0) shuffles the 200-entry **bonus item table**
  at 0x800560BC with 400 `rand()` calls (`shuffle_item_table`, 0x80027F2C).
  Its order therefore depends on how long the title screen was shown.
* At every round start `seed_round_rng` (0x80040D30) calls
  `srand(0xBC6147)`: enemy behaviour inside a round is reproducible.
* Bonus item spawn (0x80028008): the item graphic is
  `rand() % 10 (+10 or +20 depending on the item timer 0x80055FF0)`.

## Tuning parameters (debug menu)

The table at 0x800568C0 has entries `{name, variable, max << 16, step}`;
the defaults are the initial values in the executable. Units are 1/256
pixel per frame (speeds) and 1/256 pixel per frame² (gravity).

| Parameter | Variable | Default | Used by |
|---|---|---|---|
| Bubbled time | 0x80057310 | 1500 | `bubble_trapped_timer` 0x80036574 |
| Bubbled flash | 0x80057312 | 100 | |
| Bubbled Velocity | 0x80057314 | 12 | `bubble_float_update` 0x80036FCC |
| Bubbled Max Vel | 0x80057316 | 112 | `bubble_float_update` |
| Bub max xspeed | 0x8005728A | 256 | `player_update` 0x8002E390 |
| Bub inc xspeed | 0x8005728C | 64 | `player_update` |
| Bub slow xspeed | 0x8005728E | 16 | `player_update` |
| Bub jump height | 0x80057290 | 1024 | `player_update` |
| Gravity | 0x80057288 | 48 | player and enemy movement |
| Bub fall max | 0x80057292 | 512 | `player_update` |
| Shoe max/inc/slow xspeed | 0x80057294/96/98 | 64/64/64 | added while the speed shoe is active |
| Shoe jump height / gravity / fall max | 0x8005729A/9E/9C | 384/48/128 | |
| Robot walk/fall/jump freq/height | 0x800572D0.. | 256/256/32/688 | `enemy_robot_update` 0x80033A68 |
| Ghost walk/fall/jump/fire delay | 0x800572D8.. | 256/256/32/688/16 | `enemy_ghost_update` 0x800353DC |
| BugB walk/fall/jump/fire delay | 0x800572E4.. | 256/256/32/688/16 | `enemy_bugb_update` 0x80033E0C |
| Dwarf walk/fall/jump/fire delay | 0x800572F0.. | 256/256/32/688/16 | `enemy_dwarf_update` 0x80034DFC |
| Rock / FireBall / Bottle / Laser speed | 0x800572E2/EE/FA/0E | 256/512/512/384 | projectiles |
| Blubba max X/Y | 0x800572FC/FE | 256/320 | `enemy_blubba_update` 0x80034A68 |
| Teddy max X/Y | 0x80057300/02 | 256/128 | `enemy_teddy_update` 0x80034638 |
| Spring max X/Y | 0x80057304/06 | 128/384 | `enemy_spring_update` 0x80034348 |
| Invader max X/Y, fire delay | 0x80057308/0A/0C | 384/256/64 | `enemy_invader_update` 0x800359D8 |
| Map number, Bub/Bob lives | 0x80176770, 0x80176B18, 0x80176AE8 | | |
| Collision boxes, Display Airflows | 0x80056890, 0x80055FEE | 0 | debug drawing |

## Player update (0x8002E390)

For each player object the function

1. copies the movement parameters into the object (max x speed → field 0x13,
   x acceleration → 0x15, deceleration → 0x19, jump impulse → 0x1B,
   maximum fall speed → 0x14, gravity → 0x0E); when the speed-shoe flag
   (bit 3 of the player state word at +0x12) is set, the "Shoe" values are
   added;
2. handles special states (death, round transition, bubble ride) and
   returns early for them (`fn_800308C8`, `fn_8002FD6C`, `fn_80030464`,
   `fn_800303B0`);
3. reads the player's pad word (port 1 → 0x8017751C from 0x80178F14,
   port 2 from 0x80178F18) and applies horizontal acceleration/deceleration,
   jumping and bubble firing (`fn_8002F1CC` and the following blocks).

## Enemies

The enemy update routines use the developer names from the debug menu:
Robot (the wind-up enemy of round 1, arcade "Zen-chan"), Ghost, BugB,
Dwarf, Blubba, Teddy, Spring, Invader; projectiles Rock, FireBall, Bottle,
Laser. Each routine walks, falls under gravity and decides to jump with the
"Jump Freq" probability and "Jump Height" impulse; shooters use their
"Fire Delay".

## Bubbles

A trapped enemy floats inside a bubble for "Bubbled time" frames, flashes
during the last "Bubbled flash" frames and escapes angry afterwards.
Bubbles follow the round's airflow map (set up by `airflow_setup`,
0x80027BE4) with velocity "Bubbled Velocity", limited to "Bubbled Max Vel".

## Open points

* The remaining state functions, the score/extend/bonus logic and the
  "secret" rooms still need names.
* The three cheat sequences are built at run time (pointer structures at
  0x801682E8, 0x801766F0, 0x801766F8); their button lists are not yet
  extracted.

## Best 5 / name entry

The best-5 table lives at 0x80055FA4 (5 entries of 12 bytes: score as u32,
round + 1 as byte, a flag byte, 3 initials; default 30000 each). After
game over `name_entry` (0x800232A0) inserts the player's score if it
reaches an entry, shows "ENTER 1UP/2UP INITIALS !" and lets the player pick
three letters with Left/Right, each confirmed with Cross. No memory card is
used, so the table resets at power-on.

## Ending

The round state function (`round_state`, 0x8001C6D4) runs the round until
the enemy counter (0x80055FEA) is 0 and a 500-frame delay has passed. If
the game flag word 0x801767E4 then has bit 0x1000 (boss defeated) set,
`ending` (0x80025470) clears the objects and plays the closing scene; with
both players in the game it continues with the true ending
(0x80025BF4: "1000000PTS!!", "HAPPY END!!", "... IT'S LOVE AND FRIENDSHIP
!"), otherwise with "CONGRATULATIONS – BUT THIS IS NOT A TRUE ENDING!" and
"YOU ZAPPED TO ....." (0x800257AC) back to an earlier round. The tests reach
both endings by setting these two variables 400 frames into round 100
(`--poke "801767E4|=00001000@400" --poke "80055FE8=00000000@400"`).

## Frame loop of a round

`round_state` (and `demo_loop` for the attract demo) run one iteration per
displayed frame, in this order:

1. `frame_begin` (VSync), `frame_draw_sync`, `flip_buffer_index`,
   `put_buffer_envs` – double buffering;
2. `read_pads` – pressed/held words for both players (the demo replaces them
   with recorded input via `demo_input`);
3. `clear_ot`, `draw_playfield`, `draw_airflow_overlay`, `hud_update_scores`;
4. game logic: `round_special_spawner`, `round_timers`, `item_timer_tick`,
   `update_objects` (every object's own update function: players, enemies,
   bubbles, items, projectiles), `hurry_monster_spawn`, `object_collisions`,
   `bubble_chain_bonus`, …;
5. `objects_to_sprites`, `round_scroll_in`, `debug_draw_collision_boxes`,
   `draw_current_ot` (the GPU draws while the next iteration starts).

All objects live in one linked list (`g_object_list`, 0x8017B440): +4 next
object, +0xC type (0 = free), +0x18 update function; `spawn_object(x, y,
type)` allocates one. Music is played with `music_play(tune, loops)` through
libsnd (SsSeqOpen / SsSeqPlay on the tune table at 0x80059BE8).

In the attract demo the instruction pages ("BASIC SKILL ...") are rendered
by `demo_text` at loop counts 0, 250, 650, 900 and 1050: a `memset` of the
20 KB text bitmap, text rendering and an upload. These frames are the
heaviest of the demo – in the original the one at count 250 runs over the
frame budget and costs a lag frame (the recompilation is ≈2 % faster there
and does not drop it yet, see TESTING.md).
