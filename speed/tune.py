"""Tries CPU schedulers on this PC and keeps the best one. Run by install.sh, as root."""
import glob, math, os, signal, statistics as st, subprocess as sp, sys, time
VS, CONF = sys.argv[1], os.environ.get("NIVAL_CONF", "/etc/conf.d/nival-scx")
def read(p):
    try: return open(p).read().strip()
    except OSError: return ""
def number(p):
    try: return int(read(p))
    except ValueError: return 0
def put(name, flags):
    with open(CONF + ".new", "w") as f: f.write('SCHEDULER=%s\nSCX_FLAGS="%s"\n' % (name, flags))
    os.replace(CONF + ".new", CONF)
def service(what): sp.run(["rc-service", "nival-scx", what], stdout=sp.DEVNULL, stderr=sp.DEVNULL)
OPS, BIN = os.environ.get("NIVAL_OPS", "/sys/kernel/sched_ext/root/ops"), os.environ.get("NIVAL_BIN", "/usr/bin/")
SAVE = os.environ.get("NIVAL_TABLE", "/var/lib/nival-old/speed/table.txt"); child = None; lines = []
def say(t):
    print(t, flush=True); lines.append(t)
    try:
        with open(SAVE, "w") as f: f.write("\n".join(lines) + "\n")
        os.chmod(SAVE, 0o644)
    except OSError: pass
def until(test, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if test(): return True
        time.sleep(0.1)
    return test()
def end_trial():
    global child
    if child:
        child.send_signal(signal.SIGINT)
        try: child.wait(5)
        except sp.TimeoutExpired: child.kill(); child.wait()
        child = None
    return until(lambda: not read(OPS), 6)
def trial(name, flags):
    """Run one directly, without touching the settings. Returns "" or why it does not work."""
    global child
    if not end_trial(): return "the one before did not stop"
    if name == "off": return ""
    with open(SAVE + ".log", "w") as log: child = sp.Popen([BIN + name, *flags.split()], stdout=log, stderr=sp.STDOUT, stdin=sp.DEVNULL)
    if until(lambda: name.replace("scx_", "") in read(OPS) or child.poll() is not None, 10) and child.poll() is None: time.sleep(1.5); return ""
    end_trial(); return " / ".join(read(SAVE + ".log").splitlines()[-3:])[-220:] or "it did not start in 10 seconds"
def keep(name, flags):
    end_trial(); put(name, flags)
    if name == "off": return True
    service("start"); return until(lambda: name.replace("scx_", "") in read(OPS), 10)
def vs(*a): return [float(x) for x in sp.run([VS, *a], capture_output=True, text=True, timeout=60, check=True).stdout.split()]

# fastest cores first: the maker's own ranking, else capacity, else top speed
cpus = sorted(int(p.rsplit("cpu", 1)[1]) for p in glob.glob("/sys/devices/system/cpu/cpu[0-9]*"))
rank = {c: next((n for n in (number("/sys/devices/system/cpu/cpu%d/%s" % (c, f)) for f in ("cpufreq/amd_pstate_prefcore_ranking", "cpu_capacity", "cpufreq/cpuinfo_max_freq")) if n), 0) for c in cpus}
order = ",".join(str(c) for c in sorted(cpus, key=lambda c: (-rank[c], c)))
tries = [("off", ""), ("scx_lavd", ""), ("scx_lavd", "--performance"), ("scx_bpfland", "")]
if len(set(rank.values())) > 1: tries.insert(3, ("scx_lavd", "--balanced --cpu-pref-order " + order))
tries = [t for t in tries if t[0] == "off" or os.access(BIN + t[0], os.X_OK)]
for sig in (signal.SIGTERM, signal.SIGHUP): signal.signal(sig, lambda *_: sys.exit(1))      # closing the terminal also puts things back
before = read(CONF) + "\n"; got = {t: [] for t in tries}; done = False
say("Cores, fastest first: %s\nTrying %d schedulers twice, about a minute and a half. The screen may stutter." % (order, len(tries)))
try:
    service("stop")
    for r in range(2):
        for t in (tries if r == 0 else tries[::-1]):
            if t not in got: continue
            why = trial(*t)
            if why: say("  skipped %s %s: %s" % (*t, why)); del got[t]; continue
            one = st.median(vs("cpu1", "0.3")[0] for _ in range(3)); pipe = vs("pipes", "0.5")[0]; launch = vs("launch", "0.5")[0]; everyone = vs("cpuall", "0.5")[0]
            p99, late = vs("game", "3"); got[t].append((one, everyone, pipe, launch, p99, late))
            if child and child.poll() is not None: say("  %s %s stopped by itself, skipped" % t); del got[t]
            time.sleep(1)
    rows = {t: [st.mean(c) for c in zip(*v)] for t, v in got.items() if len(v) == 2}
    if len(rows) < 2: raise RuntimeError("fewer than two could be measured, so there is nothing to compare")
    smoothest = min(v[5] for v in rows.values())
    # speed counts, but a scheduler that makes games late is out: at most 5 points behind the smoothest
    score = {t: math.exp(st.fmean(map(math.log, (v[0], v[0], v[1], v[2], v[3])))) / max(v[4], 1) ** 0.15 for t, v in rows.items() if v[5] <= smoothest + 5}
    best = max(score, key=score.get)
    say("\n%-34s %9s %9s %9s %9s %10s %7s" % ("", "1 thread", "all", "talking", "starting", "worst ms", "late %"))
    for t, v in rows.items(): say("%s %-32s %9.0f %9.0f %9.0f %9.0f %10.1f %7.1f%s" % ("→" if t == best else " ", (" ".join(t)).replace("--cpu-pref-order", "--order")[:32], *v, "" if t in score else "  not smooth enough"))
    if not keep(*best): raise RuntimeError("the chosen one did not start again")
    done = True; say("\nKept: %s %s" % best)
except (RuntimeError, OSError, ValueError, sp.SubprocessError) as e: say("Stopped: %s" % e)
finally:
    if not done:
        end_trial()
        with open(CONF, "w") as f: f.write(before)
        service("stop"); service("start"); say("The scheduler from before is back.")
sys.exit(0 if done else 1)
