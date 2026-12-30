#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How much work a server does for the same steps: CPU time, bytes to the terminals, wakeups and memory.

    speed.py [--rounds N] [--only NAME,NAME] [--json FILE] PROGRAM...

Runs in a VM only. Each program goes through all steps in rounds, one program after the other, and the
smallest time counts, as everything else that runs can only add to it. The long steps run once, for all
programs at the same time, so that they meet the same conditions. Clients are pseudo terminals that
this script reads as fast as it can. What a pane shows is written to its terminal by this script, so no
other program takes part."""
import argparse, concurrent.futures, fcntl, json, os, pty, select, shutil, struct, subprocess, sys, tempfile, termios, time

COLS, ROWS = 200, 50

class Client:
    def __init__(self, server, *args, cols=COLS, rows=ROWS):
        self.bytes = 0; self.tail = b""
        self.pid, self.fd = pty.fork()
        if not self.pid:
            time.sleep(0.02)  # until the size is set
            os.execve(server.program, [*server.command, *args], server.env)
        self.size(cols, rows); os.set_blocking(self.fd, False)
    def size(self, cols, rows): fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("4H", rows, cols, 0, 0))
    def read(self):
        """Everything there is now. False if there was nothing."""
        any_ = False
        while True:
            try: data = os.read(self.fd, 1 << 18)
            except (BlockingIOError, OSError): return any_
            if not data: return any_
            self.bytes += len(data); self.tail = (self.tail + data)[-4096:]; any_ = True
    def close(self):
        try: os.close(self.fd)
        except OSError: pass
        os.waitpid(self.pid, 0)

class Server:
    def __init__(self, program, extra=()):
        self.program = program; self.folder = tempfile.mkdtemp(prefix="speed.", dir="/tmp"); self.clients = []
        self.env = dict(os.environ, TMUX_TMPDIR=self.folder, TERM="xterm-256color", LC_CTYPE="C.UTF-8", SHELL="/bin/sh", HOME=self.folder)
        self.env.pop("TMUX", None); self.command = [program, "-f/dev/null"]
        self.run("new-session", "-d", "-x", str(COLS), "-y", str(ROWS), "exec sleep 100000", ";", "set", "-g", "automatic-rename", "off",
                 ";", "set", "-g", "status-right", "", ";", "set", "-g", "history-limit", "2000", *extra)
        self.pid = int(self.run("display-message", "-p", "#{pid}"))
    def run(self, *args): return subprocess.run([*self.command, *args], env=self.env, capture_output=True, text=True, timeout=60).stdout.strip()
    def attach(self, n=1, **size):
        new = [Client(self, "attach-session", **size) for _ in range(n)]; self.clients += new; self.quiet(); return new
    def panes(self): return [os.open(t, os.O_WRONLY | os.O_NOCTTY) for t in self.run("list-panes", "-F", "#{pane_tty}").split()]
    def cpu(self):
        with open(f"/proc/{self.pid}/schedstat") as f: return int(f.read().split()[0]) / 1e6
    def wakeups(self): return sum(int(l.split()[1]) for l in open(f"/proc/{self.pid}/status") if "ctxt_switches" in l)
    def memory(self): return next(int(l.split()[1]) / 1024 for l in open(f"/proc/{self.pid}/status") if l.startswith("VmRSS"))
    def wait(self, timeout):
        fds = {c.fd: c for c in self.clients}; ready = select.select(fds, [], [], timeout)[0]
        for fd in ready: fds[fd].read()
        return bool(ready)
    def quiet(self, still=0.15, limit=30):
        """Until the server has done nothing for a while."""
        end = time.time() + limit; since = time.time(); before = self.cpu()
        while time.time() < end and time.time() - since < still:
            wrote = self.wait(0.02); now = self.cpu()
            if wrote or now - before > 0.2: since = time.time()
            before = now
    def sent(self): return sum(c.bytes for c in self.clients)
    def close(self):
        self.run("kill-server")
        for c in self.clients: c.read(); c.close()
        shutil.rmtree(self.folder, ignore_errors=True)

def write(fd, data, server=None):
    data = memoryview(data)
    while data:
        if server: server.wait(0)
        data = data[os.write(fd, data[:65536]):]

def measured(server, step, unit=1):
    """CPU ms and bytes for one of the units that step does."""
    server.quiet(); cpu, sent = server.cpu(), server.sent(); start = time.time()
    step(); took = time.time() - start; server.quiet()
    return {"cpu": (server.cpu() - cpu) / unit, "bytes": (server.sent() - sent) / unit, "seconds": took, "memory": server.memory()}

def fill(fd, rows, cols):
    line = "".join("\033[3%dm%s " % (i % 8, "word%d" % i) for i in range(cols // 6 - 1))
    write(fd, ("\033[H" + "\r\n".join(line[y % 7:] + "\033[m" for y in range(rows))).encode())

def updates(server, fd, texts):
    """One after the other: the next one comes when the terminal has got the one before."""
    def step():
        for t in texts:
            write(fd, t.encode()); server.wait(0.1)
            while server.wait(0.0005): pass
    return measured(server, step, len(texts))

# The steps. Each one starts a server of its own.

def one_character(program):
    s = Server(program); s.attach(); fd = s.panes()[0]; fill(fd, ROWS - 1, COLS); write(fd, b"\033[20;1H")
    r = updates(s, fd, [chr(97 + i % 26) for i in range(400)]); s.close(); return r
def one_line(program):
    s = Server(program); s.attach(); fd = s.panes()[0]; fill(fd, ROWS - 1, COLS); write(fd, b"\033[49;1H")
    r = updates(s, fd, [f"line {i} of what a program writes\r\n" for i in range(400)]); s.close(); return r
def four_panes(program):
    s = Server(program); s.run("split-window", "-h", "exec sleep 100000", ";", "split-window", "-v", "exec sleep 100000", ";",
                               "split-window", "-v", "-t", "0", "exec sleep 100000")
    s.attach(); fds = s.panes()
    for fd in fds: fill(fd, 20, 90)
    return s, fds
def clock(program):
    s, fds = four_panes(program); r = updates(s, fds[0], ["\0337\033[5;10H%02d:%02d:%02d\0338" % (i // 3600, i // 60 % 60, i % 60) for i in range(400)]); s.close(); return r
def line_in_pane(program):
    s, fds = four_panes(program); write(fds[0], b"\033[99;1H")
    r = updates(s, fds[0], [f"line {i} of what a program writes\r\n" for i in range(400)]); s.close(); return r
def status(program):
    """The title of the pane is in the status line."""
    s = Server(program, (";", "set", "-g", "status-right", "#{pane_title} %H:%M")); s.attach(); fd = s.panes()[0]; fill(fd, ROWS - 1, COLS)
    r = updates(s, fd, [f"\033]2;title {i}\033\\" for i in range(300)]); s.close(); return r
def text(clients):
    def step(program, megabytes=100):
        s = Server(program); s.attach(clients) if clients else None; fd = s.panes()[0]
        part = "".join(f"{i} the quick brown fox jumps over the lazy dog {i * 7919 % 100003}\r\n" for i in range(16000)).encode()
        count = megabytes * 1000000 // len(part) + 1
        def work():
            for _ in range(count): write(fd, part, s)
            termios.tcdrain(fd)
        r = measured(s, work); s.close(); return r
    return step
def attach(program):
    s, _ = four_panes(program)
    first = s.clients[0]; s.run("detach-client", "-a"); n = 15; sent = [0]
    def step():
        for _ in range(n):
            c = Client(s, "attach-session"); end = time.time() + 2
            while time.time() < end and select.select([c.fd], [], [], 0.06 if c.bytes > 3000 else 1)[0]: c.read()
            s.run("detach-client", "-t", s.run("list-clients", "-F", "#{client_created} #{client_tty}").splitlines()[-1].split()[-1])
            c.read(); sent[0] += c.bytes; c.close()
    r = measured(s, step, n); r["bytes"] = sent[0] / n; s.close(); return r
def resize(program):
    """The history has lines that wrap at some of these sizes."""
    s = Server(program, (";", "set", "-g", "history-limit", "100000", ";", "new-window", "exec sleep 100000", ";", "kill-window", "-t", "0"))
    client = s.attach()[0]; fd = s.panes()[0]
    write(fd, "".join(f"{i} " + "some words " * (i % 23) + "\r\n" for i in range(110000)).encode(), s); s.quiet()
    sizes = [150, 100, 180, 90, 200, 120]
    def step():
        for x in sizes: client.size(x, ROWS); s.quiet(0.08)
    r = measured(s, step, len(sizes)); s.close(); return r
def idle(program):
    s = Server(program); s.attach()
    s.run(*[x for w in range(9) for x in ("new-window", "exec sleep 100000", ";", *("split-window", "exec sleep 100000", ";", "select-layout", "tiled", ";") * 4)],
          *("split-window", "exec sleep 100000", ";", "select-layout", "tiled", ";") * 4)
    count = len(s.run("list-panes", "-a").splitlines()); s.quiet(1); time.sleep(1)
    wakeups, cpu = s.wakeups(), s.cpu(); time.sleep(6)
    r = {"cpu": s.cpu() - cpu, "wakeups": s.wakeups() - wakeups, "memory": s.memory(), "panes": count}; s.close(); return r

STEPS = {"one_character": one_character, "one_line": one_line, "clock": clock, "line_in_pane": line_in_pane, "status": status, "attach": attach,
         "text_0_clients": text(0), "text_1_client": text(1), "text_3_clients": text(3), "resize": resize, "idle": idle}
ONCE = {"text_0_clients", "text_1_client", "text_3_clients", "resize", "idle"}  # long enough to be steady

def one_run(name, program): return STEPS[name](program)

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--rounds", type=int, default=3); parser.add_argument("--only"); parser.add_argument("--json"); parser.add_argument("programs", nargs="+")
    a = parser.parse_args(); names = a.only.split(",") if a.only else list(STEPS); results = {}
    for name in names:
        for _ in range(1 if name in ONCE else a.rounds):
            if name in ONCE:
                with concurrent.futures.ProcessPoolExecutor(len(a.programs)) as pool: runs = list(pool.map(one_run, [name] * len(a.programs), a.programs))
            else: runs = [one_run(name, program) for program in a.programs]
            for program, r in zip(a.programs, runs): results.setdefault(name, {}).setdefault(os.path.basename(program), []).append(r)
    print(f"{'step':16}{'program':12}{'cpu ms':>10}{'most':>10}{'bytes':>12}{'MB':>8}{'seconds':>9}")
    for name, programs in results.items():
        for program, runs in programs.items():
            best = min(runs, key=lambda r: r["cpu"]); most = max(r["cpu"] for r in runs)
            extra = f"  {best['wakeups']} wakeups, {best['panes']} panes" if "wakeups" in best else ""
            print(f"{name:16}{program:12}{best['cpu']:10.3f}{most:10.3f}{best.get('bytes', 0):12.0f}{best['memory']:8.1f}{best.get('seconds', 0):9.2f}{extra}")
    if a.json:
        with open(a.json, "w") as f: json.dump(results, f, indent=1)
if __name__ == "__main__": main()
