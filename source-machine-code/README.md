# Source machine code: notes

What is known of the game's own code, so that nothing has to be worked out twice. Everything here is in our own
words. The decoded listing itself is the game's and is **not** in this repository: `tools/list_machine_code.py`
makes it from your own copy.

Addresses are offsets in the image of update v1.01 (`llvm-objdump -d out/game/eboot.elf`); in the running game they
are 0x40000000 higher. "60" says what the 60 FPS mode does with it (`src/runtime_game.c`).

## The frame

| Address | What it is | 60 |
| --- | --- | --- |
| 0x1f680, 0x1f870, 0x1fab0 | the main loop's parts; the second updates screens, sound, play time | |
| 0x1f9b0(0) | is the game paused? | |
| 0xab5108 | the time: +0x10 step in seconds, +0x24..+0x38 pauses, +0x58 mode (2 = 30, 1 = 60), +0x60 frame number | mode, step |
| 0xba1b70 | the mode the game is in: 8 title, 0xa battle, 0xd loading, 0x18 trap menu | |
| 0xbcae50 | the pad: +4 held, +8 pressed, +0xc pressed or repeated, +0x10 let go, +0x74.. rumble (counts frames, 0x37e220) | rumble |
| 0xbcaef0 | which button confirms | |

## Scripts

| Address | What it is | 60 |
| --- | --- | --- |
| 0xd5000 | runs a script on to its next frame | |
| 0xb49960.. | the tables of functions scripts can call (`Se::StepRequest`, `Time::GetTime`) | |
| 0x3770 | a character's script: +0xc frames run, +0x10 frames due | every 2nd |
| 0x150660, 0x1d41f0 | a story scene's script, and its portraits' moves | every 2nd |
| 0x7332a0, 0x731280, 0xb76bd0 | a trap's number to its script, that to a file, that to its path | log |

## Traps, doors, stage machines

| Address | What it is | 60 |
| --- | --- | --- |
| 0x110190, 0x110210 | all of them, first and second pass (0x10ca70 hits, 0x120130 the actors, 0x1120f0 stage objects) | every 2nd, drawn in between |
| 0x11ae70 | one actor. +0x20 place, +0x144 serial, +0x198 number, +0x19c part of another, +0x1b0 state, +0x1b4 time, +0x1b8 flags (2 as if paused, 0x40 also in a special scene), +0x4d50.. four holds of 0x90, +0x50b0 the next | |
| 0x11d090 | does this trap hold this character? | yes, until its next turn |
| 0x118690, 0x1182a0 | puts a held character in place; lets go | |

## Characters

| Address | What it is | 60 |
| --- | --- | --- |
| 0xbbde48 | +0x28, +0x28: the first; +0xa6c0 the next | |
| a character | +0 place, +0x6d0 state (0x8000 caught), +0x810 and +0x7d0 its actions, +0x840/+0x848 flags, +0x8b8 the trap that hit, +0x8e0 the trap that holds, +0x934 action number, +0x12d0 its combo, +0x2150 bit 0 the player | |
| 0x2613a0, 0x252da0, 0x2540d0, 0x256640 | events of a character: hit, held, let go | |
| 0x9350, 0x9440, 0x9670 | the combo: time left (seconds), reset, a hit | |
| 0x2c22f0 | the enemies' decisions, in whole frames | 1 and 0 in turn |
| 0xd9bf0 | the sound of a footstep | log |
| 0x305e0 | what is in effect on the player for a number of frames | every 2nd |

## Camera and scenes

| Address | What it is | 60 |
| --- | --- | --- |
| 0xb9fb08 | the cameras: +0xc0 the one in use (+0x10 from, +0x20 to), +0xb4 frames left of a fade between two | half steps |
| 0xce40 | the camera that moves from place to place: +0x128 frames gone of +0x12c | half steps |
| 0xb3e0, 0xfb60, 0x10f30 | cameras that follow | half steps |
| 0x2ac20 | what stops a battle to show something: battle (0xbc8860) +0x50, state at +0x14 | |
| 0x2c8d3, 0x243970 | Devil's Eye: state 7 the camera goes there (15 frames, blur 0xce390), 8 to 10 the panel (0x1bcb80) | through the camera |
| 0xbc0998 | the battle's data: +0x628 bit 0x80 an introduction is on | |
| 0xd1a80 | captions at a scene's start, +0x60 their frame | counts every 2nd |

## Screens

| Address | What it is | 60 |
| --- | --- | --- |
| 0x36dc60, 0x36d2b0 | updates all screens; one screen (its table's +0x10, always given 1/30 s) | every 2nd |
| 0x191e60 | the marks on characters | every frame |
| 0x223c50, 0x224160 | advances a Flash movie; has it finished? | whole frames |
| 0x15a1b0 | a list of choices: +0x34 state (1 wiped in, 2 stands, 3 wiped out), +0x78 the lines (0x550 each, first their movie), +0x2af8 how many, +0x2afc the chosen one. 0x15ac50, 0x15b0b0, 0x15af70 give a line its movie IN, LOOP, OUT | with the screens |
| 0x16c6f0 | the combo display: a line stays 60 frames, the total 90 | with the screens |
| 0x225110 | text, with the scrolling of a long one | with the screens |

## Files

| Where | What it is |
| --- | --- |
| `FILE_PS4/archive00.lnk` | `K300`, the number of files at +8, then from +0x20 for each 32 bytes: offset, size, size in the archive, compressed. A compressed file is zlib streams of 16 KiB, each after a 32-bit size (bit 15: compressed), padded to 16 bytes. `archive00.h` beside it has the names in order |
| a `.g1t` | pictures: +12 the offset of a table of offsets (from the table), +16 how many. Each: type at +1 (0x62 is BC3), width and height as powers of two in the halves of +2, more header if the high half of +7 is not 0. BC3 blocks in 8x8 groups, Z order inside |
| 13, 14 `FONT_TSUKUBRDGOTHICSTD_D` | the text's letters: 19 sheets of 1024x1024 in cells of 49, and their table: from +32 for each letter sheet, column, row, width; at the offset in +12 the letter of each UTF-16 character |
| 2329 `COMMON_WINDOW` | the message window: 0 and 1 its halves, 4 and 5 the ornament lit and dim, 7 and 9 an answer and the chosen one, 13 a line, 14 an arrow. The settings page is drawn with these (`gpu/shim/deception_art.cpp`) |

## Picture

| Address | What it is |
| --- | --- |
| 0x27c720, 0x288be0 | what of each model is drawn: marks at model +0x220 (+0xc0 the other frame): 4 out of view, 0x40 casts no shadow, 0x10 too small; then the lists to draw from, of 60 models. A model is linked at +0x730, the first at *0xbc05b8 +0x9408 |
| 0x433cf0 | whether a model's shadow can reach the picture; the light (*0xbc0988 +0x38) has its direction at +0x390 |
| 0x2936f0 | the last pass over the scene; its values are in the block *0xbc0980: +0x30 its own FXAA (contrast needed, least contrast needed, sharpness, reach), which `finish_step` turns off while the settings' FXAA or SMAA is on |
| 0x39ad10 | makes the render targets, 1920x1080 |
| 4096x4096 pass | the shadows. The light's box is fitted to what the camera sees and the game cuts off what stands out of its front; the runner does not (`vk_pipeline_cache.cpp`), so pillars keep their whole shadow |
