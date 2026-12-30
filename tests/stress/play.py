# SPDX-License-Identifier: MIT
"""Does the steps of one round with a server of its own, then looks at what is left.

  ["wait", ARGS] ["start", ARGS]   a command client; wait for it for a moment, or not at all
  ["line", N, TEXT]                a line to control client N
  ["source", TEXT]                 source-file of this text
  ["open", N, COLS, ROWS, ARGS]    a client in terminal N; ["control", N, ARGS] a control client
  ["type", N, TEXT] ["size", N, COLS, ROWS] ["read", N, BOOL] ["signal", N, NAME] ["close", N]
  ["killed"]                       all command and control clients end at once
  ["raw", TEXT]                    these bytes straight into the socket
  ["sleep", SECONDS] ["check"]     check: the server answers, and its panes and layouts agree"""
import fcntl, glob, json, os, re, select, shutil, signal, socket, struct, subprocess, tempfile, termios, time
from random import Random
import data

HANG = 30  # seconds of the server's processor time without an answer that count as a hang, or three times as many by the clock

class Fault(Exception): pass

def frames(text):
    """Where it happened: names of functions of ours, without those that only allocate."""
    found = re.findall(r"^ *#\d+ 0x[0-9a-f]+ in (\w+) (?:\S*/)?(src/\S+?:\d+)", text, re.M)
    return [f"{name} {place}" for name, place in found if name not in ("km_alloc", "km_realloc", "km_strdup", "km_strndup", "km_fatal", "km_vprintf", "km_printf", "km_buf_reserve", "km_buf_add", "km_list_insert")]

def faults(text):
    """Short names for what a sanitizer wrote: the same fault has the same name in every round."""
    out = []
    for m in re.finditer(r"runtime error: (.*)", text):
        before = text.rfind("\n", 0, m.start()) + 1; out.append(f"undefined: {re.sub(r'0x[0-9a-f]+|-?[0-9]{3,}', 'N', m[1])[:80]} at {text[before:m.start()].split(': ')[0].split('/')[-1]}")
    m = re.search(r"ERROR: AddressSanitizer: (\S+(?: \S+)?)", text)
    if m: out.append(f"{m[1].split(' on')[0]}: " + " < ".join(f.split()[0] for f in frames(text[m.start():])[:3]))
    for part in re.split(r"\n(?=.*(?:Direct|Indirect) leak of)", text)[1:]:
        if "Direct leak" in part.split("\n")[0]: out.append("leak: " + " < ".join(f.split()[0] for f in frames(part)[:3]))
    # Things that only hold each other: the largest one says most.
    if "LeakSanitizer" in text and not any(n.startswith("leak") for n in out):
        parts = [p for p in re.split(r"\n(?=.*Indirect leak of)", text)[1:] if frames(p)]
        for part in parts:
            if "km_client_new" in part: out.append("leak in a circle: km_client_new"); break
        else: out += ["leak in a circle: " + " < ".join(f.split()[0] for f in frames(p)[:3]) for p in parts[:1]]
    return sorted(set(out))

class Round:
    def __init__(self, binary, seed, leaks=True, hang=HANG):
        self.binary, self.hang, self.count = binary, hang, 0; self.place, self.slowest, self.busy_from = "", (0, 0), 0; self.folder = tempfile.mkdtemp(prefix="stress."); self.token = os.path.basename(self.folder)
        for i, content in enumerate(data.files(Random(f"data {seed}"))): open(f"{self.folder}/{i}", "wb").write(content)
        self.env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": self.folder, "TMUX_TMPDIR": self.folder, "TERM": "xterm-256color", "PS1": "$ ", "SHELL": "/bin/sh", "D": self.folder, "K": self.folder + "/k", "STRESS": self.token,
                    **{k: v for k, v in os.environ.items() if k.startswith("GCOV_")}}  # a build that counts which lines ran
        checks = f"log_path={self.folder}/check:handle_abort=1:hard_rss_limit_mb=1200:quarantine_size_mb=32:allocator_release_to_os_interval_ms=500:detect_leaks="
        self.env["UBSAN_OPTIONS"] = f"log_path={self.folder}/check:print_stacktrace=1"; self.env["ASAN_OPTIONS"] = checks + "0"; self.leaks = dict(self.env, ASAN_OPTIONS=checks + str(int(leaks)))
        # For programs in panes. They have the environment of the server, which looks for leaks.
        with open(self.folder + "/k", "w") as f: f.write(f"#!/bin/sh\nASAN_OPTIONS='{self.env['ASAN_OPTIONS']}' exec {binary} \"$@\"\n")
        os.chmod(self.folder + "/k", 0o755)
        self.terminals, self.controls, self.started, self.server = {}, {}, [], None

    def spawn(self, args, env=None, **how):
        # A client with checks takes long to start, so most are the plain build, if there is one beside it.
        self.count += 1; plain = self.binary + "-plain"; binary = plain if self.count % 8 != 1 and os.path.exists(plain) else self.binary
        return subprocess.Popen([binary, "-f/dev/null", *[a.replace("\0", "") for a in args]], env=env or self.env, cwd=self.folder, **how)

    def cpu(self):
        try: return sum(map(int, open(f"/proc/{self.server}/stat").read().rsplit(")", 1)[1].split()[11:13])) / os.sysconf("SC_CLK_TCK")
        except (OSError, AttributeError): return 0

    def patience(self):
        """Tells whether to wait longer. A busy machine and a slow build are no hang, so it counts what the server used."""
        cpu, begin = self.cpu(), time.time()
        return lambda: self.cpu() - cpu < self.hang and time.time() - begin < 3 * self.hang

    def ask(self, *args):
        """The status and output of a command that must come to an end."""
        p = self.spawn(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT); os.set_blocking(p.stdout.fileno(), False); waits, out, cpu = self.patience(), b"", self.cpu()
        while waits():
            self.pump(0.01, p.stdout); new = p.stdout.read()
            if new: out += new
            elif new == b"":
                p.wait(); p.stdout.close(); self.slowest = max(self.slowest, (self.cpu() - cpu, self.busy_from))
                return p.returncode, out.decode(errors="replace")
        p.kill(); p.wait(); p.stdout.close(); self.slowest = max(self.slowest, (self.cpu() - cpu, self.busy_from))
        return "TIMEOUT", out.decode(errors="replace")

    def begin(self):
        p = self.spawn(["new-session", "-d", "-s", "first", "cat"], self.leaks, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); self.first = p.pid; p.wait(HANG)
        status, out = self.ask("display-message", "-p", "#{pid}")
        if status or not out.strip().isdigit(): raise Fault(f"no server: {status} {out[:200]}")
        self.server = int(out)

    def alive(self):
        try: return open(f"/proc/{self.server}/stat").read().rsplit(")", 1)[1].split()[0] != "Z"
        except OSError: return False

    def pump(self, seconds, *more):
        """Time passes: reads from every terminal that somebody looks at."""
        end = time.time() + seconds
        while True:
            fds = [t["fd"] for t in self.terminals.values() if t["read"]] + [c.stdout.fileno() for c in self.controls.values()]
            ready = select.select(fds + [m for m in more], [], [], max(0, end - time.time()))[0]
            for fd in ready:
                if fd in more: continue
                try: got = os.read(fd, 65536)
                except BlockingIOError: continue
                except OSError: got = b""
                if got: continue
                for n, t in list(self.terminals.items()):
                    if t["fd"] == fd: self.close(n)
                for n, c in list(self.controls.items()):
                    if c.stdout.fileno() == fd: self.end_control(n)
            if time.time() >= end or any(m in ready for m in more): return

    def open(self, n, cols, rows, args):
        self.close(n); master, slave = os.openpty(); fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        def own(): os.setsid(); fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        p = self.spawn(args, stdin=slave, stdout=slave, stderr=slave, preexec_fn=own); os.close(slave); os.set_blocking(master, False)
        self.terminals[n] = {"fd": master, "process": p, "read": True}; self.pump(0.1)

    def close(self, n):
        t = self.terminals.pop(n, None)
        if t: os.close(t["fd"]); self.started.append(t["process"])

    def end_control(self, n):
        c = self.controls.pop(n, None)
        if c: c.stdout.close(); self.started.append(c); self.quiet(c.stdin.close)

    @staticmethod
    def quiet(f, *args):
        try: return f(*args)
        except (OSError, ValueError): return None

    def raw(self, text):
        for path in glob.glob(self.folder + "/kmux-*/default"):
            for kind in (socket.SOCK_SEQPACKET, socket.SOCK_STREAM):
                s = socket.socket(socket.AF_UNIX, kind); s.settimeout(1)
                try: s.connect(path); s.send(text.encode("latin1")); s.send(struct.pack("<IIiIHBB", 0x4b4d5558, len(text) % 30, 1, 0xffffffff, 3, len(text) % 2, 0) + b"abc")
                except OSError: pass
                s.close()

    def step(self, step):
        kind, *a = step
        if kind in ("wait", "start"):
            p = self.spawn(a[0], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); self.started.append(p); end = time.time() + (0.5 if kind == "wait" else 0)
            while p.poll() is None and time.time() < end: self.pump(0.005)
            running = [q for q in self.started if q.poll() is None]
            # Commands that wait for something for ever: end the oldest, each time in another way.
            if len(running) > 15: self.quiet(running[0].send_signal, (signal.SIGKILL, signal.SIGTERM, signal.SIGINT)[len(a[0]) % 3])
        elif kind == "line":
            c = self.controls.get(a[0])
            if c: self.quiet(lambda: (c.stdin.write(a[1].encode("utf-8", "surrogatepass") + b"\n"), c.stdin.flush())); self.pump(0.01)
            else: self.step(["source", a[1]])
        elif kind == "source":
            open(self.folder + "/conf", "wb").write(a[0].encode("utf-8", "surrogatepass")); self.step(["wait", ["source-file", self.folder + "/conf"]])
        elif kind == "open": self.open(*a)
        elif kind == "control":
            self.end_control(a[0]); p = self.spawn(["-C", *a[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            os.set_blocking(p.stdin.fileno(), False); os.set_blocking(p.stdout.fileno(), False); self.controls[a[0]] = p; self.pump(0.1)
        elif kind == "killed": [self.quiet(p.kill) for p in [*self.started, *self.controls.values()]]; self.pump(0.05)
        elif kind == "raw": self.raw(a[0])
        elif kind == "sleep": self.pump(a[0])
        elif kind == "check": self.check()
        elif a[0] in self.terminals:
            t = self.terminals[a[0]]
            if kind == "type": self.quiet(os.write, t["fd"], a[1].encode("utf-8", "surrogatepass"))
            elif kind == "size": self.quiet(fcntl.ioctl, t["fd"], termios.TIOCSWINSZ, struct.pack("HHHH", a[2], a[1], 0, 0))
            elif kind == "read": t["read"] = a[1]
            elif kind == "signal": self.quiet(t["process"].send_signal, getattr(signal, "SIG" + a[1]))
            elif kind == "close": self.close(a[0])
            self.pump(0.01)

    def stop(self):
        """Ends a server that does not answer, so that its report says where it was. The report can lack a stack; with the
        place of the program in memory addr2line finds the function."""
        for line in open(f"/proc/{self.server}/maps"):
            if " r-xp " in line and "kmux" in line: self.place = f"program: {line.strip()}, {self.cpu():.0f} s of processor time\n"; break
        os.kill(self.server, signal.SIGABRT); time.sleep(3)

    def check(self):
        if not self.alive(): raise Fault("the server has gone")
        before = self.cpu(); status, out = self.ask("list-panes", "-a", "-F", "#{window_id} #{window_width} #{window_height} #{pane_id} #{pane_active} #{pane_left} #{pane_top} #{pane_width} #{pane_height} #{pane_floating_flag} #{window_zoomed_flag} #{window_panes}")
        if status == "TIMEOUT":
            busy = self.cpu() - before > self.hang / 2
            if self.alive(): self.stop(); raise Fault("hang" if busy else "blocked: no answer, and it does nothing")
        # No sessions are left. A command-error hook that fails as well says it again.
        if status == 1 and set(out.strip().splitlines()) <= {"no current target", "no server running"}: return
        if status: raise Fault("the server has gone" if not self.alive() else f"list-panes failed: {status} {out[:200]}")
        windows = {}
        for line in out.splitlines():
            p = line.split(" ")
            if len(p) == 12: windows.setdefault(p[0], {})[p[3]] = p
        for window, panes in windows.items():
            some = next(iter(panes.values())); cols, rows = int(some[1]), int(some[2])
            if sum(p[4] == "1" for p in panes.values()) != 1: raise Fault("wrong state: not one active pane")
            if int(some[11]) != len(panes): raise Fault("wrong state: window_panes")
            if some[10] == "1": continue
            places = [tuple(map(int, p[5:9])) for p in panes.values() if p[9] != "1"]
            for i, (x, y, w, h) in enumerate(places):
                if w < 1 or h < 1: raise Fault("wrong state: pane without size")
                # A window can be too small for its panes, as in tmux: then they stick out.
                if any(x < x2 + w2 and x2 < x + w and y < y2 + h2 and y2 < y + h for x2, y2, w2, h2 in places[:i]): raise Fault("wrong state: panes overlap")

    def reports(self):
        out = {}
        for path in glob.glob(self.folder + "/check.*"):
            pid = int(path.rsplit(".", 1)[1]); text = open(path, errors="replace").read() + (self.place if pid == self.server else "")
            # Only the server must free everything. The first client is also started with that check.
            for name in faults(text) or ["other: " + text.strip()[:100]]:
                if not (pid != self.server and name.startswith("leak")): out[("" if pid == self.server else "client: ") + name] = text
        return out

    def wrote(self): return any(not p.endswith(f".{self.first}") for p in glob.glob(self.folder + "/check.*"))

    def strays(self):
        ours = {p.pid for p in self.started} | {os.getpid()}; found = []
        for path in glob.glob("/proc/[0-9]*"):
            pid = int(path[6:])
            try:
                if pid not in ours and f"STRESS={self.token}\0".encode() in open(path + "/environ", "rb").read():
                    found.append((pid, open(path + "/cmdline", "rb").read().replace(b"\0", b" ").decode(errors="replace")[:80] or open(path + "/comm").read()))
            except OSError: pass
        return found

    def finish(self):
        """kill-server, while the clients are in whatever state they are in."""
        status, out = self.ask("kill-server")
        waits = self.patience()
        while self.alive() and waits(): self.pump(0.02)
        if self.alive(): self.stop(); raise Fault("does not end after kill-server")
        for path in glob.glob(self.folder + "/kmux-*/default"):
            for kind in (socket.SOCK_SEQPACKET, socket.SOCK_STREAM):
                s = socket.socket(socket.AF_UNIX, kind)
                if s.connect_ex(path) == 0: raise Fault("something still listens on the socket")
                s.close()
        for n in list(self.terminals): self.close(n)
        for n in list(self.controls): self.end_control(n)
        for p in self.started: self.quiet(p.kill); p.wait()
        end = time.time() + 5
        while self.strays() and time.time() < end: time.sleep(0.1)
        left = self.strays()
        if left: raise Fault("process left: " + " | ".join(sorted({re.sub(r"\d+|stress\.\w+", "N", c) for _, c in left}))[:200])

    def clean(self):
        for n in list(self.terminals): self.close(n)
        for n in list(self.controls): self.end_control(n)
        for p in self.started: self.quiet(p.kill); p.wait()
        for pid, _ in self.strays(): self.quiet(os.kill, pid, signal.SIGKILL)
        shutil.rmtree(self.folder, ignore_errors=True)

def play(binary, seed, steps, leaks=True, hang=HANG):
    """Returns ({name of a fault: text}, steps done)."""
    signal.signal(signal.SIGHUP, lambda *_: None)  # detach-client -P sends it to the parent of the client
    r = Round(binary, seed, leaks, hang); done = 0; found = {}
    try:
        r.begin()
        cpu, begin = r.cpu(), time.time()
        for done, step in enumerate(steps, 1):
            r.step(step)
            # Work can go on long after its step, so remember the last time the server had nothing to do. A single step is
            # too short to measure that.
            if time.time() - begin > 0.1:
                if r.cpu() - cpu < 0.2 * (time.time() - begin): r.busy_from = done
                cpu, begin = r.cpu(), time.time()
            if r.wrote(): time.sleep(0.5); break
            if not r.alive(): raise Fault("the server has gone")
        else: r.check(); r.finish()
    except Fault as e: found[str(e)] = ""
    finally:
        seconds, at = r.slowest
        if seconds > 5: print(f"seed {seed}: an answer took {seconds:.1f} s of processor time; busy after step {at}, then came: {' '.join(json.dumps(s)[:60] for s in steps[at:at + 12])}", flush=True)
        reports = r.reports()
        if any(not n.startswith("client") for n in reports): found = {n: t for n, t in found.items() if "gone" not in n and "listens" not in n} if not any(n.startswith(("hang", "blocked")) for n in found) and "does not end after kill-server" not in found else found
        if any(n.startswith(("hang", "blocked")) or "kill-server" in n for n in found): found = {n: "\n".join(reports.values()) for n in found}  # we ended it: where it was is another place each time
        else: found = {**found, **reports}
        r.clean()
    return found, done
