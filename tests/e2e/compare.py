#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""compare.py REFERENCE CANDIDATE [GROUP ...]

Does the same things with tmux and with kmux and shows where the results differ. An attached client runs
in a pane of a third server, always the reference, so that its real screen can be read. Only for a VM:
the programs under test start shells. Exit status: 0 the same, 1 differences."""
import difflib, os, re, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

def visible(line):
    """The line with its colours, without the text colour of blanks: nobody can see it, and it depends on how
    a blank was drawn."""
    out, state, shown = [], {}, None
    for part in re.findall(r"\033\[[\d;:]*m|.", line):
        if part.startswith("\033["):
            n = part[2:-1].replace(":", ";").split(";"); i = 0
            while i < len(n):
                v = int(n[i] or 0); size = 1
                if v in (38, 48, 58): size = 5 if n[i + 1:i + 2] == ["2"] else 3
                if v == 0: state = {}
                elif v in (39, 49, 59): state.pop({39: "fg", 49: "bg", 59: "us"}[v], None)
                elif v == 38 or 30 <= v < 38 or 90 <= v < 98: state["fg"] = ";".join(n[i:i + size])
                elif v == 48 or 40 <= v < 48 or 100 <= v < 108: state["bg"] = ";".join(n[i:i + size])
                elif v == 58: state["us"] = ";".join(n[i:i + size])
                elif 21 < v < 30: [state.pop(k, None) for k in ({22: (1, 2), 24: (4,)}.get(v, (v - 20,)))]
                else: state[v] = str(v)
                i += size
            continue
        drawn = {str(k): v for k, v in state.items() if not (k == "fg" and part == " " and not {4, 7, 9} & state.keys())}
        if drawn != shown: out.append("<" + " ".join(v for _, v in sorted(drawn.items())) + ">"); shown = drawn
        out.append(part)
    return "".join(out)

class Side:
    def __init__(self, name, binary, outer, folder):
        self.name, self.binary, self.outer = name, binary, outer
        self.folder = folder; self.log = []
        os.makedirs(folder); self.config = os.path.join(folder, "conf")
        with open(self.config, "w") as f:
            f.write("set -g status-right ''\nset -g default-shell /bin/sh\nset -g window-size latest\n"
                    # Names follow the program in front after a while, so they depend on timing. See renaming().
                    "set -g automatic-rename off\n")
        self.env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": folder, "TMUX_TMPDIR": folder,
                    "TERM": "xterm-256color", "PS1": "$ ", "SHELL": "/bin/sh"}
        # A build with checks writes what it finds here. Clients leave small things to exit(), as tmux does.
        self.env["ASAN_OPTIONS"] = self.env["UBSAN_OPTIONS"] = f"detect_leaks=0:log_path={folder}/check"
        self.outer_env = dict(self.env, TMUX_TMPDIR=folder + "/outer"); os.makedirs(folder + "/outer")
        self.command = [binary, "-f", self.config]

    def clean(self, text):
        text = text.replace(self.folder, "FOLDER").replace(self.binary, "PROGRAM")
        text = re.sub(r"\bkmux-(\d+)", r"tmux-\1", text)
        text = re.sub(r"(usage: |^|err: )kmux\b", r"\1tmux", text, flags=re.M)
        text = re.sub(r"[A-Z][a-z]{2} [A-Z][a-z]{2} [ \d]\d \d\d:\d\d:\d\d \d{4}", "DATE", text)
        text = re.sub(r"/dev/pts/\d+", "TTY", text)
        return text

    def note(self, title, text): self.log += [f"--- {title}"] + self.clean(text).splitlines()

    def run(self, *args, show=True, stdin=None):
        """One command, as a person would type it."""
        try:
            r = subprocess.run([*self.command, *args], env=self.env, cwd=self.folder, capture_output=True, text=True,
                               errors="replace", timeout=10, input=stdin, stdin=None if stdin is not None else subprocess.DEVNULL)
            out, err, status = r.stdout, r.stderr, r.returncode
        except subprocess.TimeoutExpired as e:
            out, err, status = (e.stdout or b"").decode(errors="replace"), "", "TIMEOUT"
        if show:
            self.note("run " + " ".join(args), "".join("out: " + l + "\n" for l in out.splitlines()) +
                      "".join("err: " + l + "\n" for l in err.splitlines()) + f"status {status}")
        return out

    def out(self, *args):
        return subprocess.run([self.outer, "-f/dev/null", *args], env=self.outer_env, capture_output=True, text=True, timeout=10).stdout

    def open(self, *args, cols=80, rows=24):
        """A terminal with this command in it, seen through the outer server."""
        line = " ".join("'" + a.replace("'", "'\\''") + "'" for a in [*self.command, *args])
        environment = [x for k in ("TMUX_TMPDIR", "HOME", "PS1", "LC_CTYPE", "SHELL", "ASAN_OPTIONS", "UBSAN_OPTIONS") for x in ("-e", f"{k}={self.env[k]}")]
        self.out("new-session", "-d", "-x", str(cols), "-y", str(rows), *environment,
                 f"unset TMUX TMUX_PANE; cd {self.folder}; {line}; echo status $?; exec sleep 1000")
        self.out("set", "-g", "status", "off"); self.out("set", "-g", "escape-time", "0")
        # What is typed before the client has the terminal would be echoed on the main screen.
        end = time.time() + 5
        while time.time() < end and self.out("display-message", "-p", "#{alternate_on}").strip() != "1": time.sleep(0.05)

    def keys(self, *keys): self.out("send-keys", *keys); self.settle()
    def text(self, text): self.out("send-keys", "-l", text); self.settle()

    def settle(self, limit=4.0):
        """Waits until the picture has not changed for a moment."""
        end = time.time() + limit; last = None; since = time.time()
        while time.time() < end:
            now = self.out("capture-pane", "-pe") + self.out("display-message", "-p", "#{cursor_x},#{cursor_y}")
            if now != last: last, since = now, time.time()
            elif time.time() - since > 0.25: return
            time.sleep(0.04)

    def screen(self, title, styles=False):
        self.settle()
        text = self.out("capture-pane", "-p", *(["-e"] if styles else []))
        state = self.out("display-message", "-p", "cursor #{cursor_x},#{cursor_y} visible #{cursor_flag} alternate #{alternate_on} "
                         "mouse #{mouse_any_flag} keypad #{keypad_flag}")
        self.note("screen " + title, "".join("|" + (visible(l) if styles else l) + "\n" for l in text.splitlines()) + state)

    def close(self): self.out("kill-server"); self.run("kill-server", show=False)

class Control:
    """A client in control mode, as a program such as Kilix uses it."""
    def __init__(self, side, *args, flag="-C"):
        self.side = side; self.data = b""
        self.process = subprocess.Popen([*side.command, flag, *args], env=side.env, cwd=side.folder, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        os.set_blocking(self.process.stdout.fileno(), False)

    def read(self, quiet=0.3, limit=4.0):
        end = time.time() + limit; since = time.time()
        while time.time() < end and (not self.data or time.time() - since < quiet): # something always comes
            new = self.process.stdout.read()
            if new: self.data += new; since = time.time()
            elif new == b"": break # it has gone
            time.sleep(0.02)
        text, self.data = self.data.decode(errors="replace"), b""
        return text

    def show(self, title, **wait):
        """What came: output of each pane in one piece, since its parts depend on timing, then the rest."""
        output, rest = {}, []
        for line in self.read(**wait).splitlines():
            m = re.match(r"%(?:extended-)?output (%\d+) (?:\d+ : )?(.*)", line)
            if m: output[m[1]] = output.get(m[1], "") + m[2]; continue
            line = re.sub(r"^(%(?:begin|end|error)) \d+ \d+ ", r"\1 T N ", line)
            rest.append(re.sub(r"client-\d+", "client-PID", line))
        self.side.note("control " + title, "".join(f"{k} wrote {v}\n" for k, v in sorted(output.items())) + "\n".join(rest))

    def send(self, line, **wait):
        self.process.stdin.write(line.encode() + b"\n"); self.process.stdin.flush(); self.show(line, **wait)

    def end(self, title="end"):
        self.process.stdin.close()
        try: status = self.process.wait(5)
        except subprocess.TimeoutExpired: self.process.kill(); status = "TIMEOUT"
        self.show(title); self.side.note("control status", str(status))

GROUPS = {}
def group(f): GROUPS[f.__name__] = f; return f

@group
def commands(s):
    s.run("list-sessions"); s.run("-V", show=False)
    s.run("has-session", "-t", "none"); s.run("bad-command"); s.run("-Z")
    s.run("new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat")
    s.run("list-sessions"); s.run("ls", "-F", "#{session_name} #{session_windows} #{session_attached} #{session_id}")
    s.run("has-session", "-t", "one"); s.run("has-session", "-t", "none"); s.run("new-session", "-d", "-s", "one")
    s.run("new-session", "-d", "-s", "two", "-x", "100", "-y", "30", "cat"); s.run("new-session", "-d", "cat")
    s.run("ls", "-F", "#{session_id} #{session_name} #{window_width}x#{window_height} #{window_name}")
    s.run("kill-session", "-t", "two"); s.run("ls", "-F", "#{session_name}")
    s.run("kill-session", "-t", "two"); s.run("nosuch", ";", "ls"); s.run("ls", "-F", "x", ";", "has-session", "-t", "one")
    s.run("kill-server"); time.sleep(0.5); s.run("list-sessions"); s.run("kill-server") # it needs a moment to go

@group
def attach(s):
    s.run("attach-session"); s.run("new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat")
    s.run("attach-session"); s.open("attach-session", "-t", "one"); s.screen("attached", styles=True)
    s.run("ls", "-F", "#{session_name} #{session_attached}")
    s.run("list-clients", "-F", "#{client_width}x#{client_height} #{client_session} #{client_termname} #{client_utf8}")
    s.text("hello world"); s.keys("Enter"); s.screen("typed", styles=True)
    s.keys("C-b", "d"); s.screen("detached with a key"); s.run("ls", "-F", "#{session_name} #{session_attached}")
    s.close()

@group
def detach(s):
    s.run("new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat"); s.open("attach-session")
    s.settle(); s.run("detach-client", "-s", "one"); s.screen("detached by command"); s.run("detach-client"); s.close()

@group
def program_ends(s):
    s.open("new-session", "-s", "x", "read a; echo $a; read b; exit 3"); s.settle(); s.keys("one", "Enter"); s.screen("running", styles=True)
    s.keys("two", "Enter"); s.screen("ended"); s.run("ls"); s.close()

@group
def server_killed(s):
    s.run("new-session", "-d", "-s", "one", "cat"); s.open("attach-session"); s.settle(); s.run("kill-server"); s.screen("server gone"); s.close()

@group
def shell_and_size(s):
    s.open("new-session", "sh"); s.settle(); s.text("stty size; tty >/dev/null && echo is a tty; echo $TERM $TMUX_PANE"); s.keys("Enter")
    s.screen("in a shell"); s.out("resize-window", "-x", "60", "-y", "15"); s.screen("smaller", styles=True)
    s.text("stty size"); s.keys("Enter"); s.screen("size after"); s.out("resize-window", "-x", "100", "-y", "30"); s.screen("larger", styles=True)
    s.text("i=0; while [ $i -lt 60 ]; do i=$((i+1)); echo line $i; done"); s.keys("Enter"); s.screen("scrolled")
    s.text("printf '\\033[1;31mred\\033[0m \\033[44mblue\\033[0m \\303\\244\\346\\274\\242\\n'"); s.keys("Enter"); s.screen("colours", styles=True)
    s.close()

@group
def two_clients(s):
    s.run("new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat"); s.open("attach-session"); s.settle()
    s.open("attach-session", cols=70, rows=20); s.settle(); s.run("ls", "-F", "#{session_attached} #{window_width}x#{window_height}")
    s.text("both"); s.screen("second"); s.run("detach-client", "-s", "one"); s.screen("both gone"); s.close()

@group
def control(s):
    c = Control(s, "new-session", "-s", "one", "-x", "80", "-y", "24", "cat"); c.show("start")
    for line in ("list-sessions -F '#{session_name} #{session_attached}'", "display-message -p '#{client_flags} #{client_control_mode}'",
                 "nosuch", "list-windows -t nosuch", "display-message -p 'a", "send-keys 'hello' Enter", "send-keys 'back\\\\slash' Tab x Enter",
                 "new-window -n two cat", "split-window cat", "rename-window three", "select-window -t 0", "resize-pane -t one:1.0 -y 5",
                 "refresh-client -C 100x40", "refresh-client -C @1:90x30", "refresh-client -C bad", "list-windows -F '#{window_id} #{window_width}x#{window_height}'",
                 "select-pane -t one:1.0", "resize-pane -Z -t one:1.0", "kill-pane -t one:1.1", "swap-window -s 0 -t 1", "rename-session uno",
                 "new-session -d -s other cat", "rename-window -t other: elsewhere", "kill-session -t other", "kill-window -t uno:two", "display-message shown"):
        c.send(line)
    c.send("set-buffer -b mine text"); c.send("delete-buffer -b mine")
    c.send("list-sessions -F x ; list-windows -F y"); c.send("run-shell 'echo from a job'")
    c.send("new-window -d 'printf last; exec sleep 0.3'", quiet=0.7); c.send("detach-client"); c.end(); s.run("ls", "-F", "#{session_name}"); s.run("kill-server", show=False)

@group
def control_flow(s):
    s.run("new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat"); c = Control(s, "attach-session", "-t", "one", flag="-C"); c.show("start")
    c.send("refresh-client -A '%0:off'"); c.send("send-keys unseen Enter"); c.send("refresh-client -A '%0:on'"); c.send("send-keys seen Enter")
    c.send("refresh-client -A '%0:pause'"); c.send("send-keys paused Enter"); c.send("refresh-client -A '%0:continue'"); c.send("send-keys again Enter")
    c.send("refresh-client -f no-output"); c.send("send-keys quiet Enter"); c.send("refresh-client -f '!no-output'"); c.send("send-keys loud Enter")
    c.send("refresh-client -f pause-after=1"); c.send("send-keys extended Enter"); c.send("refresh-client -f '!pause-after'")
    c.send("refresh-client -B 'name::#{session_name}-#{window_index}'", quiet=1.6); c.send("refresh-client -B 'all:%*:#{pane_id}'", quiet=1.6)
    c.send("rename-session uno", quiet=1.6); c.send("refresh-client -B name"); c.send("rename-session one", quiet=1.6)
    c.send("respawn-pane -k 'printf %5000s\\\\n x | tr \" \" y; exec cat'", quiet=0.6); c.send("list-clients -F '#{client_control_mode} #{client_session}'")
    c.send(""); c.end("empty line"); s.run("ls", "-F", "#{session_name} #{session_attached}")
    c = Control(s, "attach-session", "-t", "one"); c.show("second start"); c.end("input ends"); c = Control(s, "list-sessions", "-F", "#{session_name}"); c.end("one command")
    c = Control(s, "attach-session", "-t", "one"); c.show("third start"); s.run("kill-server"); c.show("server killed"); c.end()

@group
def renaming(s):
    s.run("new-session", "-d", "-s", "one", "cat"); s.run("set", "-g", "automatic-rename", "on"); s.open("attach-session")
    # A name is looked at again when the program writes something.
    s.run("new-window", "exec cat"); time.sleep(0.7); s.run("send-keys", "-t", "one:0", "x", "Enter"); s.run("send-keys", "-t", "one:1", "x", "Enter")
    time.sleep(1.5); s.run("list-windows", "-F", "#{window_index} #{window_name}")
    s.run("rename-window", "mine"); time.sleep(1); s.run("list-windows", "-F", "#{window_index} #{window_name}"); s.screen("names"); s.close()

def main():
    reference, candidate, *names = sys.argv[1:]
    with open("/sys/class/dmi/id/product_name") as f:
        if f.read().strip() != "BashOS-Disposable": sys.exit("compare.py: only in the test VM")
    root = tempfile.mkdtemp(prefix="e2e."); names = names or list(GROUPS)
    def one(job):
        name, (side, binary) = job; s = Side(side, binary, reference, f"{root}/{name}-{side}")
        try: GROUPS[name](s)
        except Exception as e: s.note("stopped", f"{type(e).__name__}: {e}")
        finally:
            try: s.close(); time.sleep(0.3)
            except Exception: pass
            for name in sorted(os.listdir(s.folder)):
                if name.startswith("check."):
                    with open(f"{s.folder}/{name}", errors="replace") as f: s.note("memory check", "\n".join(f.read().splitlines()[:40]))
        return s.log
    jobs = [(name, side) for name in names for side in (("tmux", reference), ("kmux", candidate))]
    # Each has its own servers and folder, and mostly waits.
    with ThreadPoolExecutor(24) as pool: logs = dict(zip(((n, s[0]) for n, s in jobs), pool.map(one, jobs)))
    different = 0
    for name in names:
        both = logs[name, "tmux"], logs[name, "kmux"]; steps = sum(l.startswith("--- ") for l in both[0])
        diff = list(difflib.unified_diff(*both, "tmux", "kmux", lineterm="", n=2)); different += bool(diff)
        print(f"{'DIFFERENT' if diff else 'SAME'} {name}: {steps} steps")
        if diff: print("\n".join("    " + l for l in diff[:80]))
    print(f"groups the same: {len(names) - different}, different: {different}")
    return bool(different)
sys.exit(main())
