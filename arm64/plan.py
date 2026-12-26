import re,sys,json,os
S=os.path.dirname(os.path.abspath(__file__))
def idx(t):
    P={}
    for b in t.split("\n\n"):
        d={}
        for l in b.split("\n"):
            if len(l)>1 and l[1]==":": d.setdefault(l[0],l[2:])
        if "P" in d: P[d["P"]]=d
    return P
arm={}
for r in ("main","community"): arm.update({k:v for k,v in idx(open(S+"/idx."+r).read()).items() if k not in arm})
inst=idx(open("/lib/apk/db/installed",errors="replace").read())
drop=re.compile(r"^(qemu|docker|containerd|runc|github-cli|raylib|gtk-doc|autoconf|automake|libtool|build-base|gcc$|g\+\+|binutils|fortify|libc-dev|make$|patch$|m4$|bison|ovmf|mingw|syslinux|intel-|linux-firmware-(i915|xe|amd-ucode|amdnpu|3com|adaptec|advansys|dsp56k|e100|sb16|cxgb|liquidio|netronome|mellanox|qlogic|qed|bnx2x|vxge)|linux-nival|nival-|\.nival|libva-intel|libvpl|xf86-video-(vesa|intel)|grub-bios|steam|gamemode-x|gcompat|cpio$)|-(dev|doc|static|dbg)$")
want=[p for p in inst if p in arm and not drop.search(p)]
missing=[p for p in inst if p not in arm and not drop.search(p)]
extra=["linux-lts","linux-rpi","raspberrypi-bootloader","grub","grub-efi","mesa-vulkan-broadcom","mesa-vulkan-freedreno","mesa-vulkan-panfrost","mesa-vulkan-swrast","linux-firmware-brcm","linux-firmware-cypress","firefox-esr","dosfstools","mkinitfs","efibootmgr"]
extra=[e for e in extra if e in arm]
prov={}
for n,d in arm.items():
    prov.setdefault(n,n)
    for x in d.get("p","").split(): prov.setdefault(re.split(r"[=<>~]",x)[0],n)
allp=set(want)|set(extra); seen=set(); todo=list(allp); fail=set()
while todo:
    n=todo.pop()
    if n in seen: continue
    seen.add(n)
    for x in arm[n].get("D","").split():
        if x[0]=="!": continue
        x=re.split(r"[=<>~]",x)[0]; q=prov.get(x)
        if q is None: fail.add((n,x)); continue
        if not any(prov.get(x)==y or x in arm[y].get("p","") for y in allp&seen) : todo.append(q)
need=set()
for n in allp:
    for x in arm[n].get("D","").split():
        q=prov.get(re.split(r"[=<>~]",x)[0]) if x[0]!="!" else None
        if q and q!=n: need.add(q)
top=sorted(p for p in allp if p not in need or p in extra)
sz=lambda s:sum(int(arm[p]["I"]) for p in s)/1e6
print(len(want),"kept,",len(seen),"with parts,",len(top),"top level; installed %.0f MB, download %.0f MB"%(sz(seen),sum(int(arm[p]["S"]) for p in seen)/1e6))
print("missing on arm64:",missing,"unknown needs:",list(fail)[:5]); print("extra ok:",extra)
print("biggest:",[(p,int(arm[p]["I"])//1000000) for p in sorted(seen,key=lambda p:-int(arm[p]["I"]))[:22]])
# the firmware collection would bring back the PC-only parts: keep every wanted part by name instead
allp-={"linux-firmware"}; top=sorted(set(top)-{"linux-firmware"}|{p for p in allp if p.startswith("linux-firmware-")}|{"icu-data-en"}&allp)
open(S+"/pkgs","w").write("\n".join(sorted(allp))+"\n"); open(S+"/top","w").write("\n".join(top)+"\n")
