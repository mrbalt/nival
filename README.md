# Nival

A small Alpine Linux (musl) desktop built to run from a USB stick: jwm, a glass-style dock and apps,
window effects (jelly, genie, sand), touch gestures, a graphical installer and first-boot setup.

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
