#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""graphics.py KMUX [CASE ...]

The Kitty graphics protocol through a whole kmux: what programs in panes send, and what the images of an attached terminal are then.
tmux has nothing to compare with. Only for a VM: it starts what it tests."""
import base64, os, subprocess, sys, tempfile, threading, time, zlib
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from terminal import Terminal
from compare_images import Side

CW, CH = 10, 20
def pixels(w, h, seed): return bytes((seed * 37 + i) % 251 for i in range(3)) * (w * h)
def command(keys, data=b""): return b"\033_G" + keys.encode() + (b";" + base64.b64encode(data) if data else b"") + b"\033\\"
def image(cols, rows, keys, seed=1): return command(f"f=24,s={cols * CW},v={rows * CH},q=2,{keys}", pixels(cols * CW, rows * CH, seed))
def crc(cols, rows, seed): return zlib.crc32(pixels(cols * CW, rows * CH, seed)) & 0xffff
def at(y, x=1): return b"\033[%d;%dH" % (y, x)
class Failure(Exception): pass
def same(what, is_, expected):
    if is_ != expected: raise Failure(f"{what}: {is_!r}, expected {expected!r}")

class Kmux(Side):
    """One server, its terminal, and a pane that keeps what is typed into it."""
    def __init__(self, binary, folder, **terminal):
        super().__init__("kmux", binary, folder)
        with open(folder + "/conf", "a") as f: f.write(f"set -g default-command 'stty raw -echo; exec cat >> {folder}/typed-$TMUX_PANE'\nset -g allow-passthrough on\n")
        self.terminal = Terminal([*self.command, "new-session"], self.env, self.folder, **{"kitty": True, **terminal}); self.first = self.pane()
    def pane(self, target=""):
        end = time.time() + 8; name = ""
        while time.time() < end:
            name, tty = (self.run("display-message", "-p", *(["-t", target] if target else []), "#{pane_id} #{pane_tty}").split() + ["", ""])[:2]
            if name and os.path.exists(f"{self.folder}/typed-{name}"): break
            self.terminal.pump(0.05)
        else: raise Failure("no pane: " + self.state(target))
        self.terminal.settle(0.2); return name, tty
    def state(self, target):
        """What there is to know if it does not start."""
        asked = subprocess.run([*self.command, "display-message", "-p", *(["-t", target] if target else []), "#{pane_id} #{pane_tty}"], env=self.env, capture_output=True, text=True, timeout=20)
        with open(f"/proc/{self.terminal.pid}/cmdline", "rb") as f: program = f.read()
        return f"{asked.stdout!r} {asked.stderr!r} files {sorted(os.listdir(self.folder))}, terminal runs {program!r}, got {self.terminal.sent} bytes, shows {[l for l in self.terminal.lines() if l]}"
    def write(self, data, pane=None):
        with open((pane or self.first)[1], "wb", buffering=0) as f:
            while data: data = data[f.write(data[:4096]):]
    def typed(self, pane=None):
        with open(f"{self.folder}/typed-{(pane or self.first)[0]}", "rb") as f: return f.read()
    def sees(self, what, expected):
        """Waits until the terminal shows these: ((x, y, cols, rows), crc of the image)."""
        look = lambda: sorted((p[0], p[5]) for p in self.terminal.seen()); self.terminal.until(lambda: look() == sorted(expected), 4); same(what, look(), sorted(expected))
    def attach(self, **terminal):
        t = Terminal([*self.command, "attach"], self.env, self.folder, **terminal); t.settle(0.4); return t
    def close(self):
        self.run("kill-server"); errors = [e for e in self.terminal.errors]
        for f in os.listdir(self.folder):
            if f.startswith("check"): raise Failure(open(f"{self.folder}/{f}").read()[:3000])
        same("errors of the terminal", errors, [])

A = at(5, 5) + image(6, 4, "a=T,i=5,p=1,C=1"); a = crc(6, 4, 1); b = crc(6, 4, 2)
def output(k):
    k.write(A); k.sees("added", [((4, 4, 6, 4), a)]); sent = k.terminal.sent
    k.write(at(9, 20) + command("a=p,i=5,p=1,q=2,C=1")); k.sees("moved", [((19, 8, 6, 4), a)])
    if k.terminal.sent - sent > 2000: raise Failure("the data was sent again")
    k.write(at(1, 1) + image(6, 4, "a=T,i=5,p=1,C=1", 2)); k.sees("replaced", [((0, 0, 6, 4), b)])
    k.write(at(12) + image(6, 4, "a=T,i=6,p=1,C=1")); k.sees("another", [((0, 0, 6, 4), b), ((0, 11, 6, 4), a)])
    k.write(at(24) + b"\n" * 5); k.sees("scrolled", [((0, 6, 6, 4), a)]); k.write(command("a=d,d=I,i=6")); k.sees("deleted", [])
    k.write(A); k.sees("added again", [((4, 4, 6, 4), a)]); k.write(b"\033[2J"); k.sees("erased", [])
def attaching(k):
    k.write(A); k.sees("added", [((4, 4, 6, 4), a)]); k.terminal.type(b"\002d"); k.terminal.settle(0.3)
    k.write(at(10, 30) + image(6, 4, "a=T,i=6,C=1", 2)); k.terminal = k.attach(kitty=True); k.sees("attached", [((4, 4, 6, 4), a), ((29, 9, 6, 4), b)])
def windows(k):
    k.write(A); k.sees("added", [((4, 4, 6, 4), a)]); k.run("new-window"); other = k.pane(); k.sees("other window", []); k.write(at(3, 3) + image(6, 4, "a=T,i=5,C=1", 2), other)
    k.sees("same number", [((2, 2, 6, 4), b)]); k.run("previous-window"); k.sees("back", [((4, 4, 6, 4), a)]); k.write(command("a=d,d=I,i=5"), other); k.run("next-window"); k.sees("gone", [])
def splitting(k):
    k.write(at(1) + image(70, 4, "a=T,i=5,C=1")); wide = crc(70, 4, 1); k.sees("added", [((0, 0, 70, 4), wide)])
    k.run("split-window", "-h"); right = k.pane(); k.sees("cut", [((0, 0, 40, 4), wide)]); k.write(at(2, 2) + image(6, 4, "a=T,i=5,C=1", 2), right); k.sees("both", [((0, 0, 40, 4), wide), ((42, 1, 6, 4), b)])
    k.run("resize-pane", "-Z"); k.sees("zoomed", [((1, 1, 6, 4), b)]); k.run("resize-pane", "-Z"); k.sees("not zoomed", [((0, 0, 40, 4), wide), ((42, 1, 6, 4), b)])
    k.run("kill-pane"); k.sees("alone", [((0, 0, 70, 4), wide)])
def on_top(k):
    k.write(at(1) + image(40, 20, "a=T,i=5,C=1")); large = crc(40, 20, 1); k.sees("added", [((0, 0, 40, 20), large)])
    popup = subprocess.Popen([*k.command, "display-popup", "-c", k.run("list-clients", "-F", "#{client_name}").split()[0], "-x", "10", "-y", "12", "-w", "12", "-h", "6", "sleep 100"], env=k.env, stdout=subprocess.DEVNULL)
    def area(): return sum(p[0][2] * p[0][3] for p in k.terminal.seen())
    k.terminal.until(lambda: area() == 800 - 72); same("cells around the popup", area(), 800 - 72); k.run("display-popup", "-C"); popup.wait(5); k.sees("popup closed", [((0, 0, 40, 20), large)])
def copying(k):
    k.write(A + at(24) + b"\n" * 12); k.sees("in the history", []); k.run("copy-mode"); k.run("send-keys", "-X", "-N", "12", "scroll-up"); k.sees("scrolled back", [((4, 4, 6, 4), a)])
    k.write(command("a=d,d=i,i=5")); k.terminal.settle(0.2); k.sees("copy mode keeps the place", [((4, 4, 6, 4), a)])
    k.run("send-keys", "-X", "cancel"); k.sees("end", []); k.write(command("a=p,i=5,q=2")); k.terminal.until(lambda: k.terminal.seen(), 3); k.run("copy-mode"); k.write(command("a=d,d=I,i=5")); k.sees("without its data it goes", [])
def answering(k):
    ask = lambda n: command(f"a=q,i={n},f=24,s=1,v=1", b"abc"); wait = lambda text: k.terminal.until(lambda: k.typed() == text, 3)
    k.write(ask(1)); wait(b"\033_Gi=1;OK\033\\"); same("answer", k.typed(), b"\033_Gi=1;OK\033\\"); plain = k.attach(kitty=False); stop = [False]
    def read():
        while not stop[0]: plain.pump(0.05)
    reader = threading.Thread(target=read); reader.start()
    try:
        k.write(ask(2)); both = b"\033_Gi=1;OK\033\\\033_Gi=2;OK\033\\"; wait(both); same("two terminals", k.typed(), both)
        control = subprocess.Popen([*k.command, "-C", "attach"], env=k.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE); end = time.time() + 5
        while time.time() < end and "1" not in k.run("list-clients", "-F", "#{client_control_mode}"): time.sleep(0.05)
        k.write(ask(3)); k.terminal.settle(0.5); same("a control client answers for itself", k.typed(), both); control.stdin.close(); said = control.stdout.read(); control.wait(5)
        if b"_Ga=q,i=3" not in said: raise Failure("the control client did not get the command")
        k.terminal.type(b"\002d"); k.terminal.settle(0.4); k.write(ask(4)); time.sleep(0.4); same("nobody can see it", k.typed(), both)
    finally: stop[0] = True; reader.join()
    k.run("set-option", "-w", "allow-graphics", "off"); k.terminal = k.attach(kitty=True); k.write(ask(5) + A); k.terminal.settle(0.4); same("not allowed", k.typed(), both); k.sees("not allowed", [])
def passing(k):
    k.write(b"\033Ptmux;" + image(2, 1, "a=t,i=4242").replace(b"\033", b"\033\033") + b"\033\\"); k.terminal.until(lambda: "4242" in k.terminal.images, 3); same("passed through", "4242" in k.terminal.images, True)
def holding(k):
    text = b"\033[38;5;5m" + b"".join(at(3 + r, 4) + b"".join(("\U0010eeee" + "\u0305\u030d\u030e"[r] + "\u0305\u030d\u030e"[c]).encode() for c in range(3)) for r in range(2)); k.write(image(3, 2, "a=T,U=1,i=5,c=3,r=2") + text); t = k.terminal
    def shown(): return [(x, y, t.places.get((str(t.colours[y, x][0]), "0"), next((p for n, p in t.places.items() if n[0] == str(t.colours[y, x][0])), None))) for y in range(24) for x in range(80) if t.text[y][x][0] == "\U0010eeee"]
    t.until(lambda: len(shown()) == 6 and all(p for _, _, p in shown()), 4); same("placeholders", [(x, y, bool(p and p["image"].width == 30)) for x, y, p in shown()], [(x, y, True) for y in (2, 3) for x in (3, 4, 5)])
def slow(k):
    """A terminal that takes 2 MB in a second, a pane with a film of more than it can take, and one with text."""
    k.run("split-window", "-h"); right = k.pane(); k.terminal.limit = 16384; frames = 150; big = lambda n: at(1) + image(30, 12, f"a=T,i=5,p=1,C=1", n % 200 + 3); waits = []; done = [False]
    def film():
        for n in range(frames): k.write(big(n))
        done[0] = True
    writer = threading.Thread(target=film); writer.start(); before = len(k.terminal.commands); n = 0; start = time.time()
    while (not done[0] or n < 10) and time.time() < start + 30:
        word = f"word{n:03}"; n += 1; asked = time.time(); k.write(at(20, 2) + word.encode(), right)
        while time.time() < asked + 5 and not any(word in l for l in k.terminal.lines()): time.sleep(0.008); k.terminal.pump(0.01)
        waits.append(time.time() - asked)
    writer.join(); k.terminal.limit = None; k.sees("the last picture", [((0, 0, 30, 12), crc(30, 12, (frames - 1) % 200 + 3))]); whole = sum(c.get("a", "t") in "tTf" and "s" in c for c, _ in k.terminal.commands[before:]); waits.sort()
    print(f"# slow terminal: {whole} of {frames} pictures sent in {time.time() - start:.1f} s; text of the other pane after {waits[len(waits) // 2] * 1000:.0f} ms, at most {waits[-1] * 1000:.0f} ms")
    if waits[-1] > 1.5: raise Failure(f"the other pane waited {waits[-1]:.2f} s")
def slow_films(k):
    """Two panes with films, and one that puts and deletes small images all the time."""
    k.run("split-window", "-h"); right = k.pane(); k.run("split-window", "-v"); low = k.pane(); k.terminal.limit = 16384; frames = 120; done = [0]; before = len(k.terminal.commands)
    def film(pane, cols, seed):
        for n in range(frames): k.write(at(1) + image(cols, 8, "a=T,i=5,p=1,C=1", seed + n % 90), pane); time.sleep(0.02)
        done[0] += 1
    def small():
        for n in range(frames): k.write(at(1) + image(2, 1, "a=T,i=7,p=1,C=1", n) + command("a=d,d=I,i=7") * (n % 2), low); time.sleep(0.02)
        done[0] += 1
    threads = [threading.Thread(target=f, args=a) for f, a in ((film, (None, 30, 3)), (film, (right, 28, 110)), (small, ()))]; [t.start() for t in threads]; end = time.time() + 30
    while done[0] < 3 and time.time() < end: k.terminal.pump(0.02); time.sleep(0.008)
    [t.join() for t in threads]; sizes = [int(c["s"]) // CW for c, _ in k.terminal.commands[before:] if "s" in c]; k.terminal.limit = None
    k.sees("the last pictures", [((0, 0, 30, 8), crc(30, 8, 3 + (frames - 1) % 90)), ((41, 0, 28, 8), crc(28, 8, 110 + (frames - 1) % 90))])
    print(f"# two films: {sizes.count(30)} and {sizes.count(28)} of {frames} pictures were begun, {sizes.count(2)} small ones")
    if min(sizes.count(30), sizes.count(28)) * 3 < max(sizes.count(30), sizes.count(28)): raise Failure("one film held up the other")
CASES = {f.__name__: f for f in (output, attaching, windows, splitting, on_top, copying, answering, passing, holding)}
def work(name, binary, folder):
    k = None
    try: k = Kmux(binary, f"{folder}/{name}"); {**CASES, "slow": slow, "slow_films": slow_films}[name](k); k.close(); return None
    except Exception as e:
        if k: k.run("kill-server")
        return f"{type(e).__name__}: {e}"
def main():
    folder = tempfile.mkdtemp(); names = [n for n in sys.argv[2:] or CASES if n in CASES]; bad = 0 # a case can be there many times
    with ThreadPoolExecutor(3) as pool: results = list(pool.map(lambda n: work(n[1], sys.argv[1], f"{folder}/{n[0]}"), enumerate(names)))
    for name in ("slow", "slow_films"): # alone: they measure
        if not sys.argv[2:] or name in sys.argv[2:]: names.append(name); results.append(work(name, sys.argv[1], folder))
    for name, wrong in zip(names, results):
        if wrong: bad += 1; print(f"failed: {name}: {wrong}")
    print(f"{len(names)} cases, {bad} failed"); return bool(bad)
if __name__ == "__main__": sys.exit(main())
