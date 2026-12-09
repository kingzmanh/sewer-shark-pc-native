# Sewer Shark — PC native

Sewer Shark (Digital Pictures, 1993, 3DO) running as a native Windows program.
The game's own ARM program (`Launchme` on the disc) is translated to C ahead of time by our recompiler and compiled into `SewerShark.exe`; the 3DO's Portfolio operating system, its graphics (cel engine), audio (DSP instruments and mixer), CD-ROM, file system and control pad are replaced by PC code written for today's Windows (`rt/`). It doesn't use an emulator.
You supply your own copy of the disc.

| | |
|---|---|
| ![Title](docs/title.png) | ![Ghost's briefing](docs/briefing.png) |
| ![In the tunnels](docs/tunnel.png) | ![Shooting ratigators](docs/shooting.png) |

Features: the original game with its full-motion video and sound; mouse aiming with a crosshair drawn at your mouse every screen refresh; sound mixed at the game's own audio clock through WASAPI; fullscreen; the game's own Sewer Shark logo as the program icon.

## Install

Run `Sewer-Shark-PC-Native-Setup.exe` and pick your own copy of the game: the **Sewer Shark (Europe)** 3DO disc image, the `.cue` (or its `.bin`), or an `.iso`.

Setup has the game build its folder from the disc: `game.img` (the disc's own program, made ready to run) and `sewershark.bin` (a copy of the disc, about 780 MB, so the original image is never needed again). It then puts a **Sewer Shark** shortcut on the desktop.

Without the installer: start `SewerShark.exe`; on first start it asks for your disc image and builds the same folder. `SewerShark.exe --import FILE [FOLDER]` does the same step from the command line.

The installer is built with Inno Setup: `./build.sh`, then `ISCC installer\sewershark.iss`.

## Play

| Key / mouse | 3DO pad | Does |
|---|---|---|
| Mouse | | Aim the crosshair |
| Left button / Z | A | Fire |
| Right button / X | B | B |
| C | C | C |
| Arrows or W A S D | D-pad | Steer / pick a tunnel |
| Enter | P (Start) | Pause / skip the intro |
| Space | X | X (Stop) |
| Q / E | L / R | Shoulder buttons |
| F11 or Alt+Enter | | Fullscreen |
| Esc | | Quit |

The keyboard and mouse are only read while the game window is in front.
`sewershark.log` next to the exe records what the runtime did.

## Build

Needs an MSYS2 MINGW64 shell (gcc, windres), Windows Python 3, and your copy of the game. Ghidra is only needed for the reverse-engineering notes.

```
python tools/opera.py "Sewer Shark (Europe).bin" extracted   # the disc's files (Opera file system)
python tools/armrecomp.py extracted/Launchme gen             # ARM60 -> C, plus gen/game.img
./build.sh                                                   # -> build/sewershark.exe
ISCC installer\sewershark.iss                                # -> installer/Output/Sewer-Shark-PC-Native-Setup.exe
```

The generated C in `gen/` is made from the game's program, so it is not in this repository.

## How it is put together

| Part | What it is |
|---|---|
| `tools/armrecomp.py` | ARM60 to C static recompiler: follows code from the entry point, jump tables and relocated code pointers; one C function per game function |
| `tools/opera.py` | reads the 3DO Opera file system of the disc image |
| `rt/rt_core.c`, `rt/rt.h` | the recompiled code's CPU state, big-endian guest memory, calls into the system |
| `rt/hle.c`, `hle_kernel.c`, `hle_kobj.c`, `sched.c` | Portfolio: items, tasks and threads, messages, signals, the scheduler |
| `rt/hle_gfx.c`, `hle_video.c` | the graphics folio and cel engine drawn on the PC, the window, fullscreen, the smooth crosshair |
| `rt/hle_audio.c` | the audio folio: sample instruments, mixer, envelopes, audio clock, mixed live through WASAPI |
| `rt/hle_dev.c` | CD-ROM, file system, timer and SPORT devices; reads the disc image directly; `--import` |
| `rt/hle_input.c` | the event broker and control pad from keyboard and mouse |
| `rt/hle_math.c` | the operamath folio |
| `installer/sewershark.iss` | the Windows installer |

- The game streams its video and sound from one big file on the disc (`discdata.bin`); the runtime serves those reads from the disc image at the speed the game asks for.
- Sound: the game refills three small looping sample buffers just behind the play position, which it polls; the mixer plays them at the game's own audio clock, so the stream never runs ahead or behind.
- Crosshair: the game moves its crosshair about 15 times a second. The runtime captures the game's own crosshair picture and draws it at the mouse every screen refresh, and writes the position back to the game for aiming.

## Testing

Everything here runs with no window on screen and no sound.

```
SS_HIDDEN=1 build/sewershark.exe                          # hidden, muted run
SS_DUMP=shots SS_DUMPMS=1000 build/sewershark.exe         # a frame every second to shots/
SS_PRESS="40:start,85:a" SS_DUMP=shots build/sewershark.exe   # scripted pad presses (seconds:button)
SS_WAV=out.wav build/sewershark.exe                       # the mixed sound to a file
SewerShark.exe --import FILE FOLDER                       # the installer's step
```

Other switches: `SS_DISC=file` (disc image), `SS_AIMTEST`, `AUDIO_LOG`, `AUDIO_SOLO`, `DISC_LOG`, `CEL_LOG`, `HLE_TRACE`. `tools/ra_host.c` runs the Opera libretro core hidden and dumps its frames and sound, used as the reference to compare against.

## Credits

Sewer Shark © 1992–1993 Digital Pictures. This repository contains none of the game's code or data.
