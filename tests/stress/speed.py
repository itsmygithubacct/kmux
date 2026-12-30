#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""speed.py REFERENCE CANDIDATE [--only NAME] ...

How long things take with tmux and with kmux, and how much memory the server has after each. Only for a VM. Each
number is the best of some runs, in turns, so that other load on the machine hits both."""
import argparse, fcntl, os, select, shutil, struct, subprocess, sys, tempfile, termios, time

class Server:
    def __init__(self, binary):
        self.binary = binary; self.folder = tempfile.mkdtemp(prefix="speed."); self.clients = []
        self.env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": self.folder, "TMUX_TMPDIR": self.folder, "TERM": "xterm-256color", "SHELL": "/bin/sh", "D": "/tmp/speed", **{k: v for k, v in os.environ.items() if k in ("LD_LIBRARY_PATH", "GMON_OUT_PREFIX")}}
        self.run("new-session", "-d", "-x", "200", "-y", "50", "cat"); self.run("set", "-g", "status-interval", "0"); self.pid = int(self.run("display-message", "-p", "#{pid}"))
    def run(self, *args): return subprocess.run([self.binary, "-f/dev/null", *args], env=self.env, capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=120).stdout
    def memory(self): return int(next(l for l in open(f"/proc/{self.pid}/status") if l.startswith("VmRSS")).split()[1]) / 1024
    def cpu(self): a = open(f"/proc/{self.pid}/stat").read().rsplit(")", 1)[1].split(); return (int(a[11]) + int(a[12])) / os.sysconf("SC_CLK_TCK")
    def attach(self, cols=200, rows=50):
        master, slave = os.openpty(); fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        def own(): os.setsid(); fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        p = subprocess.Popen([self.binary, "-f/dev/null", "attach-session"], env=self.env, stdin=slave, stdout=slave, stderr=slave, preexec_fn=own); os.close(slave); os.set_blocking(master, False)
        self.clients.append((master, p)); self.drain(0.5); return master
    def drain(self, quiet=0.0, until=None):
        """Reads what clients get until nothing came for a while, or until says so. Returns the number of bytes."""
        total, last = 0, time.time()
        while True:
            for fd in select.select([m for m, _ in self.clients], [], [], 0.005 if self.clients else 0)[0]:
                try: got = len(os.read(fd, 1 << 20))
                except OSError: got = 0
                if got: total += got; last = time.time()
            if until: 
                if until(): return total
                if not self.clients: time.sleep(0.002)
            elif time.time() - last >= quiet: return total
    def program(self, text, name="done"):
        """Runs this in a new window and waits for its end, which tells how fast the server reads."""
        mark = f"{self.folder}/{name}"; self.run("new-window", f"{text}; printf '\\033[6n'; stty raw; dd bs=1 count=1 2>/dev/null >{mark}; exec sleep 1000"); return self.drain(until=lambda: os.path.exists(mark) and os.path.getsize(mark))
    def end(self):
        self.run("kill-server")
        for m, p in self.clients: os.close(m); p.wait()
        shutil.rmtree(self.folder, ignore_errors=True)

TESTS = {}
def test(f): TESTS[f.__name__] = f; return f
def timed(s, f):
    """Seconds, seconds of processor time of the server, and memory after it."""
    cpu, begin = s.cpu(), time.time(); f(); return time.time() - begin, s.cpu() - cpu, s.memory()

@test
def text_100mb(s): return timed(s, lambda: s.program("cat $D/text"))
@test
def text_100mb_client(s): s.attach(); return timed(s, lambda: s.program("cat $D/text"))
@test
def colours_20mb(s): return timed(s, lambda: s.program("cat $D/colours"))
@test
def wide_20mb(s): return timed(s, lambda: s.program("cat $D/wide"))
@test
def full_screen_client(s): s.attach(); return timed(s, lambda: s.program("cat $D/frames"))
@test
def windows_200(s): s.attach(); return timed(s, lambda: [s.run("new-window", "-d", "cat") for _ in range(200)])
@test
def windows_200_commands(s): [s.run("new-window", "-d", "cat") for _ in range(200)]; s.attach(); return timed(s, lambda: [s.run("list-windows", "-a") for _ in range(20)] + [s.run("next-window") for _ in range(50)])
@test
def panes_50(s):
    s.run("resize-window", "-x", "400", "-y", "200"); s.attach(400, 200); return timed(s, lambda: [(s.run("split-window", "cat"), s.run("select-layout", "tiled")) for _ in range(49)])
@test
def panes_50_output(s):
    s.run("resize-window", "-x", "400", "-y", "200"); s.attach(400, 200)
    for _ in range(49): s.run("split-window", "while [ ! -e $HOME/go ]; do sleep 0.05; done; head -c 1000000 $D/text; echo x >>$HOME/ended; exec sleep 1000"); s.run("select-layout", "tiled")
    def go(): open(s.folder + "/go", "w").close(); s.drain(until=lambda: os.path.exists(s.folder + "/ended") and os.path.getsize(s.folder + "/ended") >= 98); s.drain(0.1)
    return timed(s, go)
def history(s, lines=100000):
    s.run("set", "-g", "history-limit", str(lines)); s.program("head -n 110000 $D/text")
@test
def history_100000(s): return timed(s, lambda: history(s))
@test
def history_resize(s):
    history(s); s.run("set", "-g", "window-size", "manual"); return timed(s, lambda: [s.run("resize-window", "-x", str(x)) for x in (120, 60, 200, 90, 200)])
@test
def history_capture(s): history(s); return timed(s, lambda: [s.run("capture-pane", "-p", "-S", "-", "-E", "-") for _ in range(3)])
@test
def customize_keys(s):
    s.attach(300, 200); s.run("customize-mode"); s.drain(0.3); return timed(s, lambda: s.run("send-keys", *["j", "k"] * 50))
@test
def customize_resize(s):
    """Each new size makes the whole list again."""
    s.attach(300, 200); s.run("customize-mode"); s.drain(0.3)
    return timed(s, lambda: [s.run("resize-window", "-x", str(100 + i), "-y", "50") for i in range(20)])
@test
def tree_keys(s):
    [s.run("new-window", "-d", "cat") for _ in range(100)]; s.attach(200, 150); s.run("choose-tree", "-w"); s.drain(0.3); return timed(s, lambda: s.run("send-keys", *["j", "k"] * 50))
@test
def typing(s):
    fd = s.attach(); return timed(s, lambda: [(os.write(fd, b"x"), s.drain(0.004)) for _ in range(500)])
@test
def commands_500(s): return timed(s, lambda: [s.run("display-message", "-p", "x") for _ in range(500)])

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); p.add_argument("reference"); p.add_argument("candidate"); p.add_argument("--only", action="append"); p.add_argument("--runs", type=int, default=2)
    p.add_argument("--limit", type=int, default=200, help="seconds; tests after that are left out, and said so"); a = p.parse_args()
    try: guest = open("/sys/class/dmi/id/product_name").read().strip() == "BashOS-Disposable"
    except OSError: guest = False
    if not guest: print("speed: this runs only in a disposable VM", file=sys.stderr); return 2
    os.makedirs("/tmp/speed", exist_ok=True); word = "the quick brown fox jumps over the lazy dog "; line = lambda i: f"{i} {(word * 4)[:40 + i * 7 % 120]}\r\n"
    text = "".join(line(i) for i in range(120000)); full = lambda name, part, size: open(f"/tmp/speed/{name}", "w").write(part * (size // len(part.encode()) + 1))
    full("text", text, 100_000_000); full("colours", "".join(f"\033[{30 + i % 8};1m{word[:i % 40]}\033[0m\033[38;5;{i % 256}m{i}\033[K\r\n" for i in range(5000)), 20_000_000)
    full("wide", "".join("\u6f22\u5b57\u30c6\u30b9\u30c8" * (i % 9) + "e\u0301 \U0001f469\u200d\U0001f467\r\n" for i in range(3000)), 20_000_000)
    full("frames", "".join("\033[H" + "".join(f"\033[{31 + (i + r) % 6}m{(word * 5)[(i + r) % 40:][:190]}\033[K\r\n" for r in range(48)) for i in range(40)), 20_000_000)
    begin = time.time(); print(f"{'':22}{'tmux':>9}{'kmux':>9}{'cpu tmux':>10}{'kmux':>8}{'MB tmux':>9}{'kmux':>8}   times tmux")
    for name in a.only or TESTS:
        if time.time() - begin > a.limit: print(f"{name:22}left out, no time"); continue
        best = []
        for binary in [a.reference, a.candidate] * a.runs:
            s = Server(binary)
            try: best.append(TESTS[name](s))
            finally: s.end()
        t, k = ([min(v) for v in zip(*best[i::2])] for i in (0, 1))
        print(f"{name:22}{t[0]:9.2f}{k[0]:9.2f}{t[1]:10.2f}{k[1]:8.2f}{t[2]:9.0f}{k[2]:8.0f}   {k[0] / t[0]:.2f} time, {k[1] / max(t[1], 0.01):.2f} cpu, {k[2] / t[2]:.2f} memory", flush=True)
    return 0

if __name__ == "__main__": sys.exit(main())
