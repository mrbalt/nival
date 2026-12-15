# Nival

A light Alpine Linux (musl) desktop: jwm, a glass-style dock and apps, window effects (jelly, genie,
sand), touch gestures, a graphical installer and first-boot setup. It installs onto a PC's drive.
The ISO also starts a live session, so you can try it first.

## Size

| | |
|---|---|
| ISO download | 2.1 GB |
| Installed system | about 3.8 GB (before your own apps and files) |
| Memory at idle | about 450 MB |

## Games

- GameMode puts the CPU at full speed while a game started with `game <command>` runs.
- **Gaming scheduler:** the Nival kernel has BORE, and runs the LAVD sched-ext scheduler (`scx_lavd`) on top by default.
  It aims to keep games smooth while other things are busy, such as a download. Change it in Settings > Performance:
  LAVD, bpfland (smooth desktop under load) or plain BORE. No FPS gain has been measured here.
- MangoHud shows FPS and frame times (also via `game <command>`).
- A light desktop leaves more memory and CPU for the game.
- Compressed swap in RAM (zram) and earlyoom help avoid freezes when memory runs out.
- **Nival Boost** (below) raises power limits.

No frame-rate gain has been benchmarked against other systems.

## Nival Boost

An optional app, off until you turn it on.

- **Presets:** Quiet, Normal, Gaming, Max, and your own saved ones.
- **Auto-tune:** tries several CPU power limits and keeps the lowest that is nearly as fast as the best.
- **Undervolt:** graphics card only (AMD with overdrive). The CPU voltage is never changed.
- **Sliders:** sustained and burst power, speed preference, top CPU speed, turbo, core clock (Intel), core and memory clock (AMD with overdrive),
  performance level and card power (AMD), USB read-ahead and write cache. Ranges come from each PC's own
  firmware. No voltage changes and no CPU multiplier overclocking.
- **Info:** CPU, graphics, temperatures, power draw, memory, fans, battery.
- **Software:** shows which game tools and graphics drivers are installed.
- **RAM:** XMP/EXPO can only be set in the BIOS; the app explains how.

**NVIDIA cards** use the open driver (nouveau and NVK), not NVIDIA's own, which does not run on musl.
Expect lower frame rates, especially on GTX 10-series and older. Not tested on NVIDIA hardware.

**Use at your own risk.** More power means more heat and wear. It needs the charger or at least 30% battery, switches the CPU
and graphics boost off near the chip's heat limit or below 30% battery, and resets on restart. No safeguard
covers every PC. Tested so far only on a simulated system, not yet on real hardware.

## Layout

| Folder | What is in it |
|---|---|
| `shell/` | Dock, Settings and tools written in C (`make` to build) |
| `home/` | Per-user programs and settings (Files, lock screen, config) |
| `system/` | System-wide scripts, services and udev rules |
| `setup/` | Installer and first-boot screens |
| `iso/` | ISO builder and live boot script |
| `compositor/` | picom with window effects, built with meson and ninja. See its `LICENSE.spdx` |

## Status

This is a snapshot of a working system, not yet a from-scratch build. `iso/make-iso.sh` copies the
machine it runs on and expects the layout of that machine (for example `~/nival-src`), so it needs
adjusting before it builds from this repository. Images, fonts and compiled programs are not included.
