"""Nival against CachyOS on the same PC. Start it with run.sh. Results land in results/, one file per run."""
import glob, json, math, os, platform, random, shutil, statistics as st, subprocess as sp, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__)); ARGS = sys.argv[1:]
QUICK, GPU = "--quick" in ARGS, "--no-gpu" not in ARGS

def read(p, other=""):
    try:
        with open(p) as f: return f.read().strip()
    except (OSError, UnicodeDecodeError): return other

def system():
    r = dict(l.split("=", 1) for l in read("/etc/os-release").splitlines() if "=" in l)
    text = (r.get("ID", "") + r.get("NAME", "")).lower()
    return "CachyOS" if "cachy" in text else "Nival" if "nival" in text or "nival" in platform.release() else r.get("NAME", "?").strip('"')

def meminfo(): return {l.split(":")[0]: int(l.split()[1]) / 1024 for l in read("/proc/meminfo").splitlines()}

def heat():
    for h in glob.glob("/sys/class/hwmon/hwmon*"):
        if read(h + "/name") in ("k10temp", "coretemp", "zenpower"): return int(read(h + "/temp1_input", "0")) / 1000
    return 0

def charger(): return any(read(p + "/online") == "1" for p in glob.glob("/sys/class/power_supply/*") if read(p + "/type") == "Mains")

def first_line(*cmd):
    try: r = sp.run(cmd, capture_output=True, text=True, timeout=10); return (r.stdout or r.stderr).strip().splitlines()[0][:90]
    except (OSError, IndexError, sp.TimeoutExpired): return ""

# name: (text, unit, more is better, group)
TESTS = {
 "cpu1": ("Processor, one thread", "M/s", True, "control"), "cpuall": ("Processor, all threads", "M/s", True, "control"),
 "pipes": ("Programs talking to each other", "k/s", True, "kernel"), "launch": ("Starting programs", "/s", True, "kernel"),
 "faults": ("Handing out memory", "GB/s", True, "kernel"), "calls": ("System calls", "M/s", True, "kernel"),
 "files": ("Small files (in memory)", "k/s", True, "kernel"), "locks": ("Threads sharing a lock", "M/s", True, "kernel"),
 "pystart": ("Python: start 20 times", "s", False, "programs"), "pywork": ("Python: mixed work", "s", False, "programs"),
 "pymem": ("Python: many small objects", "s", False, "programs"), "sqlite": ("SQLite: insert and search", "s", False, "programs"),
 "shell": ("Shell script, 300 programs", "s", False, "programs"), "gzip": ("gzip -9", "s", False, "programs"),
 "xz": ("xz -6, one thread", "s", False, "programs"), "zstd": ("zstd -12, one thread", "s", False, "programs"),
 "sort": ("Sorting text", "s", False, "programs"), "gcc": ("Compiling C", "s", False, "programs"), "x264": ("Video encoding (x264)", "s", False, "programs"),
 "game99": ("Slowest 1% of frames, PC busy", "ms", False, "smooth"), "gamelate": ("Late frames, PC busy", "%", False, "smooth"),
 "gpu": ("3D test, 1080p", "FPS", True, "graphics"), "gpufsr": ("3D test with upscaling", "FPS", True, "graphics"),
 "ram": ("Memory in use after login", "MB", False, "memory")}
GROUPS = {"control": "Processor only (should be a tie)", "kernel": "Kernel", "programs": "Each system's own programs", "smooth": "Smoothness under load", "graphics": "Graphics", "memory": "Memory"}

PY = {
 "pywork": "d={}\nfor i in range(400000): d[i%5003]=d.get(i%5003,0)+i*3%7\ns=' '.join(map(str,d.values()))\nfor _ in range(40): s.split(); s.replace('1','22')\nimport json\nfor _ in range(20): json.loads(json.dumps(d))",
 "pymem": "k=[]\nfor r in range(6):\n k=[{'a':i,'b':[i,str(i)]} for i in range(90000)]\n k.sort(key=lambda x:x['b'][1])",
 "sqlite": "import sqlite3\nc=sqlite3.connect(':memory:')\nc.execute('create table t(a integer primary key,b text,c int)')\nc.executemany('insert into t values(?,?,?)',((i,'name %d'%(i*7919%100003),i%977) for i in range(120000)))\nc.execute('create index i on t(b)')\nfor n in range(3000): c.execute('select sum(c) from t where b=?',('name %d'%n,)).fetchone()\nfor n in range(10): c.execute('select c,count(*),max(b) from t group by c order by 2').fetchall()"}

def run(cmd, **k):
    r = sp.run(cmd, capture_output=True, text=True, timeout=180, **k)
    if r.returncode: raise RuntimeError("%s: %s" % (cmd[0], r.stderr.strip()[-200:]))
    return r.stdout

def measure():
    me = system(); print("Benchmark on %s, %s" % (me, "about 40 seconds" if QUICK else "about 6 minutes. Leave the PC alone until it says finished."))
    m = meminfo(); up = float(read("/proc/uptime", "0").split()[0])
    info = {"system": me, "when": time.strftime("%F %T"), "quick": QUICK, "kernel": platform.release(), "scheduler": read("/sys/kernel/sched_ext/root/ops") or "kernel default",
            "governor": read("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"), "epp": read("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"),
            "mode": read("/sys/firmware/acpi/platform_profile"), "charger": charger(), "pages": read("/sys/kernel/mm/transparent_hugepage/enabled"), "uptime": round(up),
            "desktop": os.environ.get("XDG_CURRENT_DESKTOP", "") + " " + os.environ.get("XDG_SESSION_TYPE", ""), "preload": os.environ.get("LD_PRELOAD", ""),
            "nvidia": first_line("nvidia-smi", "--query-gpu=driver_version", "--format=csv,noheader"),
            "versions": {t: first_line(*c) for t, c in (("python", ["python3", "--version"]), ("gcc", ["gcc", "--version"]), ("xz", ["xz", "--version"]), ("zstd", ["zstd", "--version"]), ("ffmpeg", ["ffmpeg", "-version"]))}}
    warn = []
    if not info["charger"]: warn.append("The charger is not plugged in.")
    if info["mode"] and info["mode"] != "performance": warn.append("The power mode is “%s”. Choose Performance." % info["mode"])
    if up > 900: warn.append("The PC has been on for %d minutes: memory use is only fair right after a restart, so it is not counted." % (up / 60))
    boost = read("/run/nival-boost/state.json")
    try:
        if boost and json.loads(boost).get("preset", "normal") not in ("normal", ""): warn.append("Nival Boost is not on Normal.")
    except ValueError: pass
    busy = os.getloadavg()[0]
    if busy > 2: warn.append("Something else is using the processor (load %.1f). Close other programs." % busy)
    for w in warn: print("  !  " + w)
    info["warnings"] = warn
    if warn and not QUICK and sys.stdin.isatty():
        if input("Go on anyway? [y/N] ").strip().lower() != "y": sys.exit(1)
    got = {k: [] for k in TESTS}
    if up <= 900: got["ram"].append(m["MemTotal"] - m["MemAvailable"])
    base = next(d for d in ("/dev/shm", tempfile.gettempdir()) if os.path.isdir(d) and os.access(d, os.W_OK))
    work = tempfile.mkdtemp(prefix="nival-bench-", dir=base)                    # everything runs from memory: the drives differ
    try:
        for f in ("vs", "vs.c"): shutil.copy(os.path.join(HERE, f), work)
        vs, text = work + "/vs", work + "/text"; os.chmod(vs, 0o755)
        try: run([vs, "nothing"])
        except OSError: vs = os.path.join(HERE, "vs")                            # programs may not start from there
        rnd = random.Random(1); words = ["".join(rnd.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(rnd.randint(2, 9))) for _ in range(6000)]
        with open(text, "w") as f:
            for _ in range(20000 if QUICK else 110000): f.write(" ".join(rnd.choices(words, k=9)) + "\n")
        env = dict(os.environ, LC_ALL="C"); secs = "0.3" if QUICK else "1"
        jobs = {k: (lambda k=k: float(run([vs, k, secs] + ([work] if k == "files" else [])))) for k in ("cpu1", "cpuall", "pipes", "launch", "faults", "calls", "files", "locks")}
        def timed(*cmd):
            def go(): t = time.perf_counter(); run(list(cmd), env=env, cwd=work); return time.perf_counter() - t
            return go
        def starts():
            t = time.perf_counter()
            for _ in range(20): run(["python3", "-c", "pass"])
            return time.perf_counter() - t
        jobs["pystart"] = starts
        for k, code in PY.items(): jobs[k] = timed("python3", "-c", code)
        jobs["shell"] = timed("sh", "-c", "i=0; while [ $i -lt 100 ]; do /bin/true; x=$(/bin/echo $i | /bin/cat); i=$((i+1)); done")
        for k, cmd in {"gzip": "gzip -9 -c text", "xz": "xz -6 -T1 -c text", "zstd": "zstd -12 -T1 -q -c text", "sort": "sort text",
                       "gcc": "gcc -O2 -c vs.c -o vs.o", "x264": "ffmpeg -v error -f lavfi -i testsrc2=s=1280x720:r=30:d=4 -c:v libx264 -preset medium -f null -"}.items():
            if shutil.which(cmd.split()[0]): jobs[k] = timed("sh", "-c", cmd + (" >/dev/null" if k != "gcc" else ""))
        temps = []; rounds = 1 if QUICK else 7
        for r in range(rounds):
            order = list(jobs); random.shuffle(order)                             # a different order each round, so heat hits every test alike
            for n, k in enumerate(order):
                print("\r  round %d of %d: %-34s" % (r + 1, rounds, TESTS[k][0]), end="", flush=True)
                try: got[k].append(jobs[k]())
                except (RuntimeError, OSError, ValueError, sp.TimeoutExpired) as e:
                    if not r: print("\n  skipped %s: %s" % (k, str(e)[:150]))
                    jobs.pop(k)
                temps.append(heat()); time.sleep(0.1 if QUICK else 0.4)
        for r in range(1 if QUICK else 5):
            print("\r  pretend game, PC busy %-34s" % "", end="", flush=True)
            a, b = run([vs, "game", "2" if QUICK else "8"]).split(); got["game99"].append(float(a)); got["gamelate"].append(float(b)); temps.append(heat()); time.sleep(1)
        info["hottest"] = round(max(temps))
        if GPU and not QUICK: graphics(got, info)
    finally: shutil.rmtree(work, ignore_errors=True)
    out = {"info": info, "results": {k: v for k, v in got.items() if v}}
    name = "%s-%s%s.json" % (me.lower(), time.strftime("%Y%m%d-%H%M%S"), "-quick" if QUICK else "")
    for d in (HERE + "/results", os.path.expanduser("~/nival-bench-results")):
        try:
            os.makedirs(d, exist_ok=True)
            with open(d + "/" + name, "w") as f: json.dump(out, f, indent=1); f.flush(); os.fsync(f.fileno())
            break
        except OSError: continue
    else: sys.exit("Could not save the results.")
    print("\r  finished. Saved: %s/%s\n" % (d, name))
    if d != HERE + "/results": print("  Copy that file into the nival-bench/results folder on the Nival stick.\n")
    if QUICK:
        for k, v in out["results"].items(): print("  %-34s %10.3f %s" % (TESTS[k][0], v[0], TESTS[k][1]))

def graphics(got, info):
    """The same OpenGL picture on both. Nival's NVIDIA driver lives in Steam's box, so there it runs in it."""
    apple = os.path.join(HERE, "apple.py"); e = {"__NV_PRIME_RENDER_OFFLOAD": "1", "__GLX_VENDOR_LIBRARY_NAME": "nvidia", "__GL_SYNC_TO_VBLANK": "0", "NIVAL_APPLE_HERE": "1", "MANGOHUD": "0"}
    if info["system"] == "Nival": cmd = ["flatpak", "run", "--command=python3", "--filesystem=%s:ro" % HERE, *["--env=%s=%s" % x for x in e.items()], "com.valvesoftware.Steam", "-I", apple, "--test"]
    else: cmd = ["python3", "-I", apple, "--test"]
    for r in range(4):
        print("\r  3D test %d of 4: leave the window in front %-20s" % (r + 1, ""), end="", flush=True)
        try:
            line = run(cmd, env=dict(os.environ, **e)).strip().splitlines()[-1]; card, rest = line.rsplit(": ", 1); info["card"] = card
            a, b = rest.split(" FPS, "); a, b = float(a), float(b.split()[0])
            if min(a, b) < 1 or b < a * 0.9: got["gpu"].clear(); got["gpufsr"].clear(); print("\n  3D test not counted: the screen was locked, off or covered."); return
            if r: got["gpu"].append(a); got["gpufsr"].append(b)                   # the first run only warms up
        except (RuntimeError, OSError, ValueError, IndexError, sp.TimeoutExpired) as x: print("\n  3D test skipped: %s" % str(x)[:200]); return
        time.sleep(3)

def quart(v): v = sorted(v); return (st.median(v), v[0], v[-1]) if len(v) < 4 else (st.median(v), *(lambda q: (q[0], q[2]))(st.quantiles(v, n=4, method="inclusive")))

def compare(files):
    runs = {}
    for f in files:
        try: d = json.load(open(f))
        except (OSError, ValueError): continue
        if not d["info"]["quick"]: runs.setdefault(d["info"]["system"], []).append(d)
    if "Nival" not in runs or len(runs) < 2:
        print("Results so far: %s. Run it on the other system too, then the comparison appears here." % (", ".join("%s (%d)" % (k, len(v)) for k, v in runs.items()) or "none")); return
    other = "CachyOS" if "CachyOS" in runs else next(k for k in runs if k != "Nival"); pool = {s: {k: [x for d in runs[s] for x in d["results"].get(k, [])] for k in TESTS} for s in ("Nival", other)}
    out = []; say = out.append; score = {}; wins = {"Nival": 0, other: 0, "tie": 0}
    say("%-34s %12s %12s   %s" % ("", "Nival", other, "result"))
    for g, title in GROUPS.items():
        rows = []; ratios = []
        for k, (text, unit, more, group) in TESTS.items():
            if group != g: continue
            a, b = pool["Nival"][k], pool[other][k]
            if not a or not b:
                if a or b: rows.append("  %-32s only measured on %s" % (text, "Nival" if a else other))
                continue
            (ma, la, ha), (mb, lb, hb) = quart(a), quart(b)
            if k == "gamelate": diff = abs(ma - mb); same = diff < 0.5; win = "tie" if same else "Nival" if ma < mb else other; tail = "tie" if same else "%s: %.1f points fewer" % (win, diff)
            else:
                r = ma / mb if more else mb / ma; ratios.append(r)                # above 1: Nival is better
                # a win needs at least 2% and results that do not overlap; anything less is noise
                win = "tie" if abs(r - 1) < 0.02 or not (la > hb or lb > ha) else "Nival" if r > 1 else other
                tail = "tie" if win == "tie" else "%s %.0f%% better" % (win, (max(r, 1 / r) - 1) * 100)
                if g == "memory" and win != "tie": tail = "%s uses %.0f%% less" % (win, (1 - min(ma, mb) / max(ma, mb)) * 100)
            if g != "control": wins[win] += 1
            rows.append("  %-32s %12s %12s   %s" % (text, "%.4g %s" % (ma, unit), "%.4g %s" % (mb, unit), tail))
        if rows: say(""); say(title); [say(x) for x in rows]
        if ratios and min(ratios) > 0: score[g] = math.exp(st.fmean(map(math.log, ratios)))
    say(""); say("Tests won: Nival %d, %s %d, ties %d" % (wins["Nival"], other, wins[other], wins["tie"]))
    for g in ("kernel", "programs", "graphics"):
        if g in score: r = score[g]; say("  %-32s %s" % (GROUPS[g], "about equal" if abs(r - 1) < 0.02 else "%s is %.0f%% faster on average" % ("Nival" if r > 1 else other, (max(r, 1 / r) - 1) * 100)))
    c = score.get("control", 1)
    if abs(c - 1) > 0.03: say("\n  !  The processor-only tests differ by %.0f%%. They run the same program, so power or heat was not equal. Repeat both runs before trusting the rest." % (abs(c - 1) * 100))
    say("")
    for s in ("Nival", other):
        i = runs[s][-1]["info"]; say("%s: %d run(s), kernel %s, scheduler %s, %s/%s, power mode %s, charger %s, NVIDIA %s, hottest %s °C" % (s, len(runs[s]), i["kernel"], i["scheduler"], i["governor"], i["epp"], i["mode"], "in" if i["charger"] else "OUT", i["nvidia"] or "?", i.get("hottest", "?")))
        for w in sorted({w for d in runs[s] for w in d["info"]["warnings"]}): say("   !  " + w)
        say("   " + ", ".join(v for v in i["versions"].values() if v))
    print("\n".join(out))
    try: open(HERE + "/results/comparison.txt", "w").write("\n".join(out) + "\n"); print("\nAlso saved in %s/results/comparison.txt" % HERE)
    except OSError: pass

if "--compare" not in ARGS: measure()
if not QUICK: compare(sorted(glob.glob(HERE + "/results/*.json") + glob.glob(os.path.expanduser("~/nival-bench-results/*.json"))))
