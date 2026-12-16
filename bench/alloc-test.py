import os, subprocess, statistics
on = dict(os.environ)          # the session's setting: mimalloc with its low-memory options
off = {k: v for k, v in on.items() if k != "LD_PRELOAD" and not k.startswith("MIMALLOC")}
here = os.path.dirname(os.path.abspath(__file__))
def run(env, cmd):
    r = subprocess.run(["/usr/bin/time", "-f", "%e %M"] + cmd, env=env, capture_output=True, text=True, check=True)
    wall, kb = r.stderr.split()[-2:]
    return float(r.stdout.split()[-1]) if r.stdout.strip() else float(wall), int(kb) / 1024
tests = [("alloc, 1 thread", [here + "/alloc", "1"]), ("alloc, 4 threads", [here + "/alloc", "4"]),
         ("open GTK (app start)", ["python3", "-c", "import gi; gi.require_version('Gtk','3.0'); from gi.repository import Gtk; Gtk.Window()"])]
for name, cmd in tests:
    res = {"musl": [], "mimalloc": []}
    for i in range(7):
        for key, env in (("musl", off), ("mimalloc", on)):
            res[key].append(run(env, cmd))
    for key in res:
        print("%-22s %-9s %.3f s  peak %.0f MB" % (name, key, statistics.median(r[0] for r in res[key]), statistics.median(r[1] for r in res[key])))
