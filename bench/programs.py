#!/usr/bin/python3 -I
"""Everyday programs: Nival's own against CachyOS's own, on the same PC, kernel and files, taking turns.
   python3 programs.py [rounds]     needs CachyOS's drive visible read-only at /mnt/cachy-run (ends with a table)
It compares the programs each system ships. It does not compare kernels, games or memory use."""
import json, os, random, shutil, statistics as st, subprocess, sys, tempfile, time

CACHY = "/mnt/cachy-run"
ROUNDS = int(sys.argv[1]) if len(sys.argv) > 1 else 5
T = {   # name: (what it is, command inside the work folder)
 "sha":     ("Checksum of a big file (sha256)", "sha256sum big big big big big big > /dev/null"),
 "ssl":     ("Encryption (OpenSSL AES-256)", "openssl enc -aes-256-ctr -K 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff -iv 00112233445566778899aabbccddeeff -in big > /dev/null; openssl enc -aes-256-cbc -K 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff -iv 00112233445566778899aabbccddeeff -in big > /dev/null"),
 "rsa":     ("Signing keys (OpenSSL, 20 RSA-2048)", "i=0; while [ $i -lt 20 ]; do openssl genrsa 2048 >/dev/null 2>&1; i=$((i+1)); done"),
 "grep":    ("Searching text (grep)", "grep -cE '(ab|cd)+[xyz]{2}' text; grep -ci 'zebra' text text text; grep -c 'q[a-f]*z' text"),
 "awk":     ("Counting words (awk)", "awk '{for(i=1;i<=NF;i++)n[$i]++} END{for(k in n)c++; print c}' text"),
 "sed":     ("Replacing text (sed)", "sed -E 's/([a-f]+)z/<\\1>/g; s/the/THE/g' text > /dev/null"),
 "perl":    ("Perl script", "perl -e 'my %h; for (1..900000) { $h{$_ % 7001} .= chr(65+$_%26) } my $n=0; for (values %h) { $n++ while /A.{3}E/g } print $n'"),
 "bash":    ("Bash script, 400,000 steps", "bash -c 'x=0; for ((i=0;i<400000;i++)); do ((x+=i%7)); s=${x:0:3}; done; echo $x'"),
 "tar":     ("Packing and unpacking 4,000 files (tar)", "tar cf t.tar many && rm -rf out && mkdir out && tar xf t.tar -C out && rm -rf out t.tar"),
 "git":     ("Git: add and commit 4,000 files", "rm -rf g && cp -r many g && cd g && git init -q . && git add . && git -c user.name=a -c user.email=a@a commit -qm a && git log --stat | tail -1; cd .. && rm -rf g"),
 "ungzip":  ("Unpacking gzip", "for i in 1 2 3 4; do gzip -dc text.gz > /dev/null; done"),
 "unzstd":  ("Unpacking zstd", "for i in 1 2 3 4 5 6 7 8; do zstd -dqc text.zst > /dev/null; done"),
 "bzip2":   ("Packing with bzip2", "head -c 12000000 text | bzip2 -9 > /dev/null"),
 "brotli":  ("Packing with brotli (web pages)", "head -c 12000000 text | brotli -q 7 -c > /dev/null"),
 "decode":  ("Playing video fast (H.264 decoding)", "ffmpeg -v error -stream_loop 5 -i clip.mp4 -f null -"),
 "x265":    ("Video encoding (HEVC)", "ffmpeg -v error -t 2 -i clip.mp4 -c:v libx265 -preset fast -x265-params log-level=none -f null -"),
 "photo":   ("Photo editing (ImageMagick)", "magick photo.png -resize 60% -gaussian-blur 0x3 -modulate 110,120 ppm:- > /dev/null"),
 "pyregex": ("Python: text and patterns", "python3 -c \"import re,hashlib,collections;t=open('text').read(9000000);print(len(re.findall(r'\\b[a-c]\\w+z\\b',t)),len(collections.Counter(t.split())));[hashlib.md5(t[i:i+999].encode()).digest() for i in range(0,3000000,9)]\""),
}

def box(system, cmd, work):
    root = ["--ro-bind", CACHY if system == "CachyOS" else "/", "/"]
    env = {"PATH": "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin", "HOME": "/tmp", "LC_ALL": "C.UTF-8"}
    if system == "Nival":            # each system as it comes: Nival loads its own fast functions into every app
        env.update({k: v for k, v in os.environ.items() if k == "LD_PRELOAD" or k.startswith("MIMALLOC")})
    return ["bwrap", *root, "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--bind", work, "/mnt", "--chdir", "/mnt", "--unshare-net", "--clearenv",
            *[x for k, v in env.items() for x in ("--setenv", k, v)], "sh", "-c", cmd]

def main():
    if not os.path.exists(CACHY + "/usr/bin/bash"): sys.exit("CachyOS is not at " + CACHY)
    work = tempfile.mkdtemp(prefix="nival-programs-", dir="/dev/shm")
    try:
        rnd = random.Random(5); words = ["".join(rnd.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(rnd.randint(2, 9))) for _ in range(9000)]
        text = "\n".join(" ".join(rnd.choices(words, k=11)) for _ in range(380000)); open(work + "/text", "w").write(text)
        open(work + "/big", "wb").write(rnd.randbytes(160 << 20)); os.mkdir(work + "/many")
        for i in range(4000):
            d = "%s/many/%02d" % (work, i % 40); os.makedirs(d, exist_ok=True); open("%s/f%d" % (d, i), "w").write(text[i * 700:i * 700 + 2500])
        sh = lambda c: subprocess.run(c, shell=True, cwd=work, check=True)
        sh("gzip -kc text > text.gz; zstd -q -k text -o text.zst; ffmpeg -v error -f lavfi -i testsrc2=s=1920x1080:r=30:d=5 -c:v libx264 -preset veryfast clip.mp4; ffmpeg -v error -i clip.mp4 -vf scale=5120:-2 -frames:v 1 photo.png")
        got = {k: {"Nival": [], "CachyOS": []} for k in T}; bad = {}
        for r in range(ROUNDS + 1):                                  # the first round only warms up
            for k in T:
                if k in bad: continue
                for s in ("Nival", "CachyOS") if r % 2 else ("CachyOS", "Nival"):
                    a = time.perf_counter(); p = subprocess.run(box(s, T[k][1], work), capture_output=True, text=True); b = time.perf_counter() - a
                    if p.returncode: bad[k] = "%s: %s" % (s, p.stderr.strip()[-150:]); break
                    if r: got[k][s].append(b)
            print("round %d of %d" % (r, ROUNDS), flush=True)
        won = {"Nival": 0, "CachyOS": 0, "equal": 0}; ratios = []
        print("\n%-42s %9s %9s" % ("seconds, less is better", "Nival", "CachyOS"))
        for k, (name, _c) in T.items():
            if k in bad: print("%-42s did not run (%s)" % (name, bad[k])); continue
            n, c = got[k]["Nival"], got[k]["CachyOS"]; a, b = st.median(n), st.median(c); ratios.append(b / a)
            clear = (max(n) < min(c) or max(c) < min(n)) and abs(b / a - 1) >= .02     # every run of one faster than every run of the other
            who = ("Nival" if a < b else "CachyOS") if clear else "equal"; won[who] += 1
            print("%-42s %9.3f %9.3f   %s" % (name, a, b, "about equal" if who == "equal" else "%s %.0f%% faster" % (who, (max(a, b) / min(a, b) - 1) * 100)))
        print("\nNival wins %d, CachyOS wins %d, equal %d. On average Nival is %+.1f%%." % (won["Nival"], won["CachyOS"], won["equal"], (st.geometric_mean(ratios) - 1) * 100))
        json.dump({"when": time.strftime("%F %T"), "got": got}, open(os.path.dirname(os.path.abspath(__file__)) + "/results/programs-%s.json" % time.strftime("%Y%m%d-%H%M%S"), "w"))
    finally: shutil.rmtree(work)
main()
