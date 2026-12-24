# Testing

## 1. Unit tests (`./build/bb_tests`, `ctest`)

No game data needed. They cover instruction semantics (division by zero,
multiplication, unaligned loads/stores, memory mirrors, cache isolation),
timers, the HLE kernel (allocator layout, rand), the GTE (RTPS, division
overflow flags, NCLIP, AVSZ3, LZCR, IRGB/ORGB) and the GPU rasterizer
(fill, sprite edge rules, triangle top-left rule, textured sprites with CLUT
and transparent texel 0, VRAM transfers).

## 2. Reference comparison (`tools/refcompare.py`)

The original game runs in **Beetle PSX** (Mednafen, built locally as a
libretro core, interpreter CPU, software renderer) driven by
`tools/refhost.py`; the recompilation runs headless. Both get the same
input script (`tests/input/round1_full.txt`): phases are aligned on RAM
conditions instead of absolute frames,

1. boot loader / menu frame counter (0x80041974) reaches 100 → skip intro,
   select Bubble Bobble,
2. BUBBLE.EXE's VSync counter reaches 64 → Start, START GAME, 1P start,
3. the round seeds its RNG (`srand(0xBC6147)`, kernel word 0x9010) → play.

At the last sync point the 200-byte bonus item table is copied from the
reference (its order is derived from the free-running RNG and therefore
from loading times, see TIMING.md). Afterwards RAM snapshots (every 20
frames) and screenshots are compared.

### Results (round 1, 1000 frames of play)

* **Game state**: all globals of BUBBLE.EXE and the complete heap
  (0x80018000–0x801F0000) are identical in every snapshot, except
  * words listed in `EXCLUDE` of refcompare.py: absolute vblank counters,
    libgpu command queue (used when the GPU reports busy), DrawSync/SPU
    poll counters, interrupt stack contents, BIOS event id,
  * the HUD blink counter (0x801767E8, constant offset of 8 frames from the
    title/intro timing) and one counter at 0x80177654 that is set before the
    round,
  * the libsnd sequencer state (0x801775D0, 0x8017764C, …) in single
    snapshots only (sub-frame phase of the timer tick); round 1, the
    2-player game and the round-100 boss were re-verified with the sound
    state included after the timer fix,
  * transient double-buffered sprite scratch (0x8017BC64..) and sequencer
    state (0x80178F80..) in single snapshots (sampling phase within a frame),
  * a graphics buffer at 0x8017C064..0x8017CB88 that is rewritten every 320
    frames; in single snapshots it already holds the next contents in the
    recompilation (identical again in the following snapshot).
  Player, enemies, bubbles, items, score and lives are identical.
* **Frames**: geometry identical; remaining pixel differences are the 5-bit →
  8-bit colour expansion (reference shifts, we replicate the high bits) and
  the bonus item graphics (uploaded to VRAM before the item table is copied).
* **Frame pacing**: the game-frame counter, double buffer phase and DrawSync
  wait match the reference frame by frame (GPU time model).
* **Whole game**: the scripted 1-player game continues until game over in
  both runs at the same time; afterwards the attract demo starts a few
  frames earlier in the recompilation (title → demo transition timing) and
  shows the same rounds.
* **Earlier phases**: boot, legal screens, intro FMVs (timing to the frame),
  menu: visually identical; XA audio envelope correlation 0.98.

## 3. Compatibility checklist

| Feature | Original behaviour | Recompilation | Status | Known differences |
|---|---|---|---|---|
| Boot loader, legal screens | piracy warning, Acclaim/Taito screens | identical | ✔ verified | BIOS logo not shown (HLE kernel) |
| Intro FMVs (Acclaim, Probe, intro) | MDEC 24-bit, 25 fps, XA audio | identical timing and picture | ✔ verified | |
| Intro skip with Start | | | ✔ verified | |
| 3D game selection menu | GTE polygons, cursor | identical | ✔ verified | |
| Bubble Bobble title, colour cycling | | identical | ✔ verified | |
| Main menu (START GAME/OPTIONS/QUIT) | | | ✔ verified | |
| Push start screen, credits | | | ✔ verified | |
| Round intro ("NOW IT IS A BEGINNING…") | | | ✔ verified | sparkle pattern depends on RNG |
| Player movement, jump, bubbles | | state identical to reference | ✔ verified (round 1) | |
| Enemy AI (round 1) | | state identical | ✔ verified | |
| Bubble capture/pop, score | | state identical | ✔ verified | |
| Bonus items | random order per game | same algorithm | ✔ | order depends on boot/load timing (as on hardware) |
| Later rounds via the game's debug menu | warp with "Map number" (`tests/input/round100_boss.txt`) | round 100 boss fight: game RAM identical to the reference for 2400 frames after the warp (until the continue countdown ends) | ✔ verified | `refcompare.py --script tests/input/round100_boss.txt --sync 00009010=83501312`; ending not reached by script |
| Loading pauses (decompression) | round start, game over → title | same length as the reference (14/14, 7/7, 2/2, 54/55 frames) | ✔ verified | see TIMING.md (CPU / BIOS cost model) |
| High score name entry | best-5 scores poked to 0, game over, Right/Left + Cross | "ENTER 1UP INITIALS !", letters change with Left/Right, Cross confirms ("CBE"), table and "today's record" screens follow | ✔ functional | |
| Attract demo | `tests/input/attract_demo.txt` (sync after the demo round has loaded) | game RAM identical to the reference for the first 400 frames | ◐ | the reference drops a frame at demo frame 403 (its CPU + GPU work is ≈2 % larger in that heavy frame) that we do not; afterwards the demo replay diverges |
| Continue screen | after losing all lives | "CONTINUE" counter shown | ✔ functional | |
| Options screen | credits, mono/stereo, sound test | shown and navigable | ✔ functional | |
| 2 player game | 2P joins with Start in round 1 (`tests/input/two_player.txt`), mirrored inputs | game RAM identical to the reference for 1500 frames (known transients only) | ✔ verified | |
| Attract demo | | runs | ✔ visually | |
| Sound effects, music (SPU) | libsnd SEQ/VAB | envelope correlation 0.965 with the reference in round 1 | ✔ verified | Beetle attenuates its output to 75 %, we output the hardware level |
| SPU reverb | debug log of SPUCNT bit 7 / reverb volume / EON | implemented | ✔ n/a | never enabled: Bubble Bobble does not touch it, Rainbow Islands sets voice bits only (master enable and volume stay 0) |
| CD-DA track 2 | | implemented | ✔ n/a | track 2 is a 182 s 1 kHz test tone (`1KHZTONE.WAV`); no program issues CdlPlay (Rainbow Islands only reads the TOC) |
| Rainbow Islands | | boots, title, attract | ◐ | not a goal of this project, not compared |
| PAL timing 49.76 Hz | | exact | ✔ | |
| Lag frames / slowdown | GPU+CPU time | GPU time model | ✔ matches in round 1 | CPU time is an estimate |
| Rainbow Islands gameplay | `tests/input/rainbow_game.txt` (sync on the first frame of round 1) | 119 of 185 sampled frames pixel-identical, 0.16 % pixels differ on average; title/attract sequence within 2–3 frames of the reference (same 225 CD commands) | ◐ | RAM not identical: the boot runs 2–3 frames apart (the reference's CD timing contains random jitter), so the double-buffer phase and object order differ |
| Music in round 1 | ctest `round1_music` (`--expect-audio-from 300`) | audible | ✔ | guards against a silent sound driver: a timer event running more than a period late used to stop timer 2 (and libsnd's tick) for good |
| Controller port (SIO0) | unit test `sio_digital_pad_protocol` | digital pad protocol 0x01/0x42 → 0x41 0x5A buttons, /ACK timing | ✔ | Rainbow Islands reads pads through SIO, Bubble Bobble through the BIOS |
| Controllers, 2 players, hot-plug | | SDL GameController + keyboard | ✔ | analog modes not supported (game is digital) |
| Memory card | not used by Bubble Bobble | – | – | |

Legend: ✔ done/verified, ◐ partially verified, ✘ missing.

## 4. Manual test procedure

1. `./build/bubblebobble`, watch boot → intro (skip with Start) → menu.
2. Select Bubble Bobble, start a 1P game, clear rounds 1–3, lose a life,
   check game over / continue and the high score table.
3. Start a 2P game (Start on the second pad during "PUSH START").
4. Check fullscreen (F11), crop (F2), volume (+/-), controller hot-plug.
