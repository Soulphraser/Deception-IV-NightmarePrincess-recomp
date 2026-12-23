# Development

How the runner works and how to work on it. Building, tests and packaging are in
[building.md](building.md).

## How it works

The PS4 and the PC are both x86-64, so nothing is recompiled. Deception's `eboot.bin` (KOEI TECMO's
engine, statically linked, with its KTSL2 sound library) is mapped into memory and run directly. What
differs is everything that code calls:

| The game calls | Replaced by |
|---|---|
| PS4 system libraries (kernel, POSIX, threads, files, pad, audio, save data, ...) | C reimplementations in `src/runtime_*.c` |
| GNM GPU command buffers | shadPS4's video core in `gpu/`, GCN shaders translated to Vulkan |

The game image is built from the dump by `run.py` (and by the setup in a release):

1. `scripts/prepare.py` strips the SELF wrapper from `eboot.bin` (the dump must be decrypted) and
   writes `out/game/boot.bin`, its report `analysis.json` and the AppContent profile `content.bin`.
2. `scripts/link.py` links the eboot with the two modules Deception ships in `sce_module`, `libc.prx`
   and `libSceFios2.prx`, into `boot-linked.bin`. Symbols match by NID and library identity, never by
   name; `mov rax, fs:[0]` thread-pointer loads are rewritten to GS (glibc owns FS on Linux).
3. On a CPU without an instruction set the game uses (MOVBE, LZCNT, BMI1), `scripts/isa_rewrite.py`
   lists each such instruction for `src/isa_rewrite.c`, which patches in a stub that emulates it.
4. `deception` maps the image, resolves every import against the C runtime (by symbol name, from
   `src/import_names.inc`) or the GPU core (by NID), runs each module's initializer and enters the
   game. An import with no implementation becomes a trap that prints
   `STOP: first unsupported PS4 import: <name>` and exits.

Every import Deception's modules make is implemented, and only those: a runtime function the
game does not import is not kept. `python run.py check` lists any that are missing (none today).

How the picture and the sound are made is below ([Render resolution and aspect ratio](#render-resolution-and-aspect-ratio), [Audio](#audio)).

## Running from the source tree

Set `DECEPTION_GAME_DIR` to your decrypted dump (or pass `--game DIR` each time):

```bash
python run.py --timeout 20
```

- Without a command, `run.py` prepares `out/game/` if the dump or `scripts/` changed and starts the
  game. The first `STOP:` or `Fault:` line it prints is the next thing to fix. `--timeout` ends the
  run after that many seconds.
- `python run.py check` lists the imports the runtime cannot resolve, by library (full list in
  `out/game/missing-imports.txt`). `python run.py prepare` rebuilds the image only.
- `--update DIR` (`DECEPTION_UPDATE_DIR`) lays the update dump over the game; `--dlc DIR`
  (`DECEPTION_DLC_DIR`) adds a DLC folder.
- `DECEPTION_POKE=<image offset>=<hex bytes>,...` writes bytes into the game image at start, for
  experiments (`src/runtime_game.c`).
- Saves go to `user/` (`--user DIR`), settings to `user/settings.ini`. Shader caches go to
  `shaders/` here, as a release keeps them next to its exe (`DECEPTION_GPU_USER_DIR` moves them).
- Every `settings.ini` key has an environment variable that overrides it, named in
  `settings.example.ini`. A variable left set in a shell keeps overriding the panel:
  `DECEPTION_VBLANK_HZ` prints a warning at start for that reason.
- `DECEPTION_VERBOSE=1` (`log_detail=1` in settings.ini; `run.py` sets it) logs every routine event
  (threads, semaphores, memory maps, module loads, add-ons, audio levels) and the counters at the end.
  Without it the log holds what a report needs (`gpu/shim/deception_log.cpp`): the PC, driver and
  settings, then with the time of day each changed setting, the size the game is drawn at and shown at
  (`Picture:`), screenshots, a `Status:` line a minute and how the session ended. The last session's log
  stays as `deception-previous.log`.
  `run.py` and the debug package's `diagnose/start.bat` turn it on.
- Hang dump: once a frame has been shown, a picture held for `DECEPTION_HANG_DUMP` seconds (default 20,
  `0` turns it off) logs every thread's name, CPU time and frames (`Hang:` lines, innermost first).
  The `--timeout` watchdog prints the same list before it ends a run.

## Development loop

1. `python run.py --timeout 20` and read the first `STOP:` or `Fault:` line.
2. Implement the function in the matching `src/runtime_*.c` export table (`{"name",function}`),
   following the PS4 contract, with a comment that states it. Return "not available" for services a
   PC does not have (PSN, the camera, the companion app).
3. `bash build.sh`, run again.

When an import shows up as a bare NID, add candidate names to `tools/ps4_names.txt` and run
`python tools/name_imports.py out/game --write`: it hashes every candidate (and every name the
runtime already implements) and appends the matches to `src/import_names.inc`. For a fault in guest
code, `python tools/image_info.py flatten <module> out.bin` writes a module as a flat image to
disassemble at the offset the log names, and `python tools/image_info.py got <offset>` names the
import bound to a GOT slot.

## Frame rate

The game runs at 30 FPS, as on PS4: its logic advances one step per flip, and it flips every second
vblank of a 60 Hz video out. The engine also holds a dormant 60 FPS mode
(`DECEPTION_POKE=1f561=7f,1f903=7f,1f589=9090` turns it on: the frame interval it asks for becomes 1
and the branch that keeps 2 is skipped), but that only paces it: the logic keeps its 30 FPS steps, so a two-second
walk covers twice the distance and the menus repeat keys twice as fast. The vblank stays at 60 Hz
(`GetVblankFrequency`).

`game_fps=60` (experimental, `sixty_fps` in src/runtime_game.c) turns on what the engine has for it. Its
time object at 0xab5108 holds a mode at +0x58 (2 for 30 FPS, 1 for 60; the flip rate, frame counts, key
repeat and about 30 functions follow it) and the step in seconds at +0x10, which the game writes as 1/30 at
each frame. With the mode at 1 and the step at 1/60 the game keeps its speed: in a battle the run covers
about 10.5 units a frame instead of 21 and the same distance over the same time, and held keys repeat every
4 frames after 15 instead of 2 after 7. The steps are fixed, so a PC that cannot hold
60 plays in slow motion.

Much of the game counts plain frames, whatever the mode. `pace_hooks` keeps that at 30 steps a second:

- Scripts (coroutines resumed once a frame, natives such as `Se::StepRequest` and `Time::GetTime` in the
  tables at 0xb49960 and on) drive characters' actions with their footsteps (0x3770), story scenes (0x150660)
  and every trap, door and stage machine (0x110190). Each runs every second frame. Traps have to be drawn on
  the others too, so they then take the path they take in the pause menu.
  A trap paused anyway is left alone there (it would pull whom it holds to and fro), and a trap that has just hit
  someone counts as holding them until its next turn (0x11d090): else they break free and the combo ends.
- The menus and the HUD are screens (0x36dc60) of Flash movies of 30 frames a second (0x223c50). A screen's
  update counts frames itself, so it runs every second frame with a step of 1/30 s, and a button pressed in
  between counts for the next. Only the marks on characters run at every frame. A movie advanced from elsewhere
  takes a whole frame every second time: one whose frame has not changed counts as finished.
- The enemies' decisions take whole frames (0x2c22f0): 1 and 0 in turn.
- The camera's moves (Devil's Eye), fades and what closes in on a target by a part a frame are constants, in the
  table of `sixty_fps`: half the step, or 1-sqrt(1-part).

The hooks are there at 30 as well, where they only count. In a battle the log has the room (`Room:`), each
trap, door or machine as it changes state and how long the last one took (`Trap:`), and once a minute the steps
a second of traps, characters and menus and the time between footsteps (`Speed:`, with a warning when one is
too fast). The same scene played at 30 and at 60 should give the same times. `DECEPTION_TRACE_ENTRY=<offset>:<size>`
logs each call of a function with the game's frame number, and `DECEPTION_PACE_OFF` (bits, see the source) lets
one of the above run at every frame, to see what it does.

**The recorder** (src/runtime_recorder.c) keeps the last 30 seconds of the game frame by frame: room, characters,
traps, screens, camera, buttons and which steps ran. F9 writes them to `<save>/log/recording-<time>.txt` with a
screenshot. It marks a character that jumps to and fro, which also makes a `Recorder: WARNING` in the log. It is
on in the test builds of the `60fps` branch (or with `DECEPTION_RECORDER=1`), never in a release.

[source-machine-code](../source-machine-code/README.md) lists what is known of the game's functions and data.

## Render resolution and aspect ratio

The game renders at 1920x1080 and has no PS4 Pro mode: it reads only the refresh rate from
`sceVideoOutGetResolutionStatus` and gives its display buffers and render targets fixed sizes
(the targets through 0x39ad10, most with sizes computed per pass). The runner reports a base PS4
(`sceKernelIsNeoMode` 0) and a 1920x1080 video out; `post_process.frag` scales the picture to the
window, and with `sharpening=1` (the default) FSR 1 RCAS (`rcas.frag`, `host_passes/rcas_pass.cpp`)
sharpens it at the window's size.

`internal_resolution` (1080, 1440 or 2160 lines) is done in the renderer; the game never knows. A
battle frame (`DECEPTION_CAPTURE_TRIGGER`) is a 4096x4096 shadow pass, one 1920x1080 RGBA16F forward
pass with the whole scene, a copy of it, bloom and luminance at 1/4 to 1/8 size, a composite to
1920x1080 RGBA8, then the UI on top; no compute passes. When every target of a pass is 1920x1080
(`Image::IsScalable`), `Rasterizer::ScaleTargets` gives each a larger backing
(`Runtime::SetBackingLines`, which scales the picture it had into it) and the pass's viewport,
scissor and window-space vertices are scaled to match; other passes keep the game's sizes. The
pixel position (FragCoord) is multiplied by `pixel_scale` in the push constants, so shaders see the
game's pixels. None of the shaders the game has been seen to use fetch texels by coordinate or ask
for an image's size; one that did would need the same. A read-back, a CPU upload or a copy with an
image of another size puts an image back to 1920x1080 first. The shadow map
has its own factor (`shadow_quality`, 1 or 2 times 4096x4096; `Image::IsShadowMap`). `DECEPTION_LOG_SCALING=1` prints each
change: after the first frames there should be none.

The picture is 16:9 only: the window's size list holds only 16:9 sizes, and the fullscreen modes
fit 16:9 into the screen (`DeceptionSettings::PickFullscreen`) with black bars on other shapes. An
`aspect_ratio` line from an older settings.ini is ignored. For future work: the 3D projection takes its aspect from one of ten 16:9 float constants in the image
(0x73b1b0, 0x73b1c4, 0x73b1c8, 0x876ab4, 0x891174, 0x893780, 0x8937b4, 0x894530, 0x895f60, 0x895f8c);
patched to 21:9 the scene shows more to the sides (squeezed into the 16:9 buffer) while the HUD
keeps its layout, so a real ultrawide mode would also need wider render targets.

The only overlay is the PS4's system UI (save list, text entry, trophy notices), the Display
Settings panel and the exit prompt (`gpu/shim/deception_overlay.cpp`). The last two are drawn with
the game's own window pieces and letters, which `gpu/shim/deception_art.cpp` reads from the player's
`FILE_PS4/archive00.lnk` at start; nothing of them is stored or shipped. Without them they are drawn by hand
in the same style, with Cinzel Bold and Josefin Slab SemiBold (`gpu/third_party/fonts`). The overlay's image
takes colours as they are (sRGB encoded, UNORM). Closing the settings with a change only a start applies
(`RestartChanges`: anisotropic filtering, speakers) opens the same prompt to restart the game: Yes
runs `runtime_restart` (loader.c), which starts the same command line again. The version on the
settings page is `DECEPTION_RELEASE`, set by the launcher from `release.txt`. Scripted runs open them with the pad-file tokens
`display_settings` and `exit_prompt`.

The update notice (`gpu/shim/deception_update.cpp`) reads the repository's release list from GitHub's API
on a thread of its own as a release starts (`update_check`; a development build never asks), with WinHTTP
or the system's libcurl. A full release hears of full releases only, a pre-release of both. The page it
opens is made from the version found, not taken from the answer. `DECEPTION_UPDATE_URL` names another list
for checks.

## Audio

The game's sound is KOEI TECMO's KTSL2 mixer on top of Ngs2 (`src/runtime_ngs2.c`). Its racks are
"Sfx" (256 sampler voices playing ATRAC9 banks), "Stream" (12 voices of 16-bit 6-channel PCM),
"Movie", the effect racks ("Reverb", "DuckingTrig", "DuckingComp", "MultiFx") and "Mastering".
The runner mixes the sampler voices (pitch, envelope, port matrices) in the voices' patch order and
renders the mastering voices' input as 8-channel float; reverb, ducking and filters pass their
input through. Music (`BGM/BGMLink.g1l`) is ATRAC9 that the game decodes itself through
`sceAudiodec` (`src/runtime_audiodec.c`, one padded superframe per call) and streams in 512-frame
blocks to a Stream voice it starts before the first block arrives. `DECEPTION_NGS2_TRACE=1` (2 adds
state queries) and `DECEPTION_AUDIODEC_TRACE=1` log what the game asks.

## Starting, the title screen and leaving

The game's screens are modes of one manager (image offset 0xba1b60: previous +0xc, current +0x10,
next +0x14). A start goes 0 (boot), 7 (the logos and the autosave notice), 5 (the save check), then
the title screen (8). With `skip_intro=1` (the default) `skip_intro` in `src/runtime_game.c` changes
the mode that boot asks for from 7 to 5, after checking the code is what it expects: the logos and
the notice never run, nothing is sped up and no button is pressed for the player, who arrives at
"Press ANY button".

NEW GAME goes through mode 0x3a, which only asks whether to carry over Blood Ties save data and would
fetch it from PSN. `skip_carry_over` in the same file makes its asking state go on as after a "no".

F4, or Select and Start pressed together, asks "Exit Deception?" anywhere. The prompt is drawn by
the overlay and takes the input while open; Yes pushes the same quit event as closing the window.
Holding Select (SDL's Back button) or Start for 1.5 seconds opens the settings page (Esc and F10
too): each button's own press is held back while it is down, and a release before that (and
without the other button) sends it to the game as a short tap.

The title menu's UPLOAD DATA and DOWNLOAD DATA (PSN cross-save) are SETTINGS and EXIT GAME. The menu
is the state machine at image offset 0xb4380 (state in +0x10, its cursor object in +0x20); states 12
and 13 are those two entries. `title_entries` in `src/runtime_game.c` patches both to call the runner
and rejoin the game's path for a "no" answer, after checking the code is what it expects.
`gpu/shim/deception_icons.cpp` redraws their labels, and the button symbols in the style of the
controller in use: it recognises the textures by hash as they are uploaded and draws over a copy, so
nothing of the game's is shipped or changed on disk. The sheet behind every line of text is one
512x256 texture; the battle HUD, trap menus and tutorial have small ones of their own.

## Update, save data, DLC and trophies

The update dump (`--update`, `DECEPTION_UPDATE_DIR`, `update=` in paths.ini) is laid over `/app0`
as the PS4 does: a file in the update replaces the game's, and directory listings merge both.

Saves are folders under `<save>/savedata/<user>/CUSA02859/` (`src/runtime_savedata.c`): the game
keeps `system0000` and `game-auto`. The save list dialog (`runtime_services.c`) lists them newest
first.

Add-ons are folders named after their label (`DLC0000000000001`, ...) in `<save>/addcont/` or in the
extra DLC folder (`--dlc`, `DECEPTION_DLC_DIR`; shadPS4's `dlc/CUSA02859` works as it is).
`sceAppContentGetAddcontInfo` reports them installed and `sceAppContentAddcontMount` serves each one's
files (`dlc/*.dat`) as `/addcont<n>` (`src/runtime_content.c`).

Trophies come from the dump's `sce_sys/trophy/trophy00.trp` (35); unlocks are kept in
`<save>/trophies.dat` and shown as a notice.

## Release folder and setup

`deception-setup.exe` (`setup/`) is drawn like the game's dialogs too (GDI text in the same two
fonts, embedded in `setup/setup.rc` and loaded for the process only; GDI+ for the gold frame and the
amber band of the action that is ready). On Linux the same window is `setup/window_linux.cpp`, drawn
with SDL and ImGui through `setup/gold_ui.h`, which `deception-saves` shares; `--terminal`, or no
display, asks in the terminal instead.

The game, update and DLC are each a folder or a PKG. `setup/pkg.cpp` reads PKGs: the header's
entries (sce_sys), then the outer PFS (AES-XTS with keys derived from the content ID and the
all-zero passcode that decrypted packages use), the PFSC compression inside it and the inner PFS
with the files. A retail PKG is encrypted for a console and is refused with a message saying so;
there are no console keys here. Packages are unpacked once into `dump/` in the release folder
(`CUSA02859`, `CUSA02859-patch`, `CUSA02859-DLC/<label>`; a `.from.txt` in each says which package it
came from), and the rest works on those folders as on a player's own.

It runs `prepare/run.py prepare` into `game/` beside it, rewrites the
game's instructions for this CPU if needed, writes `settings.ini` from the template when there is
none, sets its `skip_intro` line from the window's checkbox, and writes `paths.ini` with the game and
save folders and, when chosen, `update=` and `dlc=`. Nothing is written outside the release folder
and the save folder, apart from the shortcut and **Add to Steam** (`setup/steam.cpp`), which the player
asks for: it closes a running Steam, appends an entry to the last account's binary `shortcuts.vdf` (the old
one is kept as `shortcuts.vdf.before-deception`; a file that does not parse is left alone), puts pictures made
from the dump's `pic1.png` and `icon0.png` into `config/grid`, and starts Steam again.
`DECEPTION_STEAM_DIR` names another Steam folder for checks. The command line does the same as the window:
`deception-setup.exe --help`.

Started with no arguments, `deception.exe` reads `paths.ini` and builds the command line `run.py`
would pass (`src/launcher.c`); without a console its output goes to `log/deception.log` in the save
folder. It also watches the game: it starts the same command line as a child (on Windows in a job
that ends it if the launcher is killed, on Linux by `fork` with `PR_SET_PDEATHSIG`), and when the
game ends with an exit code other than 0 it notes the code in the log, copies the log to
`log/crash-<date>-<time>.log` and says so in a message box. `DECEPTION_CRASH_WATCH=0` turns that off.

Preparing the game needs Python 3.10 or newer with its standard library only; releases bundle
python.org's embeddable Python in `prepare/python`. The CPU rewrite also needs `iced-x86`, which only
CPUs missing an instruction set ever use. The icon of both exes is `res/deception.ico`
(`tools/make_app_icon.py` builds it from artwork).

## Input

The pad and keyboard layouts are fixed tables in `src/runtime_pad.c` (README "Controls"): gamepads map
by button position, keys by physical position. `deception --gamepad` prints the connected pad and its
labels.

Scripted input for automated runs: `DECEPTION_PAD_FILE` (held buttons and stick values, re-read when
the file changes), `DECEPTION_PAD_RECORD` (F9 records the pad) and `DECEPTION_PAD_REPLAY`.

## Layout

| Path | What it is |
|---|---|
| `src/` | Loader (`loader.c`), launcher (`launcher.c`), the runtime (`runtime_*.c`) and the CPU rewrite (`isa_*.c`) |
| `gpu/` | shadPS4's video core (`shadps4/`, changes marked `// deception:`), the shim and overlay around it (`shim/`), CMake build |
| `build.sh`, `build_windows.ps1`, `build_linux.sh` | The build (`build.sh`) and the local build, test and boot-check wrappers ([building.md](building.md)) |
| `scripts/` | Building the game image: `prepare.py`, `link.py`, `isa_rewrite.py` |
| `setup/` | `deception-setup`, which sets up a release folder from a player's dump |
| `res/` | The exes' icon, Windows resource script and manifests (`libs.manifest`: the DLL folder) |
| `packaging/` | `diagnose/`, the glitch kit the debug package ships |
| `.github/` | CI (`workflows/build.yml`) and its scripts: `ci-deps.sh` (Linux build dependencies), `smoke-test.sh` (a release on fresh distros) |
| `tools/` | `package.py` (the release), `name_imports.py` (names NIDs), `image_info.py` (modules and GOT slots), `make_app_icon.py`, `screenshot.ps1` |
| `tests/` | Python tests (`cd tests; python -m unittest`) and C/C++ tests (`build.sh --test`: its own list and every `*-test` in `gpu/CMakeLists.txt`) |
| `docs/` | This guide and [building.md](building.md) |
