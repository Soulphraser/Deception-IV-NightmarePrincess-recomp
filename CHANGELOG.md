# Changelog

Each release's section becomes the text of its GitHub release (`tools/release_notes.py`, run by
`.github/workflows/build.yml` when a `vN.N` tag such as `v0.1` is pushed). Add the section before
tagging: a tag without one does not publish. Keep each entry on one line: GitHub shows a line break
in release text as a break.

## v0.6.1

- **Test build (pre-release).**
- **Smoother edges with SMAA and FXAA:** long, nearly upright edges such as railings no longer show steps and small barbs. The game has a simple filter of its own that got in the way; it now stays off while SMAA or FXAA is on. SMAA also runs at its best quality.
- **Shadows of enemies you don't see:** the shadow of an enemy behind or beside the camera no longer disappears, or loses its head, while it should still fall on the floor in front of you. The game leaves these shadows out itself; now they stay.

## v0.6.0

### 60 FPS is here (experimental)

**You can now play at 60 FPS.** Turn it on in **Settings > Extras > Frame rate**. Characters, traps, menus and cameras keep their normal speed.

> [!WARNING]
> **60 FPS is experimental and off by default.** The game was made for 30 FPS, so some things will break. For the game as it was made, stay at 30. If your PC cannot hold 60, the game slows down. If you report a bug, please say that you use 60 FPS and include a photo or a video.

### Also new

- **New settings menu:** it is drawn with the game's own window frame, ornaments and lettering, read from your copy of the game. The trophies page and the game's questions match it.
- **Whole pillar shadows:** the tops of tall shadows no longer disappear when you turn the camera. The game cuts them off itself; now they stay whole.
- **Trap list numbers:** with Xbox, Steam Deck or Switch button symbols, the trap list shows 1 to 6 again instead of letters at 2, 3 and 4.
- **Problem recorder (off by default):** Settings > Extras. When something looks wrong, press F9 to save the last 30 seconds of what the game did, with a screenshot, to the log folder. Attach the file to your bug report.
- **Setup:** the shortcut is now a checkbox beside Skip the intro logos, and a new version unpacked over the old one sets itself up and starts the game.
- **Smoother menu lists:** lists such as START, SELECT PLAYER and so on in the quest menu no longer appear cut off before they jump to full width, at 30 and at 60 FPS.
- The game's window now carries its full name.

## v0.5.0

- **Test build (pre-release).**
- **Update notice:** the game tells you when a newer version is out, with a small note after the start and a row on the settings page (Settings > Extras) that opens the download page. It only asks GitHub for the version list: nothing about you is sent and nothing is downloaded by itself. **Check at start** turns it off.
- **Add to Steam:** a new button in the setup puts the game in your Steam library, with artwork made from your own copy of the game. If Steam is open, it closes for a moment and starts again. Your list of non-Steam games is backed up first. On a Steam Deck, do it in Desktop Mode.
- **Sharper shadows:** Settings > Display > Shadows > High draws shadows at twice the detail in each direction, for smoother outlines. It applies at once; Normal (the game's own) stays the default.

## v0.4.1

- **New Game no longer asks to carry over Deception IV: Blood Ties save data.** That data came from PlayStation Network, which isn't available here, so the game goes on as if you had answered No. The warning that a new game replaces your current save is still there.
- The settings page shows just the version number in its top right corner.

## v0.4.0

- A full release, with everything from the v0.3.1 and v0.3.2 test builds.
- **PKG support:** the setup takes a decrypted PKG as it is, no extracting needed, and finds an update and DLC PKGs next to it by itself. Extracted folders still work. PKGs straight from the PlayStation Store are encrypted and cannot be opened.
- **Linux setup window:** Linux and Steam Deck now have the same setup window as Windows.
- **Internal resolution:** the game can be drawn at 1440p or 4K instead of 1080p, changed while you play (Settings > Display).
- **Skip intro, redone:** a start goes straight to the title screen ("Press ANY button"), with nothing sped up and no button pressed for you.
- **Screenshots:** F12 saves the picture at the internal resolution and shows a small preview. The FPS counter (F3) shows the resolution too.
- **A better log**, with your PC, settings, resolution and a status line every minute; the session before is kept as `deception-previous.log`.
- **New: restart when needed.** Closing the settings after a change that only applies at the next start (anisotropic filtering, speakers) now asks whether to restart the game. Choose No to keep playing; the change waits for the next start.
- **New:** the settings page shows the version you have, in the top right corner.
- The "Exit Deception?" question works with the mouse too.
- The Linux menu entry and the Windows shortcut carry the game's full name.
- Coming from v0.3.0, shaders are prepared once more, so the first minutes can stutter a little.

## v0.3.2

- **Test build (pre-release).**
- **Screenshots at the internal resolution:** F12 now saves the picture at the size the game is drawn at, whatever the window's size. With 4K chosen, that is a real 3840 x 2160 picture.
- **FPS counter (F3):** also shows the resolution the game is drawn at.
- **A better log:** `deception.log` now says what a problem report needs: your PC, graphics driver and settings, each setting you change, the resolution the game is drawn and shown at, a status line every minute (frame rate, slow frames, video memory), and how the session ended, with the time of day. The long lists nobody needed are gone; `log_detail=1` in `settings.ini` brings them back.
- The log of the session before is kept as `deception-previous.log`.

## v0.3.1

- **Test build (pre-release).**
- **PKG support:** the setup now takes a decrypted PKG as it is, so the game no longer has to be extracted first. Choose it with **PKG...** or drop it on the window; an update and DLC PKGs next to it are found by themselves. Extracted folders work as before (**Folder...**). The unpacked game takes about 3 GB in `dump` beside the game. PKGs straight from the PlayStation Store are still encrypted and cannot be opened.
- **Linux setup window:** the setup on Linux and Steam Deck is now the same window as on Windows, instead of a series of questions. `--terminal` still asks in the terminal.
- **Internal resolution:** the game itself can be drawn at 1440p or 4K instead of 1080p, for a sharper picture with fewer jagged edges. It is on the settings page's Display tab and applies at once; 1080p stays the default. 4K draws four times the pixels, so it needs a stronger graphics card.
- **Skip intro, redone:** a start goes straight to the title screen ("Press ANY button"). The logos and the autosave notice are left out, not sped up, and no button is pressed for you.
- **Screenshots:** F12 now answers with a flash, a soft shutter sound and a small preview with the file's name.
- The Linux menu entry and the Windows shortcut carry the game's full name, Deception IV: The Nightmare Princess.
- Fixed: on Linux, a new install kept its shader cache in `~/.local/share/shadPS4` instead of the game's `shaders` folder.
- Shaders are prepared once more after this update, so the first minutes can stutter a little.

## v0.3.0

- A full release, with everything from v0.2.6 to v0.2.11: SETTINGS and EXIT GAME on the title menu, button symbols for your controller, the tabbed settings page with mouse support, SMAA, picture, volume and control settings, screenshots, save backups and Recomp Achievements.
- Fixed: Options > Controls still showed PlayStation buttons in its Actions and Select Trap/Camera rows. They now follow the button symbols setting like the rest of the game.
- SETTINGS and EXIT GAME on the title menu are now the same size, weight and spacing as NEW GAME and CONTINUE.

## v0.2.11

- **Early beta (pre-release).**
- **Title menu:** UPLOAD DATA is now **SETTINGS** and DOWNLOAD DATA is **EXIT GAME**, relabelled in the menu's own style (English, French, German). Choosing them opens the settings page or asks "Exit Deception?" at once. Until now they still asked the game's own "This will overwrite..." question first, so the settings page seemed never to open.
- **Button symbols:** the game's button hints now match your controller: Xbox, Steam Deck, Nintendo Switch or PlayStation, in menus, battles and tutorials. Automatic by default and changeable while you play (Controls tab, or `button_icons`). The buttons keep their places; only the symbols change.
- **Settings page in tabs:** Display, Picture, Audio, Controls and Extras (LB/RB, Q/E or a click).
- New picture settings: brightness, contrast, saturation and sharpening strength.
- New audio settings: volume, and silence while another window is in front. Speakers can be chosen on the page too.
- New control settings: stick deadzone and vibration strength.
- **F12** saves a screenshot to the `screenshots` folder beside your saves.
- **Save backups:** a start that finds new saves copies them to `backups` beside them first, and keeps the last 10. On by default.
- Fixed: on Linux and Steam Deck, v0.2.5 to v0.2.10 could crash at the autosave notice.
- The log no longer names every system function the game calls (`DECEPTION_TRACE_IMPORTS=1` brings it back).

## v0.2.10

- **Early beta (pre-release).**
- Fixed: changing VSync several times in a row on the Display Settings page (quickest with the mouse wheel) could crash the game ("Device lost during submit", exit code 23). The page now shows the new choice at once and hands it to the screen once the row has rested for a second, or when the page closes, as it already did for the window size.

## v0.2.9

- **Early beta (pre-release).**
- **Esc** now opens the Display Settings page (F10 still works). Esc no longer acts as Circle in the game; Backspace and `;` still do.
- The Display Settings page works with the mouse: point at a row, click it to change it (its left arrow goes back a step), scroll on it to step either way, right-click or click outside the panel to close.
- Holding **Select** or **Start** opens Display Settings after 1.5 seconds instead of 2.
- **Recomp Achievements:** started from RecompLauncher, the game's trophies are its achievements (unlock toasts, Beaten/Mastered, points), through the Recomp Achievements library. Outside the launcher nothing changes.
- `recomplauncher.json`: passes the launcher's schema again (the setup step's unsupported `timeout` is gone), names this repository, and lists SMAA under anti-aliasing.

## v0.2.8

- **Early beta (pre-release).**
- New: SMAA anti-aliasing (`anti_aliasing=smaa`, or Anti-aliasing on the Display Settings page). It finds edges more accurately than FXAA and blurs textures and text less. Like FXAA it works on the game's 1080p picture before it is scaled, so the change is clearest on long straight edges (pillars, railings, weapons).
- **F8** now goes through Off, FXAA and SMAA, with a notice.

## v0.2.7

- **Early beta (pre-release).**
- The title menu's UPLOAD DATA and DOWNLOAD DATA (PSN cross-save, which cannot work offline) now open the Display Settings page instead. Close it (Circle or Esc) and you are back on the title menu: the game's "connect to PlayStation Network?" question is answered no for you. The two entries keep their names, which are drawn into the game's own textures. Online checks anywhere else are left as they were.
- The log notes when the title menu is shown and left, and when one of the two entries is redirected.

## v0.2.6

- **Early beta (pre-release).**
- Diagnostic build: the log now names each PS4 system function the first time the game calls it, with the time (`Imports: first ...`; `DECEPTION_TRACE_IMPORTS=0` turns it off). This is to find what the title menu's UPLOAD DATA / DOWNLOAD DATA "connect to PlayStation Network?" prompt calls, so the next release can turn them into a Settings entry.

## v0.2.5

- **Early beta.** First full (non-pre-release) release; expect rough edges.
- New: **F8** switches anti-aliasing (FXAA) on or off over the game, with a notice, to compare (as F9 does sharpening). The setting is saved.
- The log now says when FXAA runs and lists the first textures' filtering with anisotropic filtering on (the game's own ratio and the one used), to check that both apply. Anisotropic filtering still takes effect at the next start.
- The log now names what the title menu's UPLOAD DATA and DOWNLOAD DATA do (the PSN checks they make and the code that reads the save), the groundwork for turning them into a Settings entry in the next release.

## v0.2.4

- **Early alpha (pre-release).**
- Fixed: Software Manual on the main menu froze the game. It now opens the game's online manual (KOEI TECMO's) in your web browser, with a Software Manual page over the game; Circle or Esc returns you to the main menu.
- Trophies: each grade has its own colour (platinum, gold, silver, bronze) on the Trophies page and the unlock card, locked trophies included.
- Trophy sound: a soft chime with each unlock card (an original sound, not the PS4's). Off with `trophy_sound=0` or on the Display Settings page; a `trophy_sound.wav` of your own in the save folder plays instead.
- The Display Settings rows shrink to fit when the page would run past the screen.

## v0.2.3

- **Early alpha (pre-release).**
- Fixed: the game could close with code 20 ("game initialization is incomplete", upstream issue #6) when it called a PS4 system function the port lacked. The seven it still imported are now in: the message and error dialogs' status (sceMsgDialogGetStatus, sceErrorDialogGetStatus), the PSN invitation dialog, sceNpTssCreateNpTitleCtx, sceNetGetpeername and sceNpMatching2AbortContextStart, each answering as offline.
- Trophies: the 35 trophies now have their names, requirements and grades (the game's own texts are encrypted), and an unlock shows a card with its grade in the upper right corner.
- New Trophies page (F2, or Trophies on the Display Settings page): every trophy, what it takes to get it, which you have, and your progress by grade.
- Releases are named after their version (deception-pc-v0.2.3-windows-x64.zip).

## v0.2.2

- **Early alpha (pre-release).**
- New: Save Converter (`deception-saves.exe`, `deception-saves` on Linux). Moves your game progress and settings between the PS4, PS3 and PS Vita versions and this port, in either direction, in a window styled like the setup. Saves must be decrypted (Apollo Save Tool, RPCS3, VitaShell / savemgr); your PC saves are backed up first. Replays and quest data are not converted yet.

## v0.2.1

- **Early alpha (pre-release).**
- The game no longer runs too fast on the title screen: the intro skip's fast start now ends as soon as the title screen loads, so the title screen and the Display Settings page opened over it run at 30 FPS. "Press ANY button" is pressed for you a little later.

## v0.2

- **Early alpha (pre-release):** new graphics options, not yet tested on many PCs. Report problems with your GPU and driver.
- Upscaling option: AMD FSR 1 EASU instead of bilinear filtering when the 1080p picture is enlarged (`upscaling=fsr1`, Display Settings).
- Anti-aliasing option: FXAA over the game's picture (`anti_aliasing=fxaa`, Display Settings).
- Anisotropic filtering option: 2x to 16x for the game's mipmapped textures (`anisotropic_filtering=16`, Display Settings, applies at the next start).
- FPS counter: frames per second and frame time in the top-left corner (`fps_counter=1`, Display Settings, F3).

## v0.1

- First release: Deception IV: The Nightmare Princess (PS4, CUSA02859 v1.01) running natively on Windows and Linux.
