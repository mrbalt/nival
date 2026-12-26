"""Does it help to give the program in front more of the processor? A test only: everything is put back."""
import os, signal, statistics as st, subprocess as sp, sys
here = os.path.dirname(os.path.abspath(__file__)); src = open(here + "/tune.py").read(); os.environ.setdefault("NIVAL_TABLE", "/var/lib/nival-old/speed/front.txt")
T = here + "/trial"; sys.argv[1:] = [T]; exec(src[:src.index("# fastest cores first")])
AUTO = os.environ.get("NIVAL_AUTO", "/proc/sys/kernel/sched_autogroup_enabled"); auto0 = read(AUTO)
for sig in (signal.SIGTERM, signal.SIGHUP): signal.signal(sig, lambda *_: sys.exit(1))
def game(how):
    """how: "" as now; group: its whole session gets priority; nice: only the program; fast: only the fast cores"""
    def pre():
        os.setsid()
        if "group" in how:
            with open("/proc/self/autogroup", "w") as f: f.write("-10")
            if "nice -10" not in read("/proc/self/autogroup"): raise OSError("no group priority")
        if "nice" in how: os.setpriority(os.PRIO_PROCESS, 0, -10)
    r = [[float(x) for x in sp.run([T, "game", "2.5"], capture_output=True, text=True, timeout=60, check=True, preexec_fn=pre).stdout.split()] for _ in range(3)]
    return st.median(x[0] for x in r), st.median(x[1] for x in r), max(x[1] for x in r)
#        scheduler, options, autogroup, help for the game
tries = [("off", "", "1", ""), ("off", "", "1", "group"), ("off", "", "0", ""), ("off", "", "0", "nice"), ("scx_bpfland", "", "1", "nice"), ("scx_lavd", "--performance", "1", "nice")]
say("A test of six setups, about a minute and a half. The screen may stutter.\n\n%-46s %8s %8s %9s %8s %9s" % ("", "1 thread", "talking", "worst ms", "late %", "worst run"))
try:
    service("stop")
    for name, flags, auto, how in tries:
        why = trial(name, flags)
        if why: say("  skipped %s: %s" % (name, why)); continue
        with open(AUTO, "w") as f: f.write(auto)
        one = st.median(vs("cpu1", "0.3")[0] for _ in range(3)); pipe = st.median(vs("pipes", "0.3")[0] for _ in range(3))
        try: g = game(how)
        except (sp.SubprocessError, OSError) as e: say("  %s %s: %s" % (name, how, e)); continue
        say("%-46s %8.0f %8.0f %9.1f %8.1f %9.1f" % ("%s, groups %s, game %s" % (name.replace("scx_", ""), "on" if auto == "1" else "off", {"": "as normal", "group": "group first", "nice": "nice -10"}[how]), one, pipe, *g))
finally:
    end_trial()
    if auto0: open(AUTO, "w").write(auto0)
    service("start"); say("\nEverything is back as it was.")
