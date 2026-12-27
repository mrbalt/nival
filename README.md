# Nival

A light Alpine Linux (musl) desktop: jwm, a glass-style dock and apps, window effects (jelly, genie,
sand), touch gestures, a graphical installer and first-boot setup. It installs onto a PC's drive.
The ISO also starts a live session, so you can try it first.

## Which file

| File | For |
|---|---|
| `nival.iso` | Regular PCs (UEFI and older BIOS) |
| `nival-arm64.iso` | arm64 computers with UEFI |
| `nival-pi.img` | Raspberry Pi 4 and 5: write it to a USB stick or card with Raspberry Pi Imager ("Use custom") |

## Size

| | |
|---|---|
| Download | 2.0 GB (arm64 and Raspberry Pi: 1.8 GB) |
| Installed system | about 3 GB (before your own apps and files) |
| Memory at idle | about 450 MB |

## Games

- GameMode puts the CPU at full speed while a game started with `game <command>` runs.
- **Scheduler:** the Nival kernel has BORE. The LAVD and bpfland sched-ext schedulers are included but off; choose one in
  Settings > Performance.
- **Right cores:** on processors with fast and slow cores, games are kept on the fast ones.
- **Automatic upscaling (Steam):** a game that is too slow for the screen is drawn smaller and sharpened with FSR, on any brand of
  card. If the game has its card's own upscaler (DLSS, FSR, XeSS), Nival says so first.
- **Proton Experimental** is the default for Windows games. A version you pick for a game stays.
- MangoHud shows FPS and frame times (also via `game <command>`).
- A light desktop leaves more memory and CPU for the game.
- Compressed swap in RAM (zram) and earlyoom help avoid freezes when memory runs out.
- **Nival Boost** (below) raises power limits.

Measured in one game (MECCHA CHAMELEON, menu, 1080p, highest settings) on one laptop with an RTX 4050: 97-98 FPS on Nival and
102 FPS on CachyOS, with the slowest 1% equal at about 78 FPS. Tools for comparing systems are in `bench/`.

## Speed and memory

- **Automatic tuning at boot:** picks settings for weak or capable PCs (memory compression, huge pages, drive scheduler).
- **Slow drives:** when the system sits on a USB stick or SD card, it writes less often, reads further ahead and keeps
  the browser cache in RAM.
- **Faster app launches:** learns which apps you use and loads them into spare RAM after login.
- **mimalloc:** a faster memory allocator for programs, in place of musl's own. Can be turned off in Settings.
- **Kernel:** BORE scheduler, full preemption.
- **Tuned for this PC:** setup looks at the hardware and offers what fits: SSD or hard disk settings, no NVIDIA services without an
  NVIDIA card, no battery saving on a desktop. In another PC it goes back to automatic. By hand: `nival-optimize`.
- **Network:** BBR congestion control and TCP Fast Open.

These are settings chosen for responsiveness. They have not been benchmarked one by one.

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

**NVIDIA cards:** RTX and GTX 16 series use NVIDIA's own driver in games started from Flatpak apps such as Steam. Older cards use the
open driver (nouveau and NVK) and are much slower. Tried on an RTX 4050 Laptop. AMD and Intel cards use Mesa; separate Radeon and
Arc cards have not been tried yet.

**Use at your own risk.** More power means more heat and wear. It needs the charger or at least 30% battery, switches the CPU
and graphics boost off near the chip's heat limit or below 30% battery, and resets on restart. No safeguard
covers every PC. Tried on two laptops; other hardware is covered only by simulated tests.

## Layout

| Folder | What is in it |
|---|---|
| `shell/` | Dock, Settings and tools written in C (`make` to build) |
| `home/` | Per-user programs and settings (Files, lock screen, config) |
| `system/` | System-wide scripts, services and udev rules |
| `setup/` | Installer and first-boot screens |
| `optimize/` | Fits an installed Nival to the PC it is on |
| `iso/` | ISO builder, live boot script and tests in virtual PCs |
| `arm64/` | Builds the arm64 ISO and the Raspberry Pi image from the PC one |
| `desk/`, `greeter/`, `cores/`, `gpumem/` | Small C programs: desktop, power modes and fans, login screen, game cores, NVIDIA memory speed |
| `fast/`, `malloc/`, `bash/`, `python/`, `speed/` | Faster builds of common parts |
| `jwm/` | Patch for the window manager |
| `bench/` | Benchmarks |
| `compositor/` | picom with window effects, built with meson and ninja. See its `LICENSE.spdx` |

## Status

The arm64 ISO and the Raspberry Pi image were tested in emulators (UEFI computer, Raspberry Pi 4). An earlier build of the Pi image
reached the desktop on a real Pi 5 from a USB stick; installing it to a card is not fully tested yet. Neither has Steam.

This is a snapshot of a working system, not yet a from-scratch build. `iso/make-iso.sh` copies the
machine it runs on and expects the layout of that machine (for example `~/nival-src`), so it needs
adjusting before it builds from this repository. Images, fonts and compiled programs are not included.

## License

Nival's own code is under the [MIT License](LICENSE). Other people's work keeps its own license: `compositor/` is based on picom
(MPL-2.0 and MIT, see `compositor/LICENSE.spdx`) and `malloc/` builds mimalloc (MIT, see `malloc/LICENSE`). The ISOs also contain
Alpine Linux packages, the Linux kernel and NVIDIA's driver, each under its own license.
