#!/usr/bin/python3 -I
"""Install Nival from the live USB/DVD onto a drive.
Layouts: erase a whole drive, use its unused space, shrink Windows/Linux to make room, or partition by hand. Nothing is written
until the review page's Install button. Then: partitions, file systems, copy, boot loader, and the
first-boot setup screen (account, Wi-Fi...) is switched on.
  nival-installer --test   windowed, changes nothing"""
import glob, json, os, pwd, re, subprocess, sys, threading

# doas keeps DISPLAY but drops XAUTHORITY, so without this the window can't open and nothing happens
if not os.environ.get("XAUTHORITY"):
    _c = []
    try: _c.append(os.path.join(pwd.getpwnam(os.environ["DOAS_USER"]).pw_dir, ".Xauthority"))
    except KeyError: pass
    _c += glob.glob("/home/*/.Xauthority") + glob.glob("/var/run/lightdm/root/:*")
    for _p in _c:
        if os.path.exists(_p): os.environ["XAUTHORITY"] = _p; break

import gi
gi.require_version("Gtk", "3.0"); gi.require_version("Gdk", "3.0")
from gi.repository import Gtk, Gdk, GLib, GdkPixbuf

TEST = "--test" in sys.argv
SHARE = "/usr/share/nival"
BG = "/usr/share/backgrounds/nival-login.png"
SRC = "/run/nival/sfs"          # the read-only system image, mounted by the live boot
TGT = "/mnt/nival-target"
BUSY = "/run/nival-installing"     # nival-automount opens nothing while this exists
ARM = os.uname().machine == "aarch64"
def _model():
    try: return open("/proc/device-tree/model", errors="replace").read().strip("\0\n ")
    except OSError: return ""
# a Raspberry Pi reads its kernel straight from a FAT partition (its own firmware); other arm64 computers use UEFI
PI = ARM and not os.path.isdir("/sys/firmware/efi") and "Raspberry Pi" in _model()
UEFI = ARM or os.path.isdir("/sys/firmware/efi")          # both need the same small FAT partition
GRUB, BOOTFILE, LOADERS = ("arm64-efi", "BOOTAA64.EFI", ("shimaa64.efi", "grubaa64.efi")) if ARM else ("x86_64-efi", "BOOTX64.EFI", ("shimx64.efi", "grubx64.efi"))
OPTIMIZE = next((p for p in (os.path.join(os.path.dirname(os.path.abspath(__file__)), "../optimize/nival-optimize"), "/usr/lib/nival/bin/nival-optimize") if os.path.exists(p)), "")
OPTS = "quiet rootfstype=ext4 preempt=full nowatchdog init_on_alloc=0"
GB = 10**9
RAM = int(open("/proc/meminfo").read().split()[1]) // 1024      # MB
WEAK = RAM < 3000 or (os.cpu_count() or 1) <= 2
MIN_ROOT = 12 * GB
ESP_SIZE = 512 * 1024**2
TYPES = {"gpt": {"efi": "C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "root": "0FC63DAF-8483-4772-8E79-3D69D8477DE4",
                 "home": "0FC63DAF-8483-4772-8E79-3D69D8477DE4", "swap": "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", None: "0FC63DAF-8483-4772-8E79-3D69D8477DE4"},
         "dos": {"efi": "ef", "root": "83", "home": "83", "swap": "82", None: "83"}}
USES = {None: "don't use", "root": "Nival system  /", "home": "personal files  /home", "efi": "EFI boot  /boot/efi", "swap": "swap"}

def umount_tree():
    """Shell command that unmounts TGT and everything mounted below it (BusyBox umount has no -R)."""
    return ("awk '$2 == \"%s\" || index($2, \"%s/\") == 1 { print $2 }' /proc/mounts | sort -r | "
            "while read m; do umount \"$m\" || umount -l \"$m\"; done" % (TGT, TGT))

def sh(cmd):
    """Run a shell command as root; raise with its output if it fails."""
    if TEST:
        print("WOULD RUN:", cmd); return ""
    r = subprocess.run(cmd, shell=True, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"{cmd}\n{r.stdout[-800:]}{r.stderr[-800:]}")
    return r.stdout

def out(args):
    return subprocess.run(args, capture_output=True, text=True).stdout

def human(b):
    if b >= 10**12: return f"{b / 10**12:.1f} TB"
    return f"{b / GB:.0f} GB" if b >= 10 * GB else f"{b / GB:.1f} GB" if b >= GB else f"{b / 10**6:.0f} MB"

def node(dev, num):
    return f"{dev}{'p' if dev[-1].isdigit() else ''}{num}"

# ---------------------------------------------------------------- drives and partition tables
def busy_disks():
    """Drives the running live system comes from: never offered."""
    res = set()
    for line in out(["findmnt", "-rn", "-o", "SOURCE,TARGET"]).splitlines():
        src, _, tgt = line.partition(" ")
        if tgt.startswith("/run/nival") and src.startswith("/dev/"):
            parent = out(["lsblk", "-ndo", "PKNAME", src]).strip()
            res.add(parent or os.path.basename(src))
    return res

def disks():
    if TEST:       # made-up drives, so the screens can be tried anywhere
        return [{"dev": "/dev/sda", "size": 256 * GB, "model": "Test SSD", "tran": "sata", "external": False},
                {"dev": "/dev/sdb", "size": 64 * GB, "model": "Test USB", "tran": "usb", "external": True}]
    res, live = [], busy_disks()
    data = json.loads(out(["lsblk", "-J", "-b", "-d", "-o", "NAME,SIZE,MODEL,TRAN,TYPE,RM,RO"]) or '{"blockdevices": []}')
    for d in data["blockdevices"]:
        if d.get("type") != "disk" or d.get("ro") in (True, "1") or d["name"] in live: continue
        if d["name"].startswith(("loop", "sr", "zram", "ram", "fd")): continue
        size = int(d["size"] or 0)
        if size < MIN_ROOT: continue
        tran = d.get("tran") or ""
        res.append({"dev": "/dev/" + d["name"], "size": size, "model": (d.get("model") or "").strip() or "Drive",
                    "tran": tran, "external": tran == "usb" or d.get("rm") in (True, "1")})
    return res

def probe_fs(path):
    d = dict(l.split("=", 1) for l in out(["blkid", "-p", "-o", "export", path]).splitlines() if "=" in l)
    return d.get("TYPE", ""), d.get("LABEL", "")

class Layout:
    """The planned partition table of one drive. Edits change only this object; nothing is written until install."""
    def __init__(self, disk, table=None):
        self.disk, self.dev = disk, disk["dev"]
        t = table if table is not None else self.read()
        self.sector = int(t.get("sectorsize", 512))
        self.total = disk["size"] // self.sector
        self.align = (1024**2) // self.sector
        self.label = t.get("label")            # None: no partition table yet
        self.newtable = self.label not in ("gpt", "dos")
        if self.newtable: self.label = "gpt" if UEFI else "dos"
        self.first = max(int(t.get("firstlba", self.align)), self.align)
        self.last = int(t.get("lastlba", self.total - 34 if self.label == "gpt" else self.total - 1))
        self.parts, self.deleted = [], []
        for p in [] if self.newtable else t.get("partitions", []):
            num = int(re.search(r"(\d+)$", p["node"]).group(1))
            typ = str(p.get("type", "")).lower()
            fs, label = (p["fs"], p.get("label", "")) if "fs" in p else probe_fs(p["node"])
            self.parts.append({"num": num, "start": int(p["start"]), "size": int(p["size"]), "type": typ, "fs": fs, "label": label,
                               "new": False, "use": None, "format": False,
                               "locked": self.label == "dos" and typ in ("5", "f", "85")})   # extended container

    def read(self):
        if TEST:
            if "sdb" in self.dev: return {}
            return {"label": "gpt" if UEFI else "dos", "partitions": [
                {"node": self.dev + "1", "start": 2048, "size": 532480, "type": TYPES["gpt" if UEFI else "dos"]["efi"], "fs": "vfat"},
                {"node": self.dev + "2", "start": 534528, "size": 200000000, "type": "83", "fs": "ntfs", "label": "Windows"}]}
        r = subprocess.run(["sfdisk", "-J", self.dev], capture_output=True, text=True)
        if r.returncode != 0:
            # no table is fine; a file system written straight on the drive is replaced by a new table
            return {}
        t = json.loads(r.stdout)["partitiontable"]
        return t

    def bytes(self, sectors): return sectors * self.sector
    def sectors(self, size): return -(-size // self.sector // self.align) * self.align

    def limits(self, p):
        """(smallest, current) size in bytes an existing partition can be shrunk to. Raises ValueError if it can't."""
        now, path = self.bytes(p["size"]), node(self.dev, p["num"])
        fs = p["fs"]
        if fs.lower() == "bitlocker":
            raise ValueError("This drive is encrypted with BitLocker. Turn BitLocker off in Windows first.")
        if p["new"] or p["locked"] or fs not in ("ntfs", "ext4"):
            raise ValueError("Only existing Windows (NTFS) and Linux (ext4) partitions can be shrunk.")
        if TEST: used = now // 4
        else:
            subprocess.run(["umount", path], capture_output=True)
            if fs == "ntfs":
                r = subprocess.run(["ntfsresize", "--info", "--no-progress-bar", path], capture_output=True, text=True)
                m = re.search(r"You might resize at (\d+) bytes", r.stdout)
                if r.returncode or not m:
                    raise ValueError("Windows can't be shrunk right now. In Windows: turn off Fast Startup, run "
                                     "'chkdsk /f', then Shut down (not hibernate).\n" + (r.stdout + r.stderr).strip()[-300:])
                used = int(m.group(1))
            else:
                r = subprocess.run(["resize2fs", "-P", path], capture_output=True, text=True)
                m = re.search(r"minimum size of the filesystem: (\d+)", r.stdout)
                bs = out(["blkid", "-p", "-s", "BLOCK_SIZE", "-o", "value", path]).strip()
                if not m: raise ValueError("This Linux partition can't be checked:\n" + r.stderr.strip()[-300:])
                used = int(m.group(1)) * int(bs or 4096)
        return used + max(2 * GB, used // 10), now        # leave the other system room to breathe

    def shrink(self, p, size):
        """Plan to make partition p `size` bytes (rounded to 1 MiB)."""
        smallest, now = self.limits(p)
        if size < smallest: raise ValueError(f"It can't go below {human(smallest)} (files already on it).")
        new = self.sectors(size)
        if new >= p["size"]: raise ValueError("Choose a size smaller than it is now.")
        p.setdefault("old_size", p["size"]); p["size"] = new

    def free(self):
        """Unused stretches [(start, size)] in sectors, aligned to 1 MiB."""
        res, cur = [], self.first
        spans = sorted((p["start"], p["start"] + p["size"]) for p in self.parts)   # an extended partition covers its logicals
        for start, end in spans + [(self.last + 1, self.last + 1)]:
            a = -(-cur // self.align) * self.align
            size = (start - a) // self.align * self.align
            if self.bytes(size) >= 16 * 1024**2: res.append((a, size))
            cur = max(cur, end)
        return res

    def next_num(self):
        used = {p["num"] for p in self.parts}
        for n in range(1, 129 if self.label == "gpt" else 5):
            if n not in used: return n
        return None

    def add(self, start, size, use=None):
        num = self.next_num()
        if num is None: raise ValueError("This drive's old-style (MBR) table already has 4 partitions. Delete one first.")
        p = {"num": num, "start": start, "size": size, "type": "", "fs": "", "label": "", "new": True,
             "use": use, "format": use is not None, "locked": False}
        self.parts.append(p); self.parts.sort(key=lambda q: q["start"])
        return p

    def delete(self, p):
        self.parts.remove(p)
        if not p["new"]: self.deleted.append(p["num"])

    def wipe(self):
        self.parts, self.deleted, self.newtable = [], [], True
        self.label = "gpt" if UEFI else "dos"
        self.first = self.align
        self.last = self.total - 34 if self.label == "gpt" else self.total - 1

    def assign(self, p, use, format=None):
        if use in ("root", "home", "efi", "swap"):
            for q in self.parts:
                if q is not p and q["use"] == use: q["use"], q["format"] = None, False
        p["use"] = use
        if use is None: p["format"] = False
        elif p["new"] or use in ("root", "swap"): p["format"] = True
        elif format is not None: p["format"] = format
        else: p["format"] = p["fs"] != {"efi": "vfat", "home": "ext4"}[use]

    def get(self, use):
        return next((p for p in self.parts if p["use"] == use), None)

    def problem(self):
        """Why this layout can't be installed, or None."""
        root, efi, home = self.get("root"), self.get("efi"), self.get("home")
        if not root: return "Choose a partition for the Nival system (/)."
        if self.bytes(root["size"]) < MIN_ROOT: return f"The system partition needs at least {human(MIN_ROOT)}."
        if UEFI:
            if not efi: return "This PC needs an EFI boot partition (/boot/efi). About 512 MB is enough."
            if self.bytes(efi["size"]) < 90 * 10**6: return "The EFI partition is too small (needs at least 100 MB)."
            if not efi["format"] and efi["fs"] != "vfat": return "The EFI partition has no FAT file system: tick Format."
        elif self.label == "dos" and root["num"] > 4:
            return "On this PC (BIOS mode) the system must be on a primary partition, not a logical one."
        if home and not home["format"] and home["fs"] != "ext4": return "A kept /home partition must be ext4, or tick Format."
        return None

    def summary(self):
        """(what will be destroyed, everything that will happen) as lists of text lines."""
        lost, done = [], []
        if self.newtable:
            lost.append(f"EVERYTHING on {self.disk['model']} ({human(self.disk['size'])}, {self.dev})")
            done.append(f"New {'GPT' if self.label == 'gpt' else 'MBR'} partition table")
        for p in self.parts:
            if "old_size" in p:
                done.append(f"Shrink {node(self.dev, p['num'])} ({p['fs']} {p['label']}) from {human(self.bytes(p['old_size']))} "
                            f"to {human(self.bytes(p['size']))}, keeping its files")
        for n in sorted(self.deleted): lost.append(f"Partition {node(self.dev, n)} is deleted")
        for p in self.parts:
            name, size = node(self.dev, p["num"]), human(self.bytes(p["size"]))
            what = USES[p["use"]] if p["use"] else "left unused"
            if p["new"]: done.append(f"Create {name}  {size}  {what}")
            elif p["use"]:
                done.append(f"{'Format' if p['format'] else 'Keep files on'} {name}  {size}  {what}")
                if p["format"]: lost.append(f"Files on {name} ({size}, {p['fs'] or 'no file system'} {p['label']})".rstrip())
        return lost, done

def plan_erase(lay, home):
    lay.wipe()
    start, end = lay.first, (lay.last + 1) // lay.align * lay.align
    if UEFI:
        s = lay.sectors(ESP_SIZE); lay.assign(lay.add(start, s), "efi"); start += s
    split_root(lay, start, end - start, home)

def plan_free(lay, home):
    if not UEFI and lay.label == "gpt" and lay.newtable: lay.label = "dos"
    regions = lay.free()
    if not regions: raise ValueError("There is no unused space on this drive.")
    start, size = max(regions, key=lambda r: r[1])
    esp = None
    if UEFI:
        esp = next((p for p in lay.parts if p["type"] in (TYPES["gpt"]["efi"].lower(), "ef") and p["fs"] == "vfat"), None)
        if esp: lay.assign(esp, "efi", format=False)
    need = MIN_ROOT + (ESP_SIZE if UEFI and not esp else 0)
    if lay.bytes(size) < need:
        raise ValueError(f"The largest unused space is {human(lay.bytes(size))}; Nival needs {human(need)}. "
                         "Free up space from the other system first, or choose another layout.")
    if UEFI and not esp:
        s = lay.sectors(ESP_SIZE); lay.assign(lay.add(start, s), "efi"); start += s; size -= s
    split_root(lay, start, size, home)

def plan_shrink(lay, num, give, home):
    """Shrink partition `num` by `give` bytes and install into the space that opens up."""
    p = next(q for q in lay.parts if q["num"] == num)
    lay.shrink(p, lay.bytes(p["size"]) - give)
    plan_free(lay, home)

def split_root(lay, start, size, home):
    if home and lay.bytes(size) >= 40 * GB:
        r = lay.sectors(int(min(max(30 * GB, lay.bytes(size) * 0.4), 100 * GB)))
        lay.assign(lay.add(start, r), "root"); lay.assign(lay.add(start + r, size - r), "home")
    else:
        lay.assign(lay.add(start, size), "root")

def apply_table(lay, run):
    """Write the planned partition table, one change at a time so kept partitions are never rewritten."""
    if lay.newtable:
        run(f"wipefs -a {lay.dev}")
        run(f"printf 'label: {lay.label}\\n' | sfdisk -q {lay.dev}")
    else:
        for p in lay.parts:
            if "old_size" not in p: continue
            path, size = node(lay.dev, p["num"]), lay.bytes(p["size"])
            if p["fs"] == "ntfs":
                run(f"ntfsresize --no-action --no-progress-bar -s {size} {path}")     # rehearsal first
                run(f"yes | ntfsresize --no-progress-bar -s {size} {path}")
            else:
                run(f"e2fsck -f -p {path}; test $? -le 1")
                run(f"resize2fs {path} {size // 1024}K")
            # only now that the file system is smaller is the partition cut down to match
            run(f"echo ', {p['size']}' | sfdisk -q --no-reread -N {p['num']} {lay.dev}")
        for n in sorted(lay.deleted, reverse=True): run(f"sfdisk -q --delete {lay.dev} {n}")
    for p in sorted((p for p in lay.parts if p["new"]), key=lambda p: p["num"]):
        run(f"echo 'start={p['start']}, size={p['size']}, type={TYPES[lay.label][p['use']]}' | "
            f"sfdisk -q --wipe-partitions always -N {p['num']} {lay.dev}")

def other_systems(esp_dir):
    """Boot loaders of other systems found on the EFI partition: [(name, path on that partition)]."""
    res = []
    if os.path.exists(f"{esp_dir}/EFI/Microsoft/Boot/bootmgfw.efi"): res.append(("Windows", "/EFI/Microsoft/Boot/bootmgfw.efi"))
    for d in sorted(glob.glob(f"{esp_dir}/EFI/*")):
        name = os.path.basename(d)
        if name.lower() in ("boot", "microsoft", "nival"): continue
        for f in LOADERS:
            if os.path.exists(f"{d}/{f}"): res.append((name, f"/EFI/{name}/{f}")); break
    return res

# ---------------------------------------------------------------- the install itself
def install(lay, opts, status):
    """Keeps drives from being opened by themselves (nival-automount) while the chosen one is changed, then does the work."""
    try: open(BUSY, "w").close()
    except OSError: pass
    try: return do_install(lay, opts, status)
    finally:
        try: os.remove(BUSY)
        except OSError: pass

def do_install(lay, opts, status):
    """opts: swap (GB of swap file), wait (boot menu seconds). Returns a list of notes for the last page."""
    notes = []
    dev = lay.dev
    root, efi, home, swap = (lay.get(u) for u in ("root", "efi", "home", "swap"))
    path = lambda p: node(dev, p["num"])
    status(0.02, "Preparing the drive (resizing can take a long time)…")
    sh(umount_tree() + " 2>/dev/null; true")
    touched = [node(dev, n) for n in lay.deleted] + [path(p) for p in lay.parts if p["use"] or "old_size" in p]
    if lay.newtable:
        sh(f"for n in $(lsblk -nlpo NAME {dev}); do swapoff $n 2>/dev/null; done; for m in $(lsblk -nlo MOUNTPOINT {dev}); do umount -l $m; done; true")
    for n in touched:
        sh(f"swapoff {n} 2>/dev/null; for m in $(lsblk -nlo MOUNTPOINT {n} 2>/dev/null); do umount -l $m; done; true")
    apply_table(lay, sh)
    sh(f"partprobe {dev} 2>/dev/null; udevadm settle 2>/dev/null; mdev -s 2>/dev/null; sleep 2; true")
    for p in (root, efi, home, swap):
        if not p: continue
        sh(f"test -b {path(p)}")
        # a drive that was being opened just as setup began
        if not TEST and (p["use"] == "swap" or p.get("format")): sh(f"for m in $(lsblk -nlo MOUNTPOINT {path(p)}); do umount $m || umount -l $m; done; true")

    if any("old_size" in p and p["fs"] == "ntfs" for p in lay.parts):
        notes.append("Windows will check its drive the next time it starts. Let it finish.")
    status(0.04, "Creating file systems…")
    if root["format"]: sh(f"mkfs.ext4 -q -F -L nival {path(root)}")
    if efi and efi["format"]: sh(f"mkfs.vfat -F 32 -n NIVAL-EFI {path(efi)}")
    if home and home["format"]: sh(f"mkfs.ext4 -q -F -L nival-home {path(home)}")
    if swap: sh(f"mkswap {path(swap)}")
    sh(f"mkdir -p {TGT} && mount -o noatime,lazytime {path(root)} {TGT}")
    if efi: sh(f"mkdir -p {TGT}/boot/efi && mount {path(efi)} {TGT}/boot/efi")
    if home: sh(f"mkdir -p {TGT}/home && mount {path(home)} {TGT}/home")

    # copy the system (about 90% of the time), with live progress
    status(0.05, "Copying Nival…")
    if not TEST:
        proc = subprocess.Popen(["rsync", "-aHAX", "--info=progress2", "--no-inc-recursive", "--exclude=/boot/efi",
                                 "--exclude=/var/snapshots", "--exclude=/home/nival", f"{SRC}/", f"{TGT}/"],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
        for line in proc.stdout:
            m = re.search(r"(\d+)%", line)
            if m: status(0.05 + 0.80 * int(m.group(1)) / 100, f"Copying Nival…  {m.group(1)}%")
        if proc.wait() != 0: raise RuntimeError("copying failed:\n" + proc.stderr.read()[-800:])
    # fixes shipped next to the system image on the USB (applied by the live boot) go on the installed system too
    if os.path.isdir("/run/nival/patch"): sh(f"cp -a /run/nival/patch/. {TGT}/")

    sh(f"mkdir -p {TGT}/dev {TGT}/proc {TGT}/sys {TGT}/run {TGT}/tmp {TGT}/boot && chmod 1777 {TGT}/tmp")
    status(0.87, "Setting up the system…")
    uuid = lambda p: sh(f"blkid -s UUID -o value {path(p)}").strip()
    ruuid = uuid(root)
    fstab = f"UUID={ruuid}\t/\text4\trw,noatime,lazytime\t0 1\n"
    if efi: fstab += f"UUID={uuid(efi)}\t/boot/efi\tvfat\trw,noatime,umask=0077\t0 2\n"
    if home: fstab += f"UUID={uuid(home)}\t/home\text4\trw,noatime,lazytime\t0 2\n"
    if swap: fstab += f"UUID={uuid(swap)}\tnone\tswap\tsw\t0 0\n"
    elif opts["swap"]:
        sh(f"fallocate -l {opts['swap']}G {TGT}/swapfile && chmod 600 {TGT}/swapfile && mkswap {TGT}/swapfile")
        fstab += "/swapfile\tnone\tswap\tsw\t0 0\n"
    fstab += "tmpfs\t/tmp\ttmpfs\tnosuid,nodev\t0 0\n"
    if not TEST: open(f"{TGT}/etc/fstab", "w").write(fstab)
    # remove the live-only setup, turn on the first-boot setup
    sh(f"rm -f {TGT}/etc/doas.d/nival-live.conf {TGT}/etc/doas.d/zz-nival-live.conf {TGT}/etc/lightdm/lightdm.conf.d/50-nival-live.conf "
       f"{TGT}/etc/xdg/autostart/nival-installer.desktop {TGT}/usr/share/applications/nival-installer.desktop")
    sh(f"chroot {TGT} deluser --remove-home nival 2>/dev/null; true")
    sh(f"mkdir -p {TGT}/etc/nival && touch {TGT}/etc/nival/firstboot")
    # rslave: unmounting the target later must not unmount the live system's own /dev, /sys...
    sh(f"for d in dev proc sys run; do mount --rbind /$d {TGT}/$d && mount --make-rslave {TGT}/$d; done")
    sh(f"chroot {TGT} rc-update add nival-firstboot default")
    if swap or opts["swap"]: sh(f"chroot {TGT} rc-update add swap boot")
    sh(f"chroot {TGT} sed -i 's|^root=.*|root=UUID={ruuid}|; s|^timeout=.*|timeout={opts['wait']}|; "
       f"s|^modules=.*|modules=sd-mod,usb-storage,ext4,nvme|' /etc/update-extlinux.conf")

    status(0.90, "Applying your choices…")
    ch = opts.get("choices")
    if ch:
        data = json.dumps(ch)
        if TEST: print("WOULD APPLY:", data)
        else:
            os.makedirs(f"{TGT}/etc/nival", exist_ok=True)
            open(f"{TGT}/etc/nival/preset.json", "w").write(data)
            open(f"{TGT}/etc/hostname", "w").write(ch["host"] + "\n")
            os.makedirs(f"{TGT}/etc/X11/xorg.conf.d", exist_ok=True)
            open(f"{TGT}/etc/X11/xorg.conf.d/00-keyboard.conf", "w").write(
                'Section "InputClass"\n    Identifier "keyboard"\n    MatchIsKeyboard "on"\n'
                f'    Option "XkbLayout" "{ch["layout"]}"\nEndSection\n')
        sh(f"ln -sfn /usr/share/zoneinfo/{ch['zone']} {TGT}/etc/localtime")
        # the Wi-Fi network joined during setup, for the installed system
        sh(f"mkdir -p {TGT}/etc/NetworkManager/system-connections && "
           f"cp -a /etc/NetworkManager/system-connections/. {TGT}/etc/NetworkManager/system-connections/")

    # settings for this one PC; a USB drive can move, so it stays automatic. Nival works without them: never a reason to stop
    if opts.get("tune") is not None and not lay.disk["external"] and OPTIMIZE:
        status(0.91, "Fitting Nival to this PC…")
        try: sh(f"sh {OPTIMIZE} apply --root {TGT} --disk {dev} --skip '{','.join(opts['tune'])}'")
        except RuntimeError: notes.append("Some settings for this PC could not be made. Nival uses its automatic ones.")

    status(0.92, "Installing the boot menu…")
    if ARM:
        # the image has a kernel for the Pi and one for all other arm64 computers: keep the one this computer starts
        sh(f"chroot {TGT} apk del --no-network --commit-hooks=no " + ("linux-lts" if PI else "linux-rpi raspberrypi-bootloader"))
    if PI:
        sh(f"rm -f {TGT}/boot/efi/cmdline.txt; chroot {TGT} /usr/sbin/nival-pi-boot install")
        sh(f"test -s {TGT}/boot/efi/vmlinuz-rpi && test -s {TGT}/boot/efi/initramfs-rpi && grep -q {ruuid} {TGT}/boot/efi/cmdline.txt")
    elif UEFI:
        esp_dir = f"{TGT}/boot/efi"
        others = other_systems(esp_dir)
        # the fallback loader (EFI/BOOT) may belong to another system on a shared partition: don't overwrite it
        fallback_free = efi["format"] or not os.path.exists(f"{esp_dir}/EFI/BOOT/{BOOTFILE}")
        base = f"chroot {TGT} grub-install --target={GRUB} --efi-directory=/boot/efi"
        if lay.disk["external"] and fallback_free:
            sh(f"{base} --removable --no-nvram")          # portable drive: boots on any PC, leaves this PC alone
        else:
            try:
                sh(f"{base} --bootloader-id=Nival --recheck")
                if fallback_free: sh(f"{base} --removable --no-nvram")
            except RuntimeError:
                if not fallback_free: raise
                sh(f"{base} --removable --no-nvram")
                notes.append("This PC would not save a boot entry; pick the drive itself in the PC's boot menu.")
        wait = max(opts["wait"], 5) if others else opts["wait"]
        grub = (f'GRUB_DISTRIBUTOR="Nival"\nGRUB_TIMEOUT={wait}\nGRUB_DISABLE_SUBMENU=true\nGRUB_DISABLE_RECOVERY=true\n'
                f'GRUB_CMDLINE_LINUX_DEFAULT="modules=sd-mod,usb-storage,ext4,nvme {OPTS}"\n')
        if not TEST: open(f"{TGT}/etc/default/grub", "w").write(grub)
        if others and not TEST:
            euuid = uuid(efi)
            entries = "".join(f'menuentry "{n}" {{\n  insmod part_gpt\n  insmod fat\n  insmod chain\n'
                              f'  search --no-floppy --fs-uuid --set=root {euuid}\n  chainloader {f}\n}}\n' for n, f in others)
            with open(f"{TGT}/etc/grub.d/41_nival_others", "w") as fh:
                fh.write("#!/bin/sh\ncat <<'EOT'\n" + entries + "EOT\n")
            os.chmod(f"{TGT}/etc/grub.d/41_nival_others", 0o755)
            notes.append("Added to the boot menu: " + ", ".join(n for n, _ in others) + ".")
        sh(f"chroot {TGT} grub-mkconfig -o /boot/grub/grub.cfg")
    else:
        sh(f"chroot {TGT} extlinux --install /boot")
        mbr = "gptmbr.bin" if lay.label == "gpt" else "mbr.bin"
        sh(f"dd bs=440 count=1 conv=notrunc if={TGT}/usr/share/syslinux/{mbr} of={dev}")
        if lay.label == "gpt": sh(f"sfdisk -q --part-attrs {dev} {root['num']} LegacyBIOSBootable")
        else: sh(f"sfdisk -q --activate {dev} {root['num']}")
        sh(f"chroot {TGT} sh -c 'update-extlinux && /usr/sbin/nival-boot-entries'")

    status(0.98, "Finishing…")
    sh("sync")
    sh(umount_tree())
    status(1.0, "Done")
    return notes

# ---------------------------------------------------------------- the window
CSS = b""
_fb = os.path.join(os.path.dirname(os.path.abspath(__file__)), "nival-firstboot.py")
if os.path.exists(_fb): CSS = open(_fb).read().split('CSS = b"""')[1].split('"""')[0].encode()
CSS += b"""
.step { letter-spacing: 2px; }
progressbar trough { min-height: 10px; border-radius: 999px; background-color: rgba(255,255,255,0.10); }
progressbar progress { min-height: 10px; border-radius: 999px; background-color: #e9ecf5; }
.warn { color: #ffb38a; font-size: 14px; }
.disk { font-size: 15px; }
"""

def label(text, cls=None, **kw):
    l = Gtk.Label(label=text, xalign=0, wrap=True, **kw)
    if cls: l.get_style_context().add_class(cls)
    return l

def button(text, cb, cls="flat-btn"):
    b = Gtk.Button(label=text); b.get_style_context().add_class(cls); b.connect("clicked", cb); return b

def scrolled(child, height):
    s = Gtk.ScrolledWindow(); s.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    s.set_min_content_height(height); s.add(child); return s

def combo(items, active):
    c = Gtk.ComboBoxText()
    for key, text in items: c.append(str(key), text)
    c.set_active_id(str(active)); return c

# small screens (a Pi's 800x480 display, old netbooks): the card fills the screen, pages scroll, the buttons always stay in view
SMALL_CSS = b""".card { padding: 12px 20px; border-radius: 18px; } .title { font-size: 21px; } row { padding: 5px 6px; }
button.primary, button.flat-btn { padding: 6px 20px; }"""
def small_screen():
    s = Gdk.Screen.get_default(); return s.get_width() < 1024 or s.get_height() < 768

def fit_small(card, stack):
    prov = Gtk.CssProvider(); prov.load_from_data(SMALL_CSS)
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov, Gtk.STYLE_PROVIDER_PRIORITY_USER + 2)
    card.set_size_request(-1, -1); card.set_halign(Gtk.Align.FILL); card.set_valign(Gtk.Align.FILL)
    for m in (card.set_margin_top, card.set_margin_bottom, card.set_margin_start, card.set_margin_end): m(8)
    stack.set_vhomogeneous(False); stack.set_hhomogeneous(False); stack.set_margin_end(10)
    s = Gtk.ScrolledWindow(); s.set_policy(Gtk.PolicyType.AUTOMATIC, Gtk.PolicyType.AUTOMATIC); s.set_overlay_scrolling(False); s.add(stack)
    stack.connect("notify::visible-child", lambda *a: s.get_vadjustment().set_value(0))      # every page starts at its top
    return s

class Background(Gtk.DrawingArea):
    """The picture behind everything. It never asks for a size of its own: a picture as big as the screen would not let the window
    shrink to what is left beside the title bar, and then nothing is drawn at all."""
    def __init__(self): super().__init__(); self.pb = None; self.connect("draw", self.paint)
    def set_from_pixbuf(self, pb): self.pb = pb; self.queue_draw()
    def paint(self, w, cr):
        if self.pb: Gdk.cairo_set_source_pixbuf(cr, self.pb, 0, 0); cr.paint()
        return False

class Installer(Gtk.Window):
    def __init__(self):
        super().__init__(title="Install Nival")
        prov = Gtk.CssProvider(); prov.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov, Gtk.STYLE_PROVIDER_PRIORITY_USER + 1)
        if small_screen(): s = Gdk.Screen.get_default(); self.set_default_size(s.get_width(), s.get_height()); self.maximize()
        else: self.set_default_size(1100, 720); self.set_position(Gtk.WindowPosition.CENTER)
        self.connect("delete-event", lambda *a: self.busy)   # can't close while installing
        self.connect("destroy", Gtk.main_quit)
        self.busy = False
        self.disks, self.disk, self.lay, self.mode, self.notes = [], None, None, "erase", []

        overlay = Gtk.Overlay(); self.add(overlay)
        self.bg = Background(); overlay.add(self.bg); self.connect("size-allocate", self.paint_bg)
        card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL); card.get_style_context().add_class("card")
        card.set_halign(Gtk.Align.CENTER); card.set_valign(Gtk.Align.CENTER); card.set_size_request(700, 500)
        self.stack = Gtk.Stack(transition_type=Gtk.StackTransitionType.SLIDE_LEFT_RIGHT, transition_duration=220)
        card.pack_start(fit_small(card, self.stack) if small_screen() else self.stack, True, True, 0)
        self.err = label("", "warn"); card.pack_start(self.err, False, False, 0)
        nav = Gtk.Box(spacing=8); nav.set_margin_top(8 if small_screen() else 12)
        self.back = button("Back", self.go_back); self.next = button("Continue", self.go_next, "primary")
        nav.pack_start(self.back, False, False, 0); nav.pack_end(self.next, False, False, 0)
        card.pack_end(nav, False, False, 0); overlay.add_overlay(card)

        for name in ("welcome", "network", "region", "style", "disk", "mode", "parts", "options", "tune", "confirm", "work", "done"):
            self.stack.add_named(getattr(self, "p_" + name)(), name)
        self.page = next((a[7:] for a in sys.argv if TEST and a.startswith("--page=")), "welcome")
        if TEST and self.page not in ("welcome", "network", "region", "style", "disk"):      # as if the first drive had been picked
            self.disk = disks()[0]; self.lay = Layout(self.disk); plan_erase(self.lay, False)
        self.show_page()

    def paint_bg(self, w, a):
        if getattr(self, "_bs", None) == (a.width, a.height): return
        self._bs = (a.width, a.height)
        try: self.bg.set_from_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_scale(BG, a.width, a.height, False))
        except GLib.Error: pass

    def frame(self, title, sub):
        b = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        b.pack_start(label(title, "title"), False, False, 0)
        if sub: b.pack_start(label(sub, "sub"), False, False, 0)
        return b

    def order(self):
        return ["welcome", "network", "region", "style", "disk", "mode"] + (["parts"] if self.mode == "manual" else []) + ["options", "tune", "confirm", "work", "done"]

    def show_page(self):
        name = self.page; self.stack.set_visible_child_name(name); self.err.set_text("")
        self.back.set_visible(name not in ("welcome", "work", "done"))
        self.next.set_visible(name != "work")
        self.next.set_label({"confirm": "Install", "done": "Restart now"}.get(name, "Continue"))
        self.next.set_sensitive(True)
        if name == "network": self.wifi_scan()
        elif name == "disk": self.fill_disks()
        elif name == "mode": self.mode_note.set_text(f"Drive: {self.disk['model']}  {human(self.disk['size'])}  ({self.disk['dev']})")
        elif name == "parts": self.fill_parts()
        elif name == "options": self.fill_options()
        elif name == "tune": self.fill_tune()
        elif name == "confirm": self.fill_confirm()

    def go_back(self, *a):
        o = self.order(); self.page = o[o.index(self.page) - 1]; self.show_page()

    def go_next(self, *a):
        name = self.page
        if name == "done": return self.restart()
        try:
            if name == "disk":
                if not self.disk: raise ValueError("Pick a drive.")
                self.lay = Layout(self.disk)
            elif name == "mode":
                self.mode = next(k for k, r in self.modes.items() if r.get_active())
                self.lay = Layout(self.disk)          # start again from what is really on the drive
                if self.mode == "free": plan_free(Layout(self.disk), False)     # fail here, not later
                if self.mode == "shrink" and not self.shrinkable():
                    raise ValueError("No Windows (NTFS) or Linux (ext4) partition on this drive can be shrunk.")
            elif name == "parts" and self.lay.problem():
                raise ValueError(self.lay.problem())
            elif name == "options":
                if self.mode != "manual":
                    self.lay = Layout(self.disk)
                    if self.mode == "shrink":
                        plan_shrink(self.lay, int(self.victim.get_active_id()), int(self.give.get_value() * GB), self.home.get_active())
                    else: (plan_erase if self.mode == "erase" else plan_free)(self.lay, self.home.get_active())
                if self.lay.problem(): raise ValueError(self.lay.problem())
        except (ValueError, OSError) as e:
            self.err.set_text(str(e)); return
        o = self.order(); self.page = o[o.index(name) + 1]; self.show_page()
        if self.page == "work": self.start()

    # ---- pages
    def p_welcome(self):
        b = self.frame("Install Nival", "Nival will be copied onto a drive in this PC, or onto a USB drive. "
                       "You choose the drive and how it is partitioned. Nothing is changed until you press Install on the last page.")
        b.pack_start(label(f"This is a {_model()}. Nival will set itself up to match." if PI else f"This PC starts in {'UEFI' if UEFI else 'BIOS (legacy)'} mode. Nival will set itself up to match.", "sub"), False, False, 8)
        return b

    # ---- internet and personal choices
    def p_network(self):
        b = self.frame("Connect to the internet", "Optional. The network you join here is remembered on the installed system.")
        self.wlist = Gtk.ListBox(); b.pack_start(scrolled(self.wlist, 200), True, True, 0)
        self.wpass = Gtk.Entry(placeholder_text="Wi-Fi password", visibility=False); b.pack_start(self.wpass, False, False, 0)
        row = Gtk.Box(spacing=8)
        row.pack_start(button("Connect", self.wifi_join, "primary"), False, False, 0)
        row.pack_start(button("Search again", lambda *_: self.wifi_scan()), False, False, 0)
        b.pack_start(row, False, False, 0)
        self.wmsg = label("", "sub"); b.pack_start(self.wmsg, False, False, 0)
        return b

    def wifi_scan(self):
        self.wmsg.set_text("Looking for networks…")
        def work():
            if TEST: found = "Home Wi-Fi:82:WPA2\nCafe:40:\n"
            else: found = out(["nmcli", "-t", "-f", "SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "yes"])
            GLib.idle_add(self.wifi_show, found)
        threading.Thread(target=work, daemon=True).start()

    def wifi_show(self, found):
        for ch in self.wlist.get_children(): self.wlist.remove(ch)
        seen = set()
        for line in found.splitlines():
            f = re.split(r"(?<!\\):", line)
            if len(f) < 3 or not f[0] or f[0] in seen: continue
            seen.add(f[0]); name = f[0].replace("\\:", ":")
            l = label(f"{name}    {f[1]}%{'    password' if f[2] else ''}"); l.ssid = name; self.wlist.add(l)
        self.wlist.show_all(); self.wmsg.set_text("" if seen else "No Wi-Fi networks found. A cable also works.")

    def wifi_join(self, *a):
        row = self.wlist.get_selected_row()
        if not row: self.wmsg.set_text("Pick a network first."); return
        name = row.get_child().ssid; cmd = ["nmcli", "--wait", "30", "device", "wifi", "connect", name]
        if self.wpass.get_text(): cmd += ["password", self.wpass.get_text()]
        self.wmsg.set_text("Connecting…")
        def work():
            ok = TEST or subprocess.run(cmd, capture_output=True).returncode == 0
            GLib.idle_add(self.wmsg.set_text, f"Connected to {name}." if ok else "Could not connect. Check the password.")
        threading.Thread(target=work, daemon=True).start()

    def row(self, grid, n, text, widget):
        grid.attach(label(text), 0, n, 1, 1); widget.set_hexpand(True); grid.attach(widget, 1, n, 1, 1); return widget

    def p_region(self):
        b = self.frame("Your PC", "Name it, and set your keyboard and time zone.")
        g = Gtk.Grid(column_spacing=18, row_spacing=12); b.pack_start(g, False, False, 6)
        self.host = self.row(g, 0, "Computer name", Gtk.Entry(text="nival"))
        layouts, sec = [], False
        try:
            for line in open("/usr/share/X11/xkb/rules/base.lst"):
                if line.startswith("!"): sec = line.startswith("! layout"); continue
                if sec and line.strip(): layouts.append(tuple(x.strip() for x in line.split(None, 1)))
        except OSError: layouts = [("us", "English (US)")]
        self.layout = self.row(g, 1, "Keyboard", combo(layouts, "us"))
        self.layout.connect("changed", lambda c: TEST or subprocess.run(["setxkbmap", c.get_active_id()]))
        base, zones = "/usr/share/zoneinfo", ["UTC"]
        for region in ("Africa", "America", "Asia", "Atlantic", "Australia", "Europe", "Indian", "Pacific"):
            for dp, _, fs in os.walk(f"{base}/{region}"): zones += [os.path.relpath(os.path.join(dp, f), base) for f in fs]
        self.zone = self.row(g, 2, "Time zone", combo([(z, z) for z in sorted(zones)], "UTC"))
        return b

    def p_style(self):
        b = self.frame("Make it yours", "All of this can be changed later in Settings.")
        g = Gtk.Grid(column_spacing=18, row_spacing=10); b.pack_start(g, False, False, 0)
        colours = [("#000000", "Mono"), ("#5b6cc9", "Glacier"), ("#3a9bd9", "Ice"), ("#2f9e6e", "Pine"),
                   ("#8e5bd9", "Aurora"), ("#d9653a", "Ember"), ("#d94f7c", "Rose"), ("#c9a23a", "Gold")]
        self.accent = self.row(g, 0, "Accent colour", combo(colours, "#000000"))
        self.hide = self.row(g, 1, "Dock", combo([("TRUE", "Hides until you need it"), ("FALSE", "Always showing")], "TRUE"))
        self.anim = self.row(g, 2, "Animations", combo([("Fast", "Fast"), ("Normal", "Normal")], "Fast"))
        self.blur = self.row(g, 3, "Glass blur", combo([("4", "Light"), ("10", "Medium"), ("14", "Strong")], "4" if WEAK else "10"))
        self.corner = self.row(g, 4, "Corners", combo([("12", "Slightly round"), ("28", "Round"), ("36", "Very round")], "28"))
        b.pack_start(label("Apps to add after the first login", "sub"), False, False, 4)
        ag = Gtk.Grid(column_spacing=24, row_spacing=6); b.pack_start(ag, False, False, 0); self.appboxes = []
        apps = [("Steam", "com.valvesoftware.Steam"), ("Discord", "com.discordapp.Discord"), ("Spotify", "com.spotify.Client"),
                ("VLC", "org.videolan.VLC"), ("OBS Studio", "com.obsproject.Studio"), ("LibreOffice", "org.libreoffice.LibreOffice"),
                ("GIMP", "org.gimp.GIMP"), ("Sober (Roblox)", "org.vinegarhq.Sober")]
        for n, (name, app) in enumerate(apps):
            cb = Gtk.CheckButton(label=name); ag.attach(cb, n % 4, n // 4, 1, 1); self.appboxes.append((cb, app))
        return b

    def choices(self):
        host = re.sub(r"[^A-Za-z0-9-]", "", self.host.get_text()).strip("-")[:60] or "nival"
        return {"host": host, "layout": self.layout.get_active_id(), "zone": self.zone.get_active_id(),
                "accent": self.accent.get_active_id(), "apps": [a for c, a in self.appboxes if c.get_active()],
                "style": {"HIDE": self.hide.get_active_id(), "ANIM": self.anim.get_active_id(),
                          "BLUR": self.blur.get_active_id(), "CORNER": self.corner.get_active_id()}}

    def p_disk(self):
        b = self.frame("Which drive?", "The USB stick Nival is running from is not listed.")
        self.dlist = Gtk.ListBox(); self.dlist.connect("row-selected", self.pick_disk)
        b.pack_start(scrolled(self.dlist, 260), True, True, 0)
        b.pack_start(button("Look for drives again", lambda *_: self.fill_disks()), False, False, 0)
        return b

    def pick_disk(self, box, row):
        self.disk = row.get_child().disk if row else None

    def fill_disks(self):
        keep = self.disk and self.disk["dev"]
        for r in self.dlist.get_children(): r.destroy()
        for d in disks():
            kind = "USB drive" if d["external"] else {"nvme": "NVMe SSD", "sata": "SATA drive", "mmc": "SD / eMMC"}.get(d["tran"], "Drive")
            parts = [f"{p['fs'] or 'empty'} {human(p['size'] * 512)}" for p in Layout(d).parts if not p["locked"]] if not TEST else ["vfat 273 MB", "ntfs 102 GB"]
            l = label(f"{d['model']}    {human(d['size'])}    {kind}    {d['dev']}\n" + (", ".join(parts) or "no partitions listed"), "disk")
            l.disk = d; self.dlist.add(l)
        self.dlist.show_all()
        rows = self.dlist.get_children()
        if not rows: self.err.set_text("No drive of 12 GB or more was found.")
        for r in rows:
            if r.get_child().disk["dev"] == keep: self.dlist.select_row(r)

    def p_mode(self):
        b = self.frame("How should the drive be used?", "")
        self.mode_note = label("", "sub"); b.pack_start(self.mode_note, False, False, 0)
        self.modes, group = {}, None
        for key, title, sub in (
                ("erase", "Erase the whole drive", "Simplest. Everything on the drive is deleted."),
                ("free", "Install into unused space", "Keeps what is there. Needs at least 12 GB not used by any partition."),
                ("shrink", "Shrink Windows or Linux and install beside it", "Keeps the other system and its files. Back up first."),
                ("manual", "Partition it myself", "Create, delete, shrink and assign partitions.")):
            r = Gtk.RadioButton.new_with_label_from_widget(group, title); group = group or r
            self.modes[key] = r; b.pack_start(r, False, False, 0); b.pack_start(label(sub, "sub"), False, False, 0)
        return b

    def p_parts(self):
        b = self.frame("Partitions", "Pick a line, then change it. These are only plans until you press Install.")
        self.plist = Gtk.ListBox(); self.plist.connect("row-selected", self.pick_part)
        b.pack_start(scrolled(self.plist, 190), True, True, 0)

        edit = Gtk.Box(spacing=8)
        self.use = combo([("none" if k is None else k, v) for k, v in USES.items()], "none")
        self.fmt = Gtk.CheckButton(label="Format (erase)")
        self.use.connect("changed", self.change_use); self.fmt.connect("toggled", self.change_fmt)
        self.delbtn = button("Delete", self.delete_part)
        for w in (label("Use as:"), self.use, self.fmt): edit.pack_start(w, False, False, 0)
        edit.pack_end(self.delbtn, False, False, 0); b.pack_start(edit, False, False, 0)

        new = Gtk.Box(spacing=8)
        self.size = Gtk.SpinButton.new_with_range(0.1, 100000, 1); self.size.set_digits(1)
        self.addbtn = button("New partition", self.add_part)
        for w in (label("Size (GB):"), self.size, self.addbtn): new.pack_start(w, False, False, 0)
        self.shrinkbtn = button("Shrink to size", self.shrink_part); new.pack_start(self.shrinkbtn, False, False, 0)
        new.pack_end(button("Start over", self.reset_parts), False, False, 0)
        new.pack_end(button("Empty the drive", self.wipe_parts), False, False, 0)
        b.pack_start(new, False, False, 0)
        return b

    def fill_parts(self, select=None):
        self.filling = True
        for r in self.plist.get_children(): r.destroy()
        lay = self.lay
        items = [(p["start"], "part", p) for p in lay.parts] + [(s, "free", (s, z)) for s, z in lay.free()]
        for _, kind, it in sorted(items, key=lambda x: x[0]):
            if kind == "free":
                text = f"      unused space    {human(lay.bytes(it[1]))}"
            else:
                what = "extended (holds others)" if it["locked"] else f"{it['fs'] or ('new' if it['new'] else 'no file system')} {it['label']}".strip()
                use = f"    →  {USES[it['use']]}{'  (format)' if it['format'] else ''}" if it["use"] else ""
                text = f"{node(lay.dev, it['num'])}    {human(lay.bytes(it['size']))}    {what}{use}"
            l = label(text, "disk"); l.item = (kind, it); self.plist.add(l)
        self.plist.show_all()
        self.filling = False
        for r in self.plist.get_children():
            if select is not None and r.get_child().item[1] is select: self.plist.select_row(r)
        self.pick_part(self.plist, self.plist.get_selected_row())

    def selected(self):
        r = self.plist.get_selected_row()
        return r.get_child().item if r else (None, None)

    def pick_part(self, box, row):
        if getattr(self, "filling", False): return
        kind, it = self.selected()
        self.filling = True
        part = kind == "part" and not it["locked"]
        self.use.set_sensitive(part); self.use.set_active_id((it["use"] or "none") if part else "none")
        self.fmt.set_active(bool(part and it["format"]))
        self.fmt.set_sensitive(bool(part and it["use"] in ("efi", "home") and not it["new"]))
        self.delbtn.set_sensitive(part and it["num"] <= (128 if self.lay.label == "gpt" else 4))
        can = bool(part and not it["new"] and it["fs"] in ("ntfs", "ext4"))
        self.addbtn.set_sensitive(kind == "free"); self.shrinkbtn.set_sensitive(can); self.size.set_sensitive(kind == "free" or can)
        if can:
            gb = self.lay.bytes(it["size"]) / GB
            self.size.set_range(0.1, gb); self.size.set_value(gb)
        if kind == "free":
            gb = self.lay.bytes(it[1]) / GB
            self.size.set_range(0.1, max(0.1, gb)); self.size.set_value(gb)
        self.filling = False

    def change_use(self, *a):
        kind, p = self.selected()
        if self.filling or kind != "part": return
        u = self.use.get_active_id(); self.lay.assign(p, None if u == "none" else u); self.fill_parts(p)

    def change_fmt(self, *a):
        kind, p = self.selected()
        if self.filling or kind != "part" or not p["use"]: return
        self.lay.assign(p, p["use"], format=self.fmt.get_active()); self.fill_parts(p)

    def delete_part(self, *a):
        kind, p = self.selected()
        if kind == "part": self.lay.delete(p); self.fill_parts()

    def shrink_part(self, *a):
        kind, p = self.selected()
        if kind != "part": return
        try: self.lay.shrink(p, int(self.size.get_value() * GB))
        except ValueError as e: self.err.set_text(str(e)); return
        self.err.set_text(""); self.fill_parts(p)

    def shrinkable(self):
        return [p for p in Layout(self.disk).parts if p["fs"] in ("ntfs", "ext4") and not p["locked"]]

    def add_part(self, *a):
        kind, it = self.selected()
        if kind != "free": return
        start, free = it
        want = self.lay.sectors(int(self.size.get_value() * GB))
        if want >= free - self.lay.sectors(int(0.1 * GB)): want = free     # "all of it", despite rounding
        try: p = self.lay.add(start, want)
        except ValueError as e: self.err.set_text(str(e)); return
        self.err.set_text(""); self.fill_parts(p)

    def reset_parts(self, *a): self.lay = Layout(self.disk); self.fill_parts()
    def wipe_parts(self, *a): self.lay.wipe(); self.fill_parts()

    def p_options(self):
        b = self.frame("Options", "")
        self.shrinkbox = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        r1 = Gtk.Box(spacing=8); self.victim = Gtk.ComboBoxText(); self.victim.connect("changed", self.victim_changed)
        r1.pack_start(label("Shrink:"), False, False, 0); r1.pack_start(self.victim, False, False, 0)
        r2 = Gtk.Box(spacing=8); self.give = Gtk.SpinButton.new_with_range(13, 100000, 1)
        r2.pack_start(label("Take from it for Nival (GB):"), False, False, 0); r2.pack_start(self.give, False, False, 0)
        self.shrink_note = label("", "sub")
        for w in (r1, r2, self.shrink_note): self.shrinkbox.pack_start(w, False, False, 0)
        b.pack_start(self.shrinkbox, False, False, 0)
        self.home = Gtk.CheckButton(label="Separate partition for personal files (/home)")
        self.home_note = label("Needs 40 GB or more. Your files then survive a reinstall of the system.", "sub")
        b.pack_start(self.home, False, False, 0); b.pack_start(self.home_note, False, False, 0)
        self.swap = combo([(0, "none"), (2, "2 GB"), (4, "4 GB"), (8, "8 GB"), (16, "16 GB")], 4 if RAM < 7000 else 0)      # little memory: some room for a big game
        self.wait = combo([(1, "1 second"), (2, "2 seconds"), (5, "5 seconds"), (10, "10 seconds")], 2)
        for text, w in (("Swap file (extra room when memory runs out):", self.swap), ("Boot menu waits:", self.wait)):
            row = Gtk.Box(spacing=8); row.pack_start(label(text), False, False, 0); row.pack_start(w, False, False, 0)
            b.pack_start(row, False, False, 4)
        return b

    def fill_options(self):
        auto = self.mode != "manual"
        self.home.set_visible(auto); self.home_note.set_visible(auto)
        self.shrinkbox.set_visible(self.mode == "shrink")
        if self.mode == "shrink":
            self.victim.remove_all()
            found = self.shrinkable()
            for p in sorted(found, key=lambda p: -p["size"]):
                self.victim.append(str(p["num"]), f"{node(self.disk['dev'], p['num'])}  {p['fs']} {p['label']}  {human(p['size'] * 512)}")
            self.victim.set_active(0)

    def victim_changed(self, *a):
        num = self.victim.get_active_id()
        if num is None: return
        lay = Layout(self.disk)
        try: smallest, now = lay.limits(next(p for p in lay.parts if p["num"] == int(num)))
        except ValueError as e:
            self.shrink_note.set_text(str(e)); self.give.set_sensitive(False); return
        most = int((now - smallest) / GB)
        if most < 13:
            self.shrink_note.set_text("It is too full to make room for Nival."); self.give.set_sensitive(False); return
        self.give.set_sensitive(True); self.give.set_range(13, most); self.give.set_value(min(most, max(13, most // 2)))
        self.shrink_note.set_text(f"Up to {most} GB can be taken. It keeps at least {human(smallest)}.")

    # ---- settings that fit this PC (nival-optimize finds them)
    def p_tune(self):
        b = self.frame("Tuned for this PC", "Nival looked at your hardware. Untick anything you don't want.")
        self.tunes, self.tuned = [], None
        self.tpc = label("", "sub"); b.pack_start(self.tpc, False, False, 0)
        self.tbox = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4); b.pack_start(scrolled(self.tbox, 230), True, True, 0)
        b.pack_start(label("Set by itself at every start: power modes, screen speed, memory, game settings. Overclocking stays off; Nival Boost has it.", "sub"), False, False, 0)
        return b

    def fill_tune(self):
        if self.tuned == self.disk["dev"]: return
        self.tuned = self.disk["dev"]; self.tunes = []
        for c in self.tbox.get_children(): c.destroy()
        cpu = next((l.split(":", 1)[1].strip() for l in open("/proc/cpuinfo") if l.startswith("model name")), _model() or "This PC")
        self.tpc.set_text(f"{cpu}, {-(-RAM // 2048) * 2} GB memory, {self.disk['model']}")
        if self.disk["external"]:
            self.tbox.pack_start(label("This is a USB drive. It can move to another PC, so Nival fits itself to each one when it starts."), False, False, 8)
            self.tbox.show_all(); return
        wait = label("Measuring the drive…", "sub"); self.tbox.pack_start(wait, False, False, 8); self.tbox.show_all(); self.next.set_sensitive(False)
        def work():
            try: found = subprocess.run(["sh", OPTIMIZE, "plan", "--root", SRC if os.path.isdir(SRC) else "", "--disk", self.disk["dev"]], capture_output=True, text=True, timeout=40).stdout
            except (OSError, subprocess.SubprocessError): found = ""
            GLib.idle_add(self.show_tune, wait, found)
        threading.Thread(target=work, daemon=True).start()

    def show_tune(self, wait, found):
        wait.destroy()
        for line in found.splitlines():
            f = line.split("\t")
            if len(f) != 3: continue
            c = Gtk.CheckButton(label=f[1], active=True); c.item = f[0]; self.tunes.append(c)
            why = label(f[2], "sub"); why.set_margin_start(28); why.set_margin_bottom(6)
            self.tbox.pack_start(c, False, False, 0); self.tbox.pack_start(why, False, False, 0)
        if not self.tunes: self.tbox.pack_start(label("Nothing to change: Nival's automatic settings already fit this PC."), False, False, 8)
        self.tbox.show_all()
        if self.page == "tune": self.next.set_sensitive(True)

    def p_confirm(self):
        b = self.frame("Check before installing", "")
        inner = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        self.cwarn = label("", "warn"); self.cdo = label("", "sub")
        inner.pack_start(self.cwarn, False, False, 0); inner.pack_start(self.cdo, False, False, 0)
        b.pack_start(scrolled(inner, 250), True, True, 0)
        b.pack_start(label("Nival asks for your name, password, Wi-Fi and time zone the first time it starts.", "sub"), False, False, 0)
        return b

    def fill_confirm(self):
        lost, done = self.lay.summary()
        if not UEFI and not self.lay.newtable:
            lost.append("The drive's current boot menu is replaced: other systems on it will not be offered at start")
        self.cwarn.set_text("Will be permanently erased:\n" + "\n".join("  • " + s for s in lost) if lost else "No existing files are erased.")
        self.cdo.set_text(f"On {self.disk['model']} ({self.disk['dev']}):\n" + "\n".join("  • " + s for s in done))

    def p_work(self):
        b = self.frame("Installing Nival", "Don't turn off the PC. This takes a few minutes.")
        self.bar = Gtk.ProgressBar(); b.pack_start(self.bar, False, False, 8)
        self.wstat = label("", "sub"); b.pack_start(self.wstat, False, False, 0)
        self.werr = label("", "error", selectable=True); b.pack_start(scrolled(self.werr, 150), True, True, 0)
        return b

    def p_done(self):
        b = self.frame("Nival is installed", "Restart, then remove the Nival USB stick when the screen goes dark. "
                       "Nival will greet you with a short setup.")
        self.done_notes = label("", "sub"); b.pack_start(self.done_notes, False, False, 0)
        return b

    # ---- running it
    def status(self, frac, text):
        GLib.idle_add(lambda: (self.bar.set_fraction(frac), self.wstat.set_text(text)) and False)

    def start(self):
        self.busy = True
        opts = {"swap": int(self.swap.get_active_id()), "wait": int(self.wait.get_active_id()), "choices": self.choices(),
                "tune": [c.item for c in self.tunes if not c.get_active()]}
        def work():
            try:
                self.notes = install(self.lay, opts, self.status)
                GLib.idle_add(self.finished)
            except Exception as e:
                subprocess.run(umount_tree() + " 2>/dev/null", shell=True)
                GLib.idle_add(self.failed, str(e))
        threading.Thread(target=work, daemon=True).start()

    def finished(self):
        self.busy = False; self.page = "done"; self.show_page(); self.done_notes.set_text("\n".join(self.notes))

    def failed(self, msg):
        self.busy = False
        self.wstat.set_text("The install did not finish. Changes already made to the chosen drive stay; other drives were not touched.")
        self.werr.set_text(msg[-900:])
        try: open("/tmp/nival-installer.log", "w").write(msg)
        except OSError: pass

    def restart(self):
        if TEST: print("WOULD RESTART"); Gtk.main_quit(); return
        subprocess.run(["reboot"])

if __name__ == "__main__":
    if not TEST and os.geteuid() != 0: sys.exit("run with doas")
    w = Installer(); w.show_all(); w.show_page(); Gtk.main()
