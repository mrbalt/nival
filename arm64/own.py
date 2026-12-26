#!/usr/bin/python3 -I
"""Copies from the PC system what Alpine's packages do not bring: own scripts, settings, accounts, services, looks.
Leaves out: compiled PC programs (listed for rebuilding), kernel files, and what only makes sense on a PC."""
import os, shutil, stat, sys, hashlib, base64
SRC, DST = sys.argv[1:3]
owned = {}                                      # path -> (package, checksum)
pkg = d = f = None
for l in open(SRC + "/lib/apk/db/installed", errors="replace"):
    l = l.rstrip("\n")
    if l[:2] == "P:": pkg = l[2:]
    elif l[:2] == "F:": d = l[2:]
    elif l[:2] == "R:": f = d + "/" + l[2:]; owned[f] = [pkg, None]
    elif l[:2] == "Z:" and f: owned[f][1] = l[2:]
MINE = ("nival-desktop", "nival-base", "nival-scx", ".nival-shell", ".nival-wobbly")
SKIP = ("lib/apk/", "lib/modules/", "boot/", "dev/", "proc/", "sys/", "run/", "tmp/", "etc/apk/", "etc/mkinitfs/", "var/cache/", "usr/share/mime/", "etc/ssl/certs/", "usr/lib/nival/nvidia/",
        "usr/share/glib-2.0/schemas/gschemas.compiled", "etc/ld-musl", "etc/ld.so", "lib/ld-", "usr/share/icons/hicolor/icon-theme.cache", "usr/lib/python3.14/site-packages/__pycache__", "usr/lib/gdk-pixbuf", "usr/lib/gtk-", "usr/lib/gio", "usr/lib/locale")
PCONLY = {"etc/init.d/nival-gpumem", "etc/init.d/nival-nvidia", "etc/init.d/nival-nvidia-boost", "etc/init.d/nival-fan-guard", "etc/init.d/nival-scx", "usr/lib/nival/python3.14", "usr/lib/nival/coreutils", "usr/lib/nival/sort", "usr/lib/nival/bash", "bin/bash"}
def changed(p, z):
    if not z or not z.startswith("Q1"): return False
    try: return hashlib.sha1(open(p, "rb").read()).digest() != base64.b64decode(z[2:])
    except OSError: return False
elf, n, configs = [], 0, []
for root, dirs, files in os.walk(SRC):
    rel = os.path.relpath(root, SRC); rel = "" if rel == "." else rel + "/"
    if any((rel).startswith(s) for s in SKIP): dirs[:] = []; continue
    for name in list(dirs):
        s = os.path.join(root, name)
        if os.path.islink(s): files.append(name); dirs.remove(name); continue
        t = os.path.join(DST, rel + name)
        if (rel + name + "/").startswith(("home/", "etc/skel/", "usr/lib/nival/", "usr/share/nival", "etc/nival", "media/", "var/")) and not os.path.isdir(t):
            os.makedirs(t); st = os.stat(s); os.chown(t, st.st_uid, st.st_gid); os.chmod(t, stat.S_IMODE(st.st_mode))
    for name in files:
        p = rel + name; s = os.path.join(root, name)
        if any(p.startswith(x) for x in SKIP) or p in PCONLY or not (os.path.islink(s) or os.path.isfile(s)): continue
        who = owned.get(p)
        if who and who[0] not in MINE:
            if os.path.islink(s) or not p.startswith("etc/") or not changed(s, who[1]): continue        # the same as in the package
            configs.append(p)
        if not os.path.islink(s):
            with open(s, "rb") as h: head = h.read(20)
            if head[:4] == b"\x7fELF" and head[18] == 62: elf.append(p); continue
        t = os.path.join(DST, p); os.makedirs(os.path.dirname(t), exist_ok=True)
        if os.path.lexists(t): os.remove(t) if not os.path.isdir(t) or os.path.islink(t) else None
        if os.path.isdir(t): continue
        st = os.lstat(s)
        if os.path.islink(s): os.symlink(os.readlink(s), t)
        else: shutil.copyfile(s, t); os.chmod(t, stat.S_IMODE(st.st_mode))
        os.lchown(t, st.st_uid, st.st_gid); n += 1
open(DST + "/../elf", "w").write("\n".join(elf) + "\n")
print(n, "own files copied,", len(configs), "changed settings:", " ".join(configs)); print("to rebuild:", len(elf)); print("\n".join(elf))
