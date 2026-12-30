#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""Does random but repeatable things to a server built with sanitizers and says what went wrong.

Only for a VM: it starts random programs and kills processes. Exit status: 0 nothing found, 1 faults, 2 it could not run."""
import argparse, functools, hashlib, json, os, re, subprocess, sys, tempfile, time
from concurrent.futures import ProcessPoolExecutor
from random import Random
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
from make import Maker
from play import play
from reduce import reduce

def describe(binary):
    """What the program itself says about its commands and options."""
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        run = lambda *a: subprocess.run([binary, "-f/dev/null", *a], env={"PATH": "/usr/bin:/bin", "TMUX_TMPDIR": folder, "HOME": folder, "LC_CTYPE": "C.UTF-8", "ASAN_OPTIONS": "detect_leaks=0", "GCOV_PREFIX": folder},
                                        capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL).stdout.splitlines()
        run("new-session", "-d", "cat"); variables = [l.split("=")[0] for l in run("display-message", "-a", "-p")]; usage = run("list-commands", "-F", "#{command_list_name} #{command_list_usage}"); names = lambda *a: [l.split()[0] for l in run(*a) if l.strip()]
        hooks = [n.split("[")[0] for n in names("show-hooks", "-g") + names("show-hooks", "-gw") + names("show-hooks", "-gp")]
        options = [(f, n) for f in ("-s", "-g", "-gw", "-p", "-w") for n in names("show-options", "-g" + f[1:].replace("g", "").replace("p", "w"))]
        run("kill-server")
    return usage, options, sorted(set(hooks)), variables

def one_round(binary, about, count, end, seed):
    if time.time() > end: return seed, [], {}, 0
    steps = list(Maker(Random(f"steps {seed}"), *about).steps(count)); begin = time.time(); found, done = play(binary, seed, steps)
    return seed, steps[:done], found, time.time() - begin

def shows(binary, seed, name, steps): return name in play(binary, seed, steps, leaks="leak" in name, hang=12)[0]

class Both:
    """Prints, and keeps it for the machine outside: the launcher shows only the end of a long output."""
    def __init__(self, path): self.file, self.out = open(path, "w"), sys.stdout
    def write(self, text): self.file.write(text); self.out.write(text)
    def flush(self): self.file.flush(); self.out.flush()

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("binary"); p.add_argument("--seed", type=int, default=0, help="of the first round; 0 takes the time"); p.add_argument("--rounds", type=int, default=8)
    p.add_argument("--steps", type=int, default=400); p.add_argument("--jobs", type=int, default=6, help="rounds at once"); p.add_argument("--reduce", type=int, default=25, metavar="SECONDS", help="to make all faults smaller; 0: do not")
    p.add_argument("--case", action="append", default=[], metavar="FILE", help="do the steps in this file instead, as often as --rounds says"); p.add_argument("--cases", action="store_true", help="do all steps in cases.json, once each, instead"); p.add_argument("--limit", type=int, default=55, metavar="SECONDS", help="no new round after this time"); p.add_argument("--out", default="/out")
    a = p.parse_args(); seed = a.seed or int(time.time()) % 1000000 * 100; faults = {}; here = os.path.dirname(os.path.realpath(__file__))
    try: guest = open("/sys/class/dmi/id/product_name").read().strip() == "BashOS-Disposable"
    except OSError: guest = False
    if not guest: print("stress: this runs only in a disposable VM", file=sys.stderr); return 2
    sys.stdout = Both(a.out + "/summary.txt")
    with ProcessPoolExecutor(a.jobs) as pool:
        if a.cases or a.case:
            cases = json.load(open(here + "/cases.json")) if a.cases else {f: json.load(open(f)) for f in a.case for _ in [0]}
            jobs = [(name, c, pool.submit(play, a.binary, c.get("seed", 1), c["steps"])) for name, c in cases.items() for _ in range(1 if a.cases else a.rounds)]; results = []
            for name, c, job in jobs: found, done = job.result(); results.append((c.get("seed", 1), c["steps"], found, 0)); print(f"{'FAIL' if found else 'ok'} {name}", flush=True)
        else:
            about = describe(a.binary)
            if len(about[0]) < 50 or len(about[1]) < 100: print("stress: cannot read the list of commands", file=sys.stderr); return 2
            print(f"seeds {seed} to {seed + a.rounds - 1}, {a.steps} steps each", flush=True); results = pool.map(functools.partial(one_round, a.binary, about, a.steps, time.time() + a.limit), range(seed, seed + a.rounds))
        for number, steps, found, seconds in results:
            if not (a.cases or a.case): print(f"seed {number}: {len(steps)} steps, {seconds:.0f} s, {', '.join(found) or 'nothing found'}", flush=True)
            for name, text in found.items():
                old = faults.get(name)
                if not old or len(steps) < len(old[1]): faults[name] = (number, steps, text or (old[2] if old else ""), (old[3] if old else 0) + 1)
                else: faults[name] = (*old[:3], old[3] + 1)
        end = time.time() + a.reduce
        for name, (number, steps, text, times) in sorted(faults.items(), key=lambda f: len(f[1][1])):
            label = hashlib.sha1(name.encode()).hexdigest()[:8]; before = len(steps); test = functools.partial(shows, a.binary, number, name)
            again = "?"
            if time.time() < end and not a.cases:
                again = sum(pool.map(test, [steps] * 3))
                if again: steps = reduce(steps, test, pool, end - time.time())
            json.dump({"name": name, "seed": number, "steps": steps}, open(f"{a.out}/{label}.json", "w"), indent=0); open(f"{a.out}/{label}.txt", "w").write(text)
            print(f"\n=== {name}\n    {times} times, seed {number}, again in {again} of 3, {before} steps made {len(steps)}, {label}.json"); lines = text.splitlines()
            # The full report and all steps are in the files.
            print("\n".join(l[:120] for l in lines if re.search(r"^ *#\d.* src/|ERROR|runtime|READ|WRITE|leak of|^freed|allocated by", l))[:1300]); print("\n".join("    " + json.dumps(s)[:240] for s in steps[-8:]), flush=True)
    print(f"\n{len(faults)} different faults"); return 1 if faults else 0

if __name__ == "__main__": sys.exit(main())
