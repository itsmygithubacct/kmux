#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""compare_images.py REFERENCE CANDIDATE [CASE ...]

Sends Sixel images and other sequences to a pane of tmux and of kmux and compares what an attached terminal is told to draw
after refresh-client. The reference has to be built with --enable-sixel. Only for a VM: it starts what it tests."""
import os, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from terminal import Terminal

def sixel(cols, rows, colour=1, size=True, p2=0):
    """An image of so many cells of 10x20 pixels, its lines in changing colours."""
    w, h = cols * 10, rows * 20; out = f"\033P0;{p2}q" + (f'"1;1;{w};{h}' if size else "") + "#1;2;100;0;0#2;2;0;100;0#3;1;120;50;100"
    for band in range(-(-h // 6)):
        bits = (1 << min(6, h - band * 6)) - 1
        out += f"#{(colour + band) % 3 + 1}!{w}{chr(63 + bits)}-"
    return out + "\033\\"
at = lambda y, x=1: f"\033[{y};{x}H"
A = at(5, 5) + sixel(4, 3)            # rows 5 to 7, columns 5 to 8
CASES = {
    "plain": A, "no size": at(5, 5) + sixel(4, 3, size=False), "background 1": at(2) + sixel(3, 2, p2=1), "two": A + at(12, 30) + sixel(6, 2, 2),
    "corner": at(1) + sixel(2, 2), "bottom": at(23) + sixel(4, 3), "last row": at(24) + sixel(4, 3), "row above": at(21) + sixel(4, 3), "exactly": at(20) + sixel(4, 3),
    "too wide": at(3, 70) + sixel(20, 2), "too high": at(1) + sixel(3, 30), "too high low": at(10) + sixel(3, 30), "too large": at(4, 60) + sixel(90, 40),
    "last column": at(5, 80) + sixel(2, 2), "pending wrap": at(5, 80) + "x" + sixel(2, 2), "text before": "one\r\ntwo\r\n" + sixel(2, 2) + "three",
    "cursor": A + "X", "cursor low": at(22) + sixel(3, 2) + "X", "cursor lowest": at(24, 10) + "abc" + sixel(3, 2) + "X",
    "written over": A + at(6, 6) + "x", "beside": A + at(6, 9) + "x" + at(6, 4) + "y", "above": A + at(4, 6) + "x" + at(8, 6) + "x", "wide over": A + at(6, 6) + "日",
    "insert mode over": A + "\033[4h" + at(6, 6) + "x", "no wrap over": A + "\033[?7l" + at(6, 6) + "x", "charset over": A + "\033(0" + at(6, 6) + "x", "combining over": A + at(6, 6) + "\u0301",
    "long over": at(5, 5) + sixel(4, 3) + at(5, 1) + "x" * 300, "tab over": A + at(6) + "\t\tx", "spaces": A + at(6) + "    ",
    "ich": A + at(6) + "\033[1@", "dch": A + at(6) + "\033[1P", "ech": A + at(6, 60) + "\033[1X", "ich below": A + at(8) + "\033[1@", "ich edge": A + at(6, 80) + "x\033[@",
    "il": A + at(3) + "\033[1L", "il below": A + at(8) + "\033[1L", "dl": A + at(3) + "\033[1M", "dl below": A + at(9) + "\033[1M",
    "el": A + at(6, 20) + "\033[K", "el text": A + at(6, 20) + "abc" + at(6, 20) + "\033[K", "el 1": A + at(6, 2) + "\033[1K", "el 2": A + at(6, 30) + "\033[2K", "el 2 text": A + at(6, 30) + "x\033[2K",
    "el colour": A + at(6, 30) + "\033[41m\033[K", "el at 0": A + at(6) + "\033[K", "el 1 end": A + at(6, 80) + "\033[1K",
    "ed": A + at(6) + "\033[J", "ed below": A + at(8) + "\033[J", "ed 1": A + at(4) + "\033[1J", "ed 1 on it": A + at(6) + "\033[1J", "ed 1 last": A + at(8) + "\033[1J", "ed 1 first row": A + at(1) + "\033[1J",
    "ed 1 row 2": at(1) + sixel(2, 1) + at(2) + "\033[1J", "ed 1 row 3": at(1) + sixel(2, 1) + at(3) + "\033[1J", "ed 2": A + "\033[2J", "ed 3": A + "\033[3J", "home ed": A + at(1) + "\033[J",
    "su": A + "\033[1S", "su 6": A + "\033[6S", "su 7": A + "\033[7S", "su 3": A + "\033[4S", "sd": A + "\033[1T", "su region": A + "\033[10;15r\033[2S", "su in region": A + "\033[3;15r\033[2S",
    "lf": A + at(24) + "\n", "lf 5": A + at(24) + "\n" * 5, "lf 9": A + at(24) + "\n" * 9, "lf middle": A + at(10) + "\n\n",
    "lf region": A + "\033[3;10r" + at(10) + "\n", "lf region below": A + "\033[10;20r" + at(20) + "\n", "lf region to end": A + "\033[10;24r" + at(24) + "\n", "lf region last": A + "\033[1;7r" + at(7) + "\n", "lf region row": A + "\033[4;5r" + at(5) + "\n",
    "ri": A + at(1) + "\033M", "ri middle": A + at(3) + "\033M", "ri region": A + "\033[10;20r" + at(10) + "\033M", "decaln": A + "\033#8", "ris": A + "\033c",
    "alternate": A + "\033[?1049h", "alternate back": A + "\033[?1049h" + at(2) + sixel(2, 2, 2) + "\033[?1049l", "alternate own": A + "\033[?1049h" + at(2) + sixel(2, 2, 2),
    "alternate 47": A + "\033[?47h\033[?47l", "alternate clear": A + "\033[?1049h\033[2J\033[?1049l", "alternate twice": A + "\033[?1049h" + "\033[?1049h" + "\033[?1049l",
    "scrolled crop twice": at(1) + sixel(3, 5) + at(24) + "\n\n" + "\n", "region put": "\033[3;8r" + at(7) + sixel(3, 4), "origin": "\033[3;8r\033[?6h" + at(2) + sixel(3, 2) + "X",
    "many": "".join(at(1 + i // 8 * 3, 1 + i % 8 * 5) + sixel(2, 1, i) for i in range(25)), "exactly 19": "".join(at(1 + i // 8 * 3, 1 + i % 8 * 5) + sixel(2, 1, i) for i in range(19)), "exactly 20": "".join(at(1 + i // 8 * 3, 1 + i % 8 * 5) + sixel(2, 1, i) for i in range(20)),
    "bad colour": at(2) + "\033Pq#1025;2;0;0;0~\033\\", "bad percent": at(2) + "\033Pq#1;2;101;0;0~\033\\", "bad hue": at(2) + "\033Pq#1;1;361;0;0~\033\\", "three numbers": at(2) + "\033Pq#1;2;3~\033\\", "bad letter": at(2) + "\033Pq#1;2;0;0;0\x7f~\033\\", "digits": at(2) + "\033Pq12~\033\\",
    "empty": at(2) + "\033Pq\033\\", "only colour": at(2) + "\033Pq#1;2;0;0;0\033\\", "no colour": at(2) + "\033Pq~~~~\033\\", "size only": at(2) + '\033Pq"1;1;30;30\033\\', "size short": at(2) + '\033Pq"1;1#1;2;9;9;9!30~\033\\',
    "size too large": at(2) + '\033Pq"1;1;10001;5#1~\033\\', "size of three": at(2) + '\033Pq"1;1;30#1~\033\\', "size of five": at(2) + '\033Pq"1;1;30;30;5#1~\033\\', "size empty": at(2) + '\033Pq"#1~\033\\', "repeat at end": at(2) + "\033Pq#1~!5\033\\", "repeat 0": at(2) + "\033Pq#1!0~\033\\", "repeat none": at(2) + "\033Pq#1!~\033\\",
    "too long repeat": at(2) + "\033Pq#1!10001~\033\\", "wide line": at(2) + "\033Pq#1!10000~~\033\\", "control inside": at(2) + "\033Pq#1~\r\n~~\033\\", "colour 1024": at(2) + "\033Pq#1024;2;1;2;3!30~\033\\", "colour 0": at(2) + "\033Pq#0;2;1;2;3!30~#0!5@$#0!3A\033\\",
    "short runs": at(2) + "\033Pq#1;2;9;9;9~~#2;2;7;7;7~~~#1~~~~$#3;1;5;5;5!20@-#1?~?~\033\\", "no colour set": at(2) + "\033Pq#7!12~\033\\", "small": at(2) + "\033Pq#1;2;9;9;9@\033\\", "parameters": at(2) + "\033P9;5;3q#1;2;9;9;9@\033\\", "parameter text": at(2) + "\033P9;5:3;3q#1;2;9;9;9@\033\\",
    "intermediate": at(2) + "\033P9;5$q#1;2;9;9;9@\033\\", "bel": at(2) + "\033Pq#1;2;9;9;9@\a\033\\", "large number": at(2) + "\033Pq#99999999999999999999;2;9;9;9@\033\\", "scale": at(2, 2) + '\033Pq"2;1;35;50#1;2;9;9;9!35~-!35~-!20N#2;2;90;0;0!15~-#1!35~\033\\',
}
# A label that is wider than the terminal goes on in the next line in tmux.
KNOWN = {"too wide as text"}
SIZES = {"resize": (70, 24), "resize rows": (80, 20), "same size": (80, 24)}

class Side:
    def __init__(self, name, binary, folder):
        self.name, self.binary, self.folder = name, binary, folder; os.makedirs(folder)
        self.env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": folder, "TMUX_TMPDIR": folder, "TERM": "xterm-256color", "SHELL": "/bin/sh",
                    "ASAN_OPTIONS": f"detect_leaks=0:log_path={folder}/check", "UBSAN_OPTIONS": f"detect_leaks=0:log_path={folder}/check"}
        if os.environ.get("LD_LIBRARY_PATH"): self.env["LD_LIBRARY_PATH"] = os.environ["LD_LIBRARY_PATH"]
        with open(folder + "/conf", "w") as f: f.write("set -g status off\nset -g default-shell /bin/sh\nset -g window-size latest\nset -g automatic-rename off\nset -g default-command 'stty raw -echo; exec sleep 1000'\nset -s escape-time 0\n")
        self.command = [binary, "-f", folder + "/conf"]
    def run(self, *args): return subprocess.run([*self.command, *args], env=self.env, capture_output=True, text=True, timeout=20).stdout
    def start(self, **terminal):
        self.terminal = Terminal([*self.command, "new-session"], self.env, self.folder, **terminal)
        self.terminal.until(lambda: self.run("display-message", "-p", "#{pane_tty}").strip().startswith("/dev/")); self.terminal.settle(0.3)
        self.tty = self.run("display-message", "-p", "#{pane_tty}").strip()
        end = time.time() + 5
        while time.time() < end and "sleep" not in self.run("display-message", "-p", "#{pane_current_command}"): time.sleep(0.05)
    def write(self, text):
        with open(self.tty, "wb", buffering=0) as f: f.write(text.encode() if isinstance(text, str) else text)
    def drawn(self):
        """The images and the text of a whole new picture."""
        self.terminal.settle(); self.terminal.sixels.clear(); self.run("refresh-client"); self.terminal.settle()
        return sorted(set(s for s in self.terminal.sixels if s != "clear" and '"1;1;0;' not in s[2])), self.terminal.lines()
    def case(self, name, text):
        self.write("\033c\033[3J"); self.write(text); return self.drawn()
    def resized(self, cols, rows):
        self.write("\033c\033[3J" + A + at(20)); self.terminal.settle(); self.terminal.size(cols, rows); self.terminal.settle(0.3); result = self.drawn()
        self.terminal.size(80, 24); self.terminal.settle(0.3); return result
    def copy_mode(self):
        self.write("\033c\033[3J" + A); self.terminal.settle(); self.run("copy-mode"); a = self.drawn(); self.run("send-keys", "-X", "cancel"); return a, self.drawn()
    def close(self): self.run("kill-server")

def short(result):
    if isinstance(result[0], tuple): return " / ".join(map(short, result))
    return repr([(x, y, len(s), s[:60]) for x, y, s in result[0]]) + " text " + repr([l for l in result[1] if l])[:300]
def work(side, names):
    results = {}
    for box in (False, True):
        side.start(sixel=not box) if not box else None
        if box: # the same as text, in a terminal without Sixel
            side.terminal.type(b"\002d"); side.terminal.settle(0.3); side.terminal = Terminal([*side.command, "attach"], side.env, side.folder, sixel=False); side.terminal.settle(0.4)
        for name, text in CASES.items():
            if (not names or name in names) and (not box or list(CASES).index(name) % 3 == 0): results[name + (" as text" if box else "")] = side.case(name, text)
        for name, size in SIZES.items():
            if not names or name in names: results[name + (" as text" if box else "")] = side.resized(*size)
        if not names or "copy mode" in names: results["copy mode" + (" as text" if box else "")] = side.copy_mode()
    side.write("\033c"); results["support"] = side.run("display-message", "-p", "#{sixel_support}"), []
    side.close(); return results
def main():
    folder = tempfile.mkdtemp(); sides = [Side(n, b, f"{folder}/{n}") for n, b in (("reference", sys.argv[1]), ("candidate", sys.argv[2]))]
    with ThreadPoolExecutor() as pool: a, b = pool.map(lambda s: work(s, sys.argv[3:]), sides)
    bad = 0
    for name in a:
        if a[name] == b[name] or name in KNOWN: continue
        bad += 1; print(f"differs: {name}\n  reference {short(a[name])}\n  candidate {short(b[name])}")
    for s in sides:
        for f in os.listdir(s.folder):
            if f.startswith("check"): bad += 1; print(s.name, open(f"{s.folder}/{f}").read()[:3000])
    drawn = sum(bool(r[0]) for r in a.values() if isinstance(r[0], list)); print(f"{len(a)} cases, {drawn} with images, {bad} differ"); return bool(bad)
if __name__ == "__main__": sys.exit(main())
