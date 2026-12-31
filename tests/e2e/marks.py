#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""marks.py REFERENCE KMUX

What the marks of a shell (OSC 133) tell about its commands: how many have ended, the status, and exactly what the last one wrote, read with
capture-pane. Also what is different from tmux here. Only for a VM: it starts shells. Exit status: 0 good, 1 not."""
import os, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

# How the manual says to turn the marks on for bash.
MARKS = {"PS0": r"\e]133;C\a", "PROMPT_COMMAND": r'''printf '\033]133;D;%s\007\033]133;A\007' "$?"'''}
START, END = "#{pane_command_output_start}", "#{pane_command_output_end}"

class Server:
    def __init__(self, binary, folder, command, cols=40, rows=10, env=MARKS):
        os.makedirs(folder); self.binary = binary; self.folder = folder; self.problems = []
        self.env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C.UTF-8", "HOME": folder, "TMUX_TMPDIR": folder, "TERM": "xterm-256color", "PS1": "$ ",
                    "ASAN_OPTIONS": f"detect_leaks=0:log_path={folder}/check", "UBSAN_OPTIONS": f"log_path={folder}/check", **env}
        self.run("new-session", "-d", "-x", str(cols), "-y", str(rows), command); self.run("set", "-g", "status", "off")
    def run(self, *args): return subprocess.run([self.binary, "-f", "/dev/null", *args], env=self.env, capture_output=True, text=True, timeout=20).stdout
    def get(self, form): return self.run("display-message", "-p", form).rstrip("\n")
    def until(self, form, value, limit=10):
        end = time.time() + limit
        while (now := self.get(form)) != value and time.time() < end: time.sleep(0.03)
        self.same(f"wait for {form}", now, value)
    def same(self, what, found, expected):
        if found != expected: self.problems.append(f"{what}: {found!r}, expected {expected!r}")
    def output(self, *flags): return self.run("capture-pane", "-p", *(flags or ("-J",)), "-S", START, "-E", END)
    def type(self, line, status=0, counts=True):
        """Types a command and waits until the shell has said that it ended."""
        count = int(self.get("#{pane_command_count}")); self.run("send-keys", "-l", line); self.run("send-keys", "Enter")
        if counts: self.until("#{pane_command_count} #{pane_command_running} #{pane_command_status}", f"{count + 1} 0 {status}")
    def close(self):
        self.run("kill-server"); time.sleep(0.2)
        self.problems += [open(f"{self.folder}/{f}", errors="replace").read()[:3000] for f in os.listdir(self.folder) if f.startswith("check")]

class Raw(Server):
    """A pane whose program only waits, and the test writes to its terminal."""
    def __init__(self, binary, folder, **size):
        super().__init__(binary, folder, "stty raw -echo; echo ready; exec sleep 1000", **size)
        self.until("#{cursor_y}", "1"); self.tty = self.get("#{pane_tty}")
    def write(self, text):
        with open(self.tty, "wb", buffering=0) as f: f.write(text.encode())
        self.run("send-keys", ""); marker = f"at{time.time_ns()}"
        with open(self.tty, "wb", buffering=0) as f: f.write(f"\033]2;{marker}\007".encode())
        self.until("#{pane_title}", marker)
    def range(self): return self.get(f"[{START}] [{END}]")

BASH = "exec bash --noprofile --norc"
def shell(s):
    s.until("#{?pane_last_prompt_time,1,0}", "1")
    s.same("before a command", s.get(f"#{{pane_command_count}} #{{pane_command_running}} [{START}] [{END}]"), "0 0 [] []")
    s.type("printf 'a\\nb\\n'; (exit 3)", 3); s.same("two lines", s.output(), "a\nb\n")
    s.type("printf abc"); s.same("no newline at the end", s.output(), "abc\n")
    s.type("true"); s.same("no output", s.get(f"[{START}] [{END}]"), "[] []")
    s.type("printf 'one\\n\\nthree\\n\\n'"); s.same("blank lines", s.output(), "one\n\nthree\n\n")
    s.type("seq -s, 1 60"); s.same("a long line", s.output(), ",".join(map(str, range(1, 61))) + "\n")
    s.type("seq 1 300"); s.same("more than the screen", s.output(), "".join(f"{i}\n" for i in range(1, 301)))
    s.type("clear; echo after", 0); s.same("cleared", s.output(), "after\n")
    s.type("printf '\\r\\033[2Kone\\r\\033[2Ktwo\\nthree\\n'"); s.same("a first line that is written again", s.output(), "two\nthree\n")
    s.type("printf %s_%s x y  # and a comment that is so long that this line of the shell wraps"); s.same("a long command", s.output(), "x_y\n")
def lines(s):
    """Lines that end no command do not count."""
    s.until("#{?pane_last_prompt_time,1,0}", "1"); s.type("echo first"); s.type("", counts=False); s.type("# only a comment", counts=False); time.sleep(0.5)
    s.same("count", s.get("#{pane_command_count}"), "1")
    s.same("range", s.get(f"[{START}] [{END}]"), "[] []")
    s.run("send-keys", "-l", "for i in 1 2; do"); s.run("send-keys", "Enter"); time.sleep(0.3); s.same("not complete", s.get("#{pane_command_count} #{pane_command_running}"), "1 0")
    s.type("echo $i; done"); s.same("two lines of input", s.output(), "1\n2\n")
    s.run("send-keys", "-l", "echo begun; read x; echo $x"); s.run("send-keys", "Enter"); s.until("#{pane_command_running}", "1"); s.until("#{cursor_x}", "0"); time.sleep(0.3)
    s.same("while it runs", s.output(), "begun\n"); s.same("not ended", s.get("#{pane_command_count}"), "2"); s.type("typed"); s.same("ended", s.output(), "begun\ntyped\ntyped\n")
    s.type("bash --noprofile --norc", counts=False); s.until("#{pane_command_count} #{pane_command_running}", "4 0"); s.type("echo inner"); s.same("a shell in the shell", s.output(), "inner\n")
def limited(s):
    s.until("#{?pane_last_prompt_time,1,0}", "1"); s.type("seq 1 500"); s.same("start", s.get(START), "-"); s.same("what is left", s.output().split("\n")[-2:], ["500", ""])
    s.type("echo short"); s.same("the next", s.output(), "short\n")
C, D, A, B = "\033]133;C\007", "\033]133;D;0\007", "\033]133;A\007", "\033]133;B\007"
def raw(s):
    s.write(f"\033[H\033[2J{A}$ {B}x\r\n{C}out\r\n{D}{A}$ "); s.same("plain", s.range(), "[1] [1]"); s.same("text", s.output(), "out\n"); s.same("count", s.get("#{pane_command_count}"), "1")
    s.write("\r" + D + A + D + A + "$ "); s.same("again", s.get("#{pane_command_count}"), "1"); s.same("same text", s.output(), "out\n")
    s.write(f"y\r\n{C}日本語 no end{D}{A}$ "); s.same("part of a line", s.range(), "[3] [3.13]"); s.same("wide", s.output(), "日本語 no end\n"); s.same("escapes", s.output("-e"), "日本語 no end\n")
    s.write(f"z\r\n{C}" + "w" * 45 + f"{D}{A}$ "); s.same("wrapped", s.range(), "[4] [5.5]"); s.same("joined", s.output(), "w" * 45 + "\n"); s.same("in rows", s.output("-N"), "w" * 40 + "\nwwwww\n")
    s.run("resize-window", "-x", "30", "-y", "10"); s.same("narrower, with the prompt", s.output(), "w" * 45 + "$ \n"); s.run("resize-window", "-x", "60", "-y", "10"); s.same("wider", s.output(), "w" * 45 + "$ \n"); s.run("resize-window", "-x", "40", "-y", "10")
    s.write(f"r\r\n{C}1\r\n2\r\n{D}{A}$ "); s.run("resize-window", "-x", "20", "-y", "8"); s.same("whole lines and a resize", s.output(), "1\n2\n"); s.run("resize-window", "-x", "40", "-y", "10")
    s.write(f"q\r\n{C}before\r\n\033[?1049h"); s.same("full screen", s.range(), "[] []"); s.same("runs", s.get("#{pane_command_running}"), "1")
    s.write(f"\033[?1049l{D}{A}$ "); s.same("after it", s.output(), "before\n")
    s.write(f"\r\n  $ {C}same line\r\n{D}{A}$ "); s.same("output in the line of the prompt", s.output(), "same line\n"); s.same("its start", s.get(START).split(".")[1:], ["4"])
def cleared(s):
    """zsh marks its prompt, then clears from there on and draws it. That takes the marks of this line away."""
    p = f"{A}\r\033[0m\033[J% "; s.write(f"\033[H\033[2J{p}")
    s.write(f"x\r\n{C}out\r\n{D}{p}"); s.same("one line", (s.range(), s.output()), ("[1] [1]", "out\n"))
    s.write(f"true\r\n{C}{D}{p}"); s.same("nothing", s.range(), "[] []"); s.same("both count", s.get("#{pane_command_count}"), "2")
    s.write(f"y\r\n{C}no end{D}\r\n{p}"); s.same("no newline", s.output(), "no end\n")
    s.write("c" * 90 + f"\r\n{C}" + "w" * 45 + f"\r\nlast\r\n{D}{p}")
    for cols in (40, 30, 60, 100, 20, 40): s.run("resize-window", "-x", str(cols), "-y", "10"); s.same(f"{cols} columns", s.output(), "w" * 45 + "\nlast\n")
    s.write(f"true\r\n{C}{D}{p}")
    for cols in (20, 100, 40): s.run("resize-window", "-x", str(cols), "-y", "10"); s.same(f"nothing, {cols} columns", s.range(), "[] []")
    s.write(f"sleep\r\n{C}"); s.same("runs, nothing yet", s.range(), "[] []"); s.write("now\r\n"); s.same("runs", s.output(), "now\n"); s.write(f"{D}{p}"); s.same("has run", s.output(), "now\n")
    s.write(f"\033[A\033[2K\033[A\033[2K% z\r\n{C}rest\r\n{D}{p}"); s.same("after lines that a program wiped", s.output(), "rest\n")
    s.write(f"clear\r\n{C}\033[H\033[2J{D}{p}"); s.same("clear", s.range(), "[] []"); s.write(f"e\r\n{C}new\r\n{D}{p}"); s.same("after clear", s.output(), "new\n")
def columns(s):
    s.write("\033[H\033[2J0123456789\r\nabcdefghij\r\nxyz"); cap = lambda *a: s.run("capture-pane", "-p", *a)
    s.same("columns", cap("-S", "0.2", "-E", "1.4"), "23456789\nabcd\n"); s.same("one line", cap("-S", "1.3", "-E", "1.6"), "def\n"); s.same("nothing", cap("-S", "1.6", "-E", "1.3"), "\n")
    s.same("past the end", cap("-S", "0.8", "-E", "0.9999"), "89\n"); s.same("a format", cap("-S", "#{e|-:2,1}.8", "-E", "1"), "ij\n"); s.same("a column in history", cap("-S", "-1.3", "-E", "0.3"), "dy\n012\n"); s.same("above it", cap("-S", "-5.3", "-E", "0.3"), "ready\n012\n")
    whole = cap(); s.same("not a column", [cap("-S", x) for x in ("0.x", "0.-1", ".", "0.", "0.1.2")], [whole] * 5); s.same("turned round", cap("-S", "1.2", "-E", "0.3"), "0123456789\nabcdefghij\n")
MANUAL = r'''set-environment -g PS0 '\e]133;C\a'
set-environment -g PROMPT_COMMAND "printf \
  '\\033]133;D;%s\\007\\033]133;A\\007' \"\$?\""
'''
def manual(s):
    """The lines for bash in the manual, as a file."""
    with open(s.folder + "/lines", "w") as f: f.write(MANUAL)
    s.run("source-file", s.folder + "/lines"); s.run("new-window", BASH); s.until("#{?pane_command_end_time,1,0}", "1"); s.type("echo from the manual; (exit 9)", 9); s.same("output", s.output(), "from the manual\n")
def version(s): s.same("a name of its own", bool(s.get("#{kmux_version}")), True); s.same("in a file", s.get("#{?kmux_version,kmux,tmux}"), "kmux")
def reference(s):
    """What the same means in tmux, so that programs for both know."""
    s.write("\033[H\033[2J0123456789\r\nabcdefghij"); s.same("columns", s.run("capture-pane", "-p", "-S", "0.2", "-E", "1.4"), s.run("capture-pane", "-p")); s.same("formats", s.get(f"[#{{kmux_version}}] [#{{pane_command_count}}] [{START}] [{END}]"), "[] [] [] []")

def main():
    with open("/sys/class/dmi/id/product_name") as f:
        if f.read().strip() != "BashOS-Disposable": sys.exit("marks.py: only in the test VM")
    tmux, kmux = sys.argv[1:3]; root = tempfile.mkdtemp(prefix="marks.")
    cases = {"shell": (shell, lambda f: Server(kmux, f, BASH)), "lines": (lines, lambda f: Server(kmux, f, BASH)), "limited": (limited, lambda f: Limited(kmux, f, BASH)),
             "raw": (raw, lambda f: Raw(kmux, f)), "cleared": (cleared, lambda f: Raw(kmux, f)), "columns": (columns, lambda f: Raw(kmux, f)), "manual": (manual, lambda f: Server(kmux, f, "exec sleep 1000", env={})), "version": (version, lambda f: Raw(kmux, f)), "reference": (reference, lambda f: Raw(tmux, f))}
    def one(name):
        run, make = cases[name]; s = make(f"{root}/{name}")
        try: run(s)
        except Exception as e: s.problems.append(f"{type(e).__name__}: {e}")
        s.close(); return s.problems
    bad = 0
    with ThreadPoolExecutor(len(cases)) as pool:
        for name, problems in zip(cases, pool.map(one, cases)):
            print(f"{'FAIL' if problems else 'PASS'} {name}"); bad += bool(problems)
            for p in problems: print("    " + p)
    print(f"marks: {len(cases) - bad} good, {bad} bad"); return bool(bad)
class Limited(Server):
    """With a short history. The limit counts for panes made after it is set."""
    def __init__(self, binary, folder, command):
        super().__init__(binary, folder, "exec sleep 1000"); self.run("set", "-g", "history-limit", "100"); self.run("new-window", command); self.run("kill-window", "-a")
sys.exit(main())
