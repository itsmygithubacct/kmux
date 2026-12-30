#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""hostile_client.py REFERENCE CANDIDATE [SEED]

Talks to kmux servers directly for about 30 seconds, as a broken or hostile client would: random and cut messages,
wrong numbers, wrong descriptors, any order, and going away at any time. Then an ordinary client must still get an answer.
Use a build with SANITIZE=1. Only for a VM. To run it:
KMUX_COMPARE_SCRIPT=tests/e2e/hostile_client.py vm/compare build-asan/kmux [SEED]
The same seed gives the same messages. Exit status: 0 nothing found, 1 problems."""
import array, glob, os, pty, random, socket, struct, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

SECONDS, SERVERS = 30, 8
MAGIC, DATA = 0x4B4D5558, 16384
HELLO, RUN = 1, 9
FLAGS = [1 << i for i in range(20)]
TEXTS = [b"", b"0", b"xterm-256color", b"/dev/pts/0", b"/", b"/nonexistent", b"A=B", b"=", b"NOEQUALS", b"TMUX=/tmp/x,1,0", b"TERM=" + b"x" * 5000, b"\xff\xfe\0\x01\033[31m", b"colors=256",
         b"smcup=\\E[?1049h", b"cup=%p1%p2%*%*%*%*", b"RGB", b"256,mouse,nonsense", b"%", b"#{", b"x" * DATA]
COMMANDS = [["new-session"], ["attach-session"], ["new-session", "-d", "cat"], ["list-clients"], ["display-message", "-p", "#{client_name} #{client_termfeatures} #{client_cwd}"], ["source-file", "-"],
            ["load-buffer", "-"], ["save-buffer", "-"], ["save-buffer", "/tmp/out"], ["wait-for", "never"], ["detach-client", "-a"], ["suspend-client"], ["switch-client", "-n"], ["bad"], [";"], [""],
            ["command-prompt"], ["choose-client"], ["refresh-client", "-l"], ["show-messages"], ["show-buffer"], ["lock-client"], ["run-shell", "echo x"], ["if-shell", "true", "list-keys"]]

def send(s, kind, data=b"", value=0, flags=0, more=0, fds=(), length=None, count=None, magic=MAGIC):
    header = struct.pack("<IIiIHBB", magic, kind & 0xFFFFFFFF, value, flags & 0xFFFFFFFF, len(data) if length is None else length, more, len(fds) if count is None else count)
    s.sendmsg([header + data], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", fds))] if fds else [])

class Client:
    def __init__(self, path, r):
        self.r = r; self.open = []; self.s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET); self.s.settimeout(0.5); self.s.connect(path)
    def descriptors(self):
        kind = self.r.randrange(6)
        if kind == 0: a, b = pty.openpty(); self.open += [a, b]; return [b, b]
        if kind == 1: a, b = os.pipe(); self.open += [a, b]; return [a, b]
        if kind == 2: a, b = pty.openpty(); self.open += [a, b]; return [b]
        if kind == 3: f = os.open("/dev/null", os.O_RDWR); self.open.append(f); return [f] * self.r.choice([1, 2, 3, 7])
        if kind == 4: a, b = pty.openpty(); os.close(a); self.open.append(b); return [b, b]  # its other end is gone
        return []
    def hello(self):
        r = self.r
        send(self.s, HELLO, self.greeting(), fds=self.descriptors())
        for _ in range(r.randrange(6)): send(self.s, r.randrange(2, 8), r.choice(TEXTS), more=r.random() < 0.2)
        for word in r.choice(COMMANDS): send(self.s, 8, word.encode())
        send(self.s, RUN)
    def greeting(self):
        flags = 0
        for f in self.r.sample(FLAGS, self.r.randrange(4)): flags |= f
        return struct.pack("<IIi", 1 if self.r.random() < 0.95 else self.r.getrandbits(32), flags, self.r.choice([1, 0, -1, os.getpid()])) + b"\1" * self.r.randrange(8)
    def anything(self):
        r = self.r; kind = r.randrange(12)
        if kind == 0: self.s.send(r.randbytes(r.randrange(1, 200)))
        elif kind == 1: send(self.s, r.randrange(30), r.choice(TEXTS), length=r.randrange(65536))
        elif kind == 2: send(self.s, r.randrange(30), count=r.randrange(256))
        elif kind == 3: send(self.s, r.randrange(30), fds=self.descriptors())
        elif kind == 4: send(self.s, r.getrandbits(32), r.randbytes(r.randrange(100)), r.getrandbits(31) - 2 ** 30, r.getrandbits(32), r.randrange(256))
        elif kind == 5: self.hello()
        else: send(self.s, r.choice([10, 11, 12, 13, 14, 15]), r.choice(TEXTS), r.choice([0, 1, 2, 3, -1, 2 ** 31 - 1]), r.choice([0, 0, 1, 2, 2 ** 32 - 1]), r.random() < 0.3)
    def listen(self):
        self.s.setblocking(False)
        try:
            for _ in range(self.r.randrange(20)): self.s.recv(DATA + 100)
        except BlockingIOError: pass
        self.s.settimeout(0.5)
        for f in self.open:
            try: os.set_blocking(f, False); os.read(f, 65536)
            except OSError: pass
    def close(self):
        self.s.close(); held, self.open = self.open, []  # never twice: the number may belong to another thread by then
        for f in held: os.close(f)

def descriptors(pid):
    """How many of each kind a process has open."""
    kinds = {}
    for f in os.listdir(f"/proc/{pid}/fd"):
        try: kind = os.readlink(f"/proc/{pid}/fd/{f}").split(":")[0]
        except OSError: continue
        if kind.startswith("/dev/pts/"): kind = "terminals"
        kinds[kind] = kinds.get(kind, 0) + 1
    return ", ".join(f"{n} {k}" for k, n in sorted(kinds.items()))

def one(job):
    binary, folder, seed = job; r = random.Random(seed); os.makedirs(folder); clients = []; count = 0
    env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": folder, "TMUX_TMPDIR": folder, "TERM": "xterm-256color", "SHELL": "/bin/sh"}
    env["ASAN_OPTIONS"] = env["UBSAN_OPTIONS"] = f"detect_leaks=0:handle_abort=1:quarantine_size_mb=8:log_path={folder}/check"
    ask = lambda *words: subprocess.run([binary, "-f/dev/null", *words], env=env, cwd=folder, capture_output=True, text=True, errors="replace", timeout=15, stdin=subprocess.DEVNULL)
    ask("new-session", "-d", "-s", "keep", "cat"); path = glob.glob(folder + "/*/default")[0]; end = time.time() + SECONDS; found = []
    pid = ask("display-message", "-p", "#{pid}").stdout.strip(); sizes = []
    def size():
        with open(f"/proc/{pid}/status") as f: return next(int(l.split()[1]) // 1024 for l in f if l.startswith("VmRSS"))
    while time.time() < end and not found:
        for _ in range(60):
            c = None
            try:
                if len(clients) < 6: clients.append(Client(path, r)); (r.random() < 0.8 and clients[-1].hello())
                c = r.choice(clients); c.anything(); count += 1; c.listen()
                if r.random() < 0.15: clients.remove(c); c.close()
            except (OSError, TimeoutError) as e:
                if c in clients: clients.remove(c)
                if c: c.close()
        if len(sizes) == (0 if time.time() < end - SECONDS * 0.8 else 1 if time.time() < end - SECONDS / 2 else 2): sizes.append(size())
        try: answer = ask("list-sessions", "-F", "#{session_name}")
        except subprocess.TimeoutExpired: found.append("the server does not answer"); break
        if "keep" not in answer.stdout.split(): found.append(f"wrong answer: {answer.stdout!r} {answer.stderr!r}")
    for c in clients: c.close()
    for name in glob.glob(folder + "/check*"):
        with open(name, errors="replace") as f: found.append("memory check:\n" + "\n".join(f.read().splitlines()[:45]))
    if not found: time.sleep(4)  # it gives up on clients that do not answer
    held = f", {descriptors(pid)} open for {len(ask('list-panes', '-a').stdout.splitlines())} panes, {len(ask('list-clients').stdout.splitlines())} clients, MiB of memory over time {sizes + [size()]}" if not found else ""
    if "terminals" in held or "pipe" in held: found.append("descriptors of clients that are gone are still open")
    try: ask("kill-server")
    except subprocess.TimeoutExpired: pass
    return seed, count, held, found

def main():
    with open("/sys/class/dmi/id/product_name") as f:
        if f.read().strip() != "BashOS-Disposable": sys.exit("hostile_client.py: only in the test VM")
    first = int(sys.argv[3]) if len(sys.argv) > 3 else 1; root = tempfile.mkdtemp(prefix="hostile."); bad = 0
    with ThreadPoolExecutor(SERVERS) as pool:
        for seed, count, held, found in pool.map(one, [(sys.argv[2], f"{root}/{i}", i) for i in range(first, first + SERVERS)]):
            print(f"seed {seed}: {count} messages{held}"); bad += bool(found)
            for text in found: print("  " + text.replace("\n", "\n  "))
    print(f"servers with problems: {bad} of {SERVERS}")
    return bool(bad)
sys.exit(main())
