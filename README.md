<img src="res/deception.png">

# Deception IV: The Nightmare Princess (PS4) - Recompiled to PC

<a href="https://recomplauncher.com/game/deception-iv-nightmareprincess-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

[![Get on Quiver Launcher](https://img.shields.io/badge/Get_on-Quiver-blue)](https://quiverlauncher.com/apps/deception-iv-the-nightmare-princess-deception-iv-the-nightmare-princess-recompil)

An unofficial port of the PS4 version of <b>Deception IV: The Nightmare Princess</b> to Windows and Linux, the latest game in KOEI TECMO's unique and undeerrated trap-laying action game series.

The game's own x86-64 code runs directly on the PC: the PS4 system libraries it calls are reimplemented, and its GPU commands are drawn with Vulkan.

🚨 **No game files are included** 🚨

This requires you to provide a decrypted dump of your own copy of the game. Only tested with **CUSA02859** with **update 1.01**, may work with other versions but not guaranteed.

## Features

- **Any window size:** windowed, borderless or fullscreen, at 720p, 900p, 1080p, 1440p, 4K and more. The picture is scaled to the window, with AMD FSR 1 RCAS sharpening.
- **Internal resolution:** draw the game itself at 1080p (as on PS4), 1440p or 4K, changed while you play. The shadows can be sharper too.
- **PKG or folder:** the setup takes a decrypted PKG as it is, no extracting needed, or an extracted folder.
- **Update and DLC support** from your own dumps, as PKGs or folders.
- **Built in skip intro:** (optionally) goes straight to the title screen ("Press ANY button"), without the logos and the autosave notice.
- **Settings in the game:** SETTINGS on the title menu, **Esc**, or hold **Select** (View, Back, Share) for 1.5
  seconds: display, picture, audio, controls and extras, in tabs. Works with the mouse too.
- **Your controller's buttons on screen:** Xbox, Steam Deck, Nintendo Switch or PlayStation symbols, following the controller in use.
- **60 FPS (experimental):** off by default, in Settings > Extras. The game was made for 30, so some things will break.
- **Keyboard and any gamepad.** DualShock 4 and DualSense work as they are, Xbox-style pads by
  button position.
- **Easy setup:** the same setup window on Windows and Linux. Choose your game and press Install; it can add a desktop shortcut (on Linux, an application menu entry), and **Add to Steam** puts the game in your Steam library.
- **Update notice:** the game tells you when a newer version is out.
- **Portable:** saves, settings and shader caches stay in the game's folder (nothing in `%APPDATA%`).

### Internal resolution

The same three spots at 1080p, 1440p and 4K, zoomed in. Edges, hair and fine lines get cleaner; the game's textures stay the same. Change it while you play, in Settings > Display.

<img src="res/internal-resolution.png" alt="Close-ups of the game drawn at 1080p, 1440p and 4K, side by side">

## Why not just use shadPS4?

shadPS4 is a general PS4 emulator, and this project builds on its video core. It is made for this one game, so it can do things a general emulator does not:

- **Sound and music.** The game's sound engine (KOEI TECMO's KTSL2 mixer and its streamed ATRAC9 music) is implemented in full, so sound effects and music play.
- **Intro skip.** A start goes straight to the title screen, without the logos and the autosave notice.
- **One-step setup.** Point the setup at your PKG or dump (and optionally its update and DLC): it prepares the game, adds a shortcut or menu entry, and that's it. No emulator settings or game list to manage.
- **Portable.** Saves, settings, logs and shader caches stay in the game's folders; nothing goes to `%APPDATA%`.
- **In-game settings** (Esc, or hold Select or Start; keyboard, controller or mouse): window, picture, volume, controls and more, changed while you play, on a page styled like the game's own menus.
- **Only options that work for this game.** No HDR switch it cannot use.
- **Help when it breaks.** A crash keeps its log and says where it is; a freeze writes what every thread was doing.

What it does not change: the game runs at its native 30 FPS unless you turn on the experimental 60 FPS mode (see [Frame rate](#frame-rate)), and in 16:9, as it does on PS4 and on shadPS4.

## Requirements

- **Windows:** Windows 10 or 11, 64-bit. Python and everything else comes with the release.
- **Linux:** x86-64 with glibc 2.39 or newer (SteamOS 3.7, Ubuntu 24.04, Debian 13, Fedora 40 or
  newer, Arch) and Python 3.10 or newer (`python3`) for the setup.
- A CPU with AVX.
- A GPU with Vulkan 1.3 and a current driver (on Linux, Mesa or the NVIDIA driver).
- A decrypted dump of your own copy of the game, either way:
  - a **decrypted PKG** (the setup unpacks it, about 3 GB beside the game; a PKG straight from the PlayStation Store is still encrypted and cannot be opened), or
  - an **extracted folder** with `eboot.bin`, `sce_module`, `sce_sys` and `FILE_PS4`.

  Its update (patch) is optional but recommended.

## Install and play

1. [Download the latest release here](https://github.com/Soulphraser/Deception-IV-NightmarePrincess-recomp/releases/latest)
2. Unzip the release anywhere, for example `C:\Games\Deception`.
3. Run `deception-setup.exe`.
4. Choose your **game**: press **PKG...** for a decrypted PKG or **Folder...** for an extracted dump, or drop either on the window. The **update** and **DLC** are optional and work the same way; those next to the game are found by themselves (PKGs beside the game's PKG, or `<game>-patch` as shadPS4 keeps it). The **save folder** is `save` inside the release folder unless you change it. Each row says whether your choice is usable, and **Install** turns on once the game is. Press it: setup prepares the game (a few seconds from a folder, a little longer from a PKG) and, with its box ticked, adds a desktop shortcut. Your PKGs and dumps are only read, never changed.
5. Press **Play Game**. Later, start `deception.exe` or the shortcut.
6. For Steam, press **Add to Steam** in the setup. The game shows up in your library with its artwork, made from your own copy of the game. Steam has to close for a moment and starts again by itself; your list of non-Steam games is backed up first.

Run `deception-setup.exe` again any time to change folders; it offers to copy your saves when the save folder moves. Untick **Skip the intro** there (or set `skip_intro=0` in `settings.ini`) to see the logos again.

The setup also works from the command line:

```
deception-setup.exe --game <PKG or folder> [--update <PKG or folder>|--no-update] [--dlc <PKG or folder>|--no-dlc]
                    [--save <folder>] [--skip-intro|--play-intro] [--shortcut desktop] [--steam]
```

### Works with RecompLauncher

This port works with [RecompLauncher](https://recomplauncher.com), which installs and updates it from these releases. Pick your dump on its setup screen: it prepares the game (your update is used when it sits next to the dump as `<game>-patch`), and the game's page shows the display, sound and intro settings. Saves go to `save` in the game's folder. The launcher reads `recomplauncher.json`, which comes with every release.

### On Linux

1. Extract the release anywhere you can write: `tar -xzf deception-pc-<version>-linux-x64.tar.gz -C ~/Games`
2. Run `deception-setup`: it opens the same window as on Windows (`--terminal` asks in the terminal instead, as it does without a display). It also
   takes the same arguments as on Windows.
3. Start the game from the menu entry it adds (**Deception IV: The Nightmare Princess**), or run `./deception`.

On a Steam Deck, do this in Desktop Mode and press **Add to Steam**: the game is then in your library in Gaming Mode too.

### Updating

Unzip the new release over the old folder and run the setup once more (the game asks you to). Your folders, saves and settings are kept.

### DLC

As PKGs, keep them in one folder and choose that folder (or the PKGs beside the game's are found by themselves). An extracted DLC dump is a folder per add-on, named after its label (the end of its content ID), each with its `sce_sys` and `dlc` folders. shadPS4's `dlc/CUSA02859` folder works as it is:

```
<folder containing your DLCs>/
  DLC0000000000001/
    dlc/
    sce_sys/
  ...
```

## Software Manual

The main menu's **Software Manual** opens the game's online manual (KOEI TECMO's) in your web browser. The game shows a Software Manual page meanwhile: **Cross** (Enter) opens the manual again, **Circle** (Esc) returns to the main menu.

## Trophies

The game's 35 trophies unlock as on a PS4: a card in the upper right corner shows each one with its grade (with a soft chime; `trophy_sound=0` turns it off, and a `trophy_sound.wav` of your own in the save folder plays instead), and the unlocks are kept in your save folder (`trophies.dat`). **F2** (or **Trophies** on the settings page's Extras tab, for a gamepad) opens the Trophies page: every trophy, what it takes to get it, which you have and your progress by grade. A `trophy_names.txt` in the save folder (`ID=Name | Description` lines) replaces the built-in texts.

Started from [RecompLauncher](https://recomplauncher.com), the trophies are also its **Recomp Achievements**: each unlock goes to the launcher as it happens (the launcher then shows its own toast in place of the card), trophies you already had count as earlier unlocks, and unlocking every trophy but the platinum masters the game. Bronze is worth 5 points, silver 10 and gold 25. The achievement list itself is hosted by RecompLauncher. Outside the launcher nothing changes. To check it without the launcher, start the game with `RL_ACH_TEST=1`: every unlock goes to the console and `rl_achievements_test.log`.

## Bringing over a PS4, PS3 or PS Vita save

All three console versions write the same save files, so your progress carries over. Run **`deception-saves.exe`** (`deception-saves` on Linux), pick where the saves come from (PS4, PS3, PS Vita or this port) and the folder holding them (or drop the folder on the window), pick where they go, and press **Convert**. Into this port, it writes straight into your save folder after backing up the old saves; for a console, it writes the files to import there. The saves must be decrypted: Apollo Save Tool (PS4, PS3), RPCS3's savedata folder, or VitaShell / savemgr (PS Vita). Game progress and settings are converted (the PS Vita's settings are laid out differently, so they stay with the Vita); replays and quest data are not yet.

## Settings

`settings.ini` in your save folder holds every setting, each with a comment. The **Settings** page (SETTINGS on the title menu, **Esc**, or hold **Select** for 1.5 seconds) changes most of them while the game runs and saves them when it closes. The top right corner shows which version you have. Its tabs are Display, Graphics, Audio, Controls and Extras (**LB**/**RB**, **Q**/**E** or a click):

- window mode, windowed resolution (16:9 sizes, like the game; applied a second after you stop changing
  it) and monitor. The fullscreen modes pick their size from the screen, with black bars when the
  screen is not 16:9;
- VSync, and tearing with VSync off (the least input delay);
- internal resolution: 1080p (the game's own, default), 1440p or 4K, applied at once. Higher is sharper with fewer jagged edges, on a 1080p screen too, and needs a stronger graphics card;
- shadows: the game's own (default) or High, which draws them at twice the detail in each direction, applied at once;
- upscaling: bilinear (default) or AMD FSR 1 EASU, for screens bigger than the internal resolution, applied at once;
- anti-aliasing: off (default), FXAA or SMAA, applied at once;
- anisotropic filtering: the game's own (default), 2x, 4x, 8x or 16x, applied at the next start (closing the page offers to restart the game);
- FPS counter in the top-left corner, with the resolution the game is drawn at; **F3** also switches it;
- picture (at the bottom of the Graphics tab): brightness, contrast, saturation, sharpening (AMD FSR 1 RCAS, on by default) and a row that resets them;
- audio: volume, silence while another window is in front, speakers and the trophy sound;
- controls: button symbols (Automatic follows the controller; or PlayStation, Xbox, Steam Deck, Nintendo Switch), stick deadzone and vibration strength. The symbols only change what is drawn: every button keeps its place;
- extras: Trophies, a screenshot (**F12**; PNG files in the `screenshots` folder beside your saves, at the internal resolution whatever the window's size) and save backups. With backups on (the default), a start that finds new saves copies them to `backups` beside your saves first; the last 10 are kept. The Update row says whether a newer version is out and opens its download page; the game asks GitHub at each start unless **Check at start** is off (`update_check=0`). It sends nothing about you or your PC, and downloads nothing by itself.

### Frame rate

The game runs at 30 FPS, as on PS4. **Settings > Extras > Frame rate** has an experimental 60 FPS mode: the game was made for 30, so some things will break. If you report a bug, please say that you use 60 FPS and add a photo or a video. If your PC cannot hold 60, the game slows down. No other cap is offered.

For smoother motion, driver frame generation works with the game (it is Vulkan) and leaves its speed alone: AMD Fluid Motion Frames in AMD Software, NVIDIA Smooth Motion in the NVIDIA app (RTX 40 and 50), or Lossless Scaling (any GPU, 2x, 3x and more). They add a little input delay.

## Controls

The game sees one DualShock 4. Any gamepad works, mapped by button position: on an Xbox pad A B X Y
are Cross, Circle, Square, Triangle, LB/RB are L1/R1, LT/RT are L2/R2, Menu is Options and View
clicks the touchpad. The keyboard works alongside a gamepad:

| Keys                      | PS4                      |
| ------------------------- | ------------------------ |
| W A S D / I J K L         | left stick / right stick |
| arrow keys                | d-pad                    |
| Space, Enter              | Cross                    |
| Backspace, `;`            | Circle                   |
| F / H                     | Square / Triangle        |
| Q, Page Up / O, Page Down | L1 / R1                  |
| E / U                     | L2 / R2                  |
| X / M                     | L3 / R3                  |
| Tab, P                    | Options                  |
| T                         | touchpad click           |

| Shortcut                                     | What it does                                  |
| -------------------------------------------- | --------------------------------------------- |
| **Esc** (or F10), or hold **Select** or **Start** 1.5 s | Settings (mouse: click or scroll a row, right-click to close) |
| SETTINGS / EXIT GAME (title menu)            | in place of UPLOAD DATA / DOWNLOAD DATA, which need PSN |
| **F12**                                      | screenshot                                    |
| **F3**                                       | FPS counter on or off                         |
| **F9**                                       | saves the last 30 seconds (problem recorder on) |
| **F2**                                       | Trophies page                                 |
| **F4**, or **Select**+**Start**              | asks "Exit the game?" (No is selected first) |
| **Alt+F4**                                   | closes the game without confirmation          |

## When something goes wrong

The game logs to `deception.log` in the `log` folder of your save folder: your PC and settings, the resolution the game is drawn at, a status line every minute and any errors. The session before stays as `deception-previous.log`, and `log_detail=1` in `settings.ini` logs much more. If it closes by itself, it
says so and keeps that log as `crash-<date>-<time>.log` in the same folder; attach that file when
you report the problem. If the picture freezes, leave the game running for half a minute before
closing it: after 20 seconds without a new frame it writes what every thread is doing to the log.

**For a better report**, turn on **Settings > Extras > Problem recorder** (off by default). It keeps the last 30 seconds of what the game does in memory; press **F9** right after something looks wrong and they are saved as `recording-<date>-<time>.txt` in the `log` folder, with a screenshot. Attach that file, say whether you use 60 FPS, and add a photo or a video. The file is about the game only: characters, traps, the camera and the buttons pressed.

## Building from source

[docs/building.md](docs/building.md) covers the toolchain, building, tests and packaging, and
[docs/development.md](docs/development.md) how the runner works and how to work on it.

## 🤖 AI usage disclaimer 🤖

**_This project was thoroughly made by AI._**

## Credits and license

Based on and inspired by [theatrhythm-fbl-pc](https://github.com/YAPhoa/theatrhythm-fbl-pc).

GPL-2.0-or-later, see [LICENSE](LICENSE). The overlay uses the fonts DejaVu Sans (Bitstream Vera license), Cinzel and Josefin Slab (SIL Open Font License 1.1); their licenses are in `gpu/third_party/fonts`. SMAA (anti-aliasing) is by Jorge Jimenez et al. under the MIT license (`gpu/third_party/smaa`). Supports [Recomp Achievements](https://github.com/elripalda/RecompAchievements): the rl-achievements library (`third_party/rl_achievements`, used under this project's GPL as its license allows, with cJSON and rcheevos under MIT) reports the trophies to RecompLauncher. Runtime follows [shadPS4](https://github.com/shadps4-emu/shadPS4). Deception IV: The Nightmare Princess is a game by KOEI TECMO GAMES; this project is not affiliated with or endorsed by them.
