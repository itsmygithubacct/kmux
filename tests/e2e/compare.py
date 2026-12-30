#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""compare.py REFERENCE CANDIDATE [GROUP ...]

Does the same things with tmux and with kmux and shows where the results differ. An attached client runs
in a pane of a third server, always the reference, so that its real screen can be read. Only for a VM:
the programs under test start shells. Exit status: 0 the same, 1 differences."""
import difflib, os, re, signal, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

def visible(line, state):
    """The line with its colours, where state is what the lines before left, without the text colour of blanks: nobody can see it, and it depends on how
    a blank was drawn."""
    out, shown = [], None
    for part in re.findall(r"\033\[[\d;:]*m|.", line):
        if part.startswith("\033["):
            n = part[2:-1].replace(":", ";").split(";"); i = 0
            while i < len(n):
                v = int(n[i] or 0); size = 1
                if v in (38, 48, 58): size = 5 if n[i + 1:i + 2] == ["2"] else 3
                if v == 0: state.clear()
                elif v in (39, 49, 59): state.pop({39: "fg", 49: "bg", 59: "us"}[v], None)
                elif v == 38 or 30 <= v < 38 or 90 <= v < 98: state["fg"] = ";".join(n[i:i + size])
                elif v == 48 or 40 <= v < 48 or 100 <= v < 108: state["bg"] = ";".join(n[i:i + size])
                elif v == 58: state["us"] = ";".join(n[i:i + size])
                elif 21 < v < 30: [state.pop(k, None) for k in ({22: (1, 2), 24: (4,)}.get(v, (v - 20,)))]
                else: state[v] = str(v)
                i += size
            continue
        drawn = {str(k): v for k, v in state.items() if not (k in ("fg", 1, 2, 3) and part == " " and not {4, 7, 9} & state.keys())}
        if drawn != shown: out.append("<" + " ".join(v for _, v in sorted(drawn.items())) + ">"); shown = drawn
        out.append(part)
    # Blanks without a colour at the end: one draws them, the other leaves them out.
    text = "".join(out)
    return text if shown else re.sub(r"(<>)? *$", "", text)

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
        # The number of a terminal can have one digit or two, which moves what is behind it.
        return "\n".join(re.sub(r"([ ─])\1+", r"\1", re.sub(r"/dev/pts/\d+", "TTY", l)) if "/dev/pts/" in l else l for l in text.split("\n"))

    def note(self, title, text): self.log += [f"--- {self.clean(title)}"] + self.clean(text).splitlines()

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

    def open(self, *args, cols=80, rows=24, before="", alternate=True):
        """A terminal with this command in it, seen through the outer server. before: variables only for the command."""
        line = " ".join("'" + a.replace("'", "'\\''") + "'" for a in [*self.command, *args])
        environment = [x for k in ("TMUX_TMPDIR", "HOME", "PS1", "LC_CTYPE", "SHELL", "ASAN_OPTIONS", "UBSAN_OPTIONS") for x in ("-e", f"{k}={self.env[k]}")]
        self.out("new-session", "-d", "-x", str(cols), "-y", str(rows), *environment,
                 f"unset TMUX TMUX_PANE; cd {self.folder}; {before} {line}; echo status $?; exec sleep 1000")
        self.out("set", "-g", "status", "off"); self.out("set", "-g", "escape-time", "0")
        # What is typed before the client has the terminal would be echoed on the main screen.
        end = time.time() + (5 if alternate else 0.5)
        while time.time() < end and self.out("display-message", "-p", "#{alternate_on}").strip() != "1": time.sleep(0.05)

    def keys(self, *keys):
        self.out("send-keys", *keys)
        if keys[-1] == "Escape": time.sleep(0.6)  # not M- and the next key, also while the terminal still has a question to answer
        self.settle()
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
        text = self.out("capture-pane", "-p", *(["-eN"] if styles else []))
        state = self.out("display-message", "-p", "cursor #{cursor_x},#{cursor_y} visible #{cursor_flag} alternate #{alternate_on} "
                         "mouse #{mouse_any_flag} keypad #{keypad_flag}")
        colours = {}
        self.note("screen " + title, "".join("|" + (visible(l, colours) if styles else l) + "\n" for l in text.splitlines()) + state)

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
    s.run("display-message", "-p", "#{buffer_mode_format} #{client_mode_format} #{tree_mode_format}")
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

def panes(s, *more, cols=80, rows=24):
    """A window with three panes full of text, wide characters among it."""
    s.run("new-session", "-d", "-s", "one", "-x", str(cols), "-y", str(rows), "printf 'aaa\\346\\274\\242%.0s' $(seq 400); exec cat", show=False)
    for flag, letter in (("-h", "b"), ("-v", "c")):
        s.run("split-window", flag, "printf '%s\\346\\274\\242%.0s' $(yes " + letter * 3 + " | head -400); exec cat", show=False)
    for args in more: s.run(*args)

@group
def borders(s):
    panes(s); s.open("attach-session"); s.screen("three panes", styles=True)
    for lines in ("double", "heavy", "simple", "number", "spaces", "single"): s.run("set", "-g", "pane-border-lines", lines, show=False); s.screen(lines, styles=True)
    s.run("set", "-g", "pane-border-indicators", "both"); s.screen("arrows", styles=True)
    s.run("select-pane", "-t", "0"); s.run("kill-pane", "-t", "2"); s.screen("two panes in halves", styles=True)
    s.run("set", "-g", "pane-active-border-style", "fg=red,bg=blue"); s.run("set", "-p", "-t", "1", "pane-border-style", "fg=#{?pane_active,cyan,magenta}")
    s.screen("styles", styles=True); s.run("select-pane", "-m", "-t", "1"); s.screen("marked", styles=True); s.close()

@group
def border_status(s):
    panes(s, ("set", "-g", "pane-border-status", "top")); s.open("attach-session"); s.screen("top", styles=True)
    s.run("set", "-g", "pane-border-format", "#[fg=red]#{pane_index}#[align=right,fg=green]\u6f22 right #[align=centre,bg=blue]mid"); s.screen("format", styles=True)
    s.run("set", "-g", "pane-border-status", "bottom"); s.screen("bottom", styles=True)
    s.run("set", "-g", "pane-border-lines", "double"); s.run("set", "-g", "status-position", "top"); s.screen("status on top", styles=True)
    s.run("resize-pane", "-Z"); s.screen("zoomed", styles=True); s.close()

@group
def floating(s):
    panes(s, ("new-pane", "-x", "30", "-y", "8", "-X", "20", "-Y", "5", "cat")); s.open("attach-session"); s.screen("one", styles=True)
    s.run("new-pane", "-x", "20", "-y", "6", "-X", "35", "-Y", "9", "cat"); s.screen("two", styles=True)
    s.run("set", "-p", "pane-border-status", "top-floating"); s.run("set", "-p", "pane-border-lines", "heavy"); s.screen("own options", styles=True)
    s.run("select-pane", "-t", "0"); s.screen("another is active", styles=True); s.run("resize-pane", "-Z"); s.screen("zoomed", styles=True); s.close()

@group
def scroll_bars(s):
    panes(s, ("set", "-g", "pane-scrollbars", "on")); s.open("attach-session"); s.screen("on", styles=True)
    s.run("set", "-g", "pane-scrollbars-style", "width=2,pad=1,fg=red"); s.screen("style", styles=True)
    s.run("set", "-g", "pane-scrollbars-position", "left"); s.screen("left", styles=True)
    s.run("split-window", "printf '\\033[?1049hfull screen'; exec cat"); s.screen("alternate screen", styles=True)
    s.run("set", "-g", "pane-scrollbars", "modal"); s.screen("modal", styles=True); s.run("set", "-g", "pane-scrollbars", "auto-hide"); s.screen("hidden", styles=True)
    s.run("set", "-g", "pane-scrollbars-timeout", "60000"); s.run("set", "-g", "mouse", "on"); s.run("set", "-g", "pane-scrollbars-position", "right"); s.settle()
    s.text("\033[<35;80;3M"); s.screen("shown under the mouse", styles=True); s.close()

@group
def status_lines(s):
    panes(s, ("set", "-g", "status", "3")); s.open("attach-session"); s.screen("three", styles=True)
    s.run("set", "-g", "message-line", "1"); s.run("display-message", "-d", "0", "a message \u6f22"); s.screen("message", styles=True); s.keys("x")
    s.run("set", "-g", "status-position", "top"); s.screen("top", styles=True); s.run("display-message", "-d", "0", "above"); s.screen("message on top", styles=True); s.keys("x")
    s.run("set", "-g", "status", "off"); s.screen("none", styles=True); s.run("display-message", "-d", "0", "without a line"); s.screen("message over a pane", styles=True); s.keys("x"); s.close()

@group
def links(s):
    s.run("set", "-g", "terminal-features", "xterm*:hyperlinks", ";", "new-session", "-d", "-s", "one", "-x", "80", "-y", "24",
          "printf '\\033]8;;http://one\\033\\\\one\\033]8;;\\033\\\\ no \\033]8;id=x;http://two\\033\\\\two\\033]8;;\\033\\\\\\n'; exec cat")
    s.run("split-window", "-h", "printf '\\033]8;id=x;http://two\\033\\\\again\\033]8;;\\033\\\\'; exec cat"); s.open("attach-session"); s.settle()
    s.note("links", "\n".join(re.sub(r"tmux[0-9A-F]+", "ID", l) for l in s.out("capture-pane", "-pe").splitlines()[:2])); s.close()

@group
def window_styles(s):
    panes(s, ("set", "-g", "window-style", "fg=colour244,bg=colour235,dim=30"), ("set", "-g", "window-active-style", "bg=black")); s.open("attach-session")
    s.screen("styles", styles=True); s.run("select-pane", "-t", "0"); s.screen("other pane", styles=True); s.run("select-pane", "-t", "1", "-P", "bg=red"); s.screen("one pane", styles=True)
    s.run("split-window", "printf '\\033]11;#102030\\007\\033]4;1;#ff00ff\\007\\033[31mred \\033[1mbold\\033[0m plain'; exec cat"); s.screen("palette", styles=True); s.close()

@group
def larger_window(s):
    panes(s, ("set", "-g", "window-size", "manual"), ("resize-window", "-x", "120", "-y", "40")); s.open("attach-session"); s.screen("follows the cursor", styles=True)
    s.run("select-pane", "-t", "0"); s.screen("first pane", styles=True)
    for way in ("-R", "-D", "-U", "-L"): s.run("refresh-client", "-t", "#{client_name}", way, "7", show=False); s.keys("C-b", "S-Right" if way == "-R" else "S-Down"); s.screen(way, styles=True)
    s.run("resize-window", "-x", "50", "-y", "15"); s.screen("smaller", styles=True); s.run("set", "-g", "fill-character", "#[fg=red]x"); s.screen("fill", styles=True); s.close()

def list_setup(s, *more, cols=80, rows=24):
    """Two sessions with windows and panes whose names and texts do not depend on time, and a client on the first."""
    s.run("new-session", "-d", "-s", "one", "-n", "first", "-x", "80", "-y", "24", "echo pane A; exec cat", show=False)
    s.run("new-window", "-d", "-t", "one:", "-n", "second", "echo pane B; exec cat", show=False)
    s.run("split-window", "-d", "-t", "one:second", "echo pane C; exec cat", show=False)
    s.run("new-session", "-d", "-s", "two", "-n", "third", "-x", "80", "-y", "24", "echo pane D; exec cat", show=False)
    for pane, title in (("one:0.0", "ta"), ("one:1.0", "tb"), ("one:1.1", "tc"), ("two:0.0", "td")): s.run("select-pane", "-t", pane, "-T", title, show=False)
    s.run("set", "-g", "display-time", "0", show=False)  # messages stay until a key, whatever the load
    for line in more: s.run(*line, show=False)
    s.open("attach-session", "-t", "one", cols=cols, rows=rows); s.settle()

def handled(s):
    """The server has done what the keys asked for. With memory checks and a long list it can take longer than settle() waits."""
    s.run("display-message", "-p", "", show=False)

def pressed(s, *keys, styles=False):
    """Each key alone, with the screen after it."""
    for key in keys: s.keys(key); handled(s); s.screen("after " + key, styles=styles)

MODE = "#{pane_mode} #{pane_in_mode} #{window_zoomed_flag}"

@group
def tree_keys(s):
    list_setup(s); s.run("choose-tree"); s.screen("choose-tree", styles=True); s.run("display-message", "-p", MODE)
    pressed(s, "Down", "Right", "Down", "Right", "Down", "Down", "Left", "Left", "Up", "End", "Home", "M-+", "M--", styles=True)
    pressed(s, "v", "v", "v", "O", "O", "O", "r", "n", "n", "t", "Down", "t", "T", "C-t", "T", "<", ">", "H", "F1", "q", "q"); s.run("display-message", "-p", MODE); s.close()

@group
def tree_choose(s):
    list_setup(s); s.run("choose-tree", "-Zw"); s.screen("choose-tree -Zw", styles=True); s.run("display-message", "-p", MODE)
    pressed(s, "Down", "Down", "Enter"); s.run("display-message", "-p", MODE + " #{window_name}"); s.run("choose-tree", "-s", "set -g @chosen '%%'"); pressed(s, "1"); s.screen("chosen"); s.run("show", "-gv", "@chosen")
    s.run("choose-tree", "-F", "#{session_name}/#{window_index}/#{pane_index} #{tree_mode_format}", "-K", "#{line}", "-O", "name", "-r", "-w"); s.screen("own format"); pressed(s, "q")
    s.run("choose-tree", "-N"); s.screen("no preview"); pressed(s, "q"); s.run("choose-tree", "-O", "bad"); s.run("choose-tree", "-f", "#{==:#{window_name},third}"); s.screen("filter"); pressed(s, "q")
    s.run("choose-tree", "-f", "0"); s.screen("filter without matches"); pressed(s, "c", "q"); s.run("choose-tree", "-h"); pressed(s, "Right", "q"); s.close()

@group
def tree_prompts(s):
    list_setup(s); s.run("choose-tree", "-w"); s.keys("C-s"); s.screen("search", styles=True); s.text("third"); s.keys("Enter"); s.screen("found"); pressed(s, "n", "N")
    s.keys("f"); s.text("#{==:#{window_name},second}"); s.keys("Enter"); s.screen("filtered", styles=True); s.keys("f"); s.screen("filter again"); s.keys("Escape"); pressed(s, "c")
    pressed(s, "Home", "Down", "Down", "Down", "x"); s.keys("n"); s.screen("not killed"); s.keys("x", "y"); s.screen("killed"); pressed(s, "End", "t", "Up", "t", "X"); s.keys("n"); s.screen("tagged not killed")
    s.keys(":"); s.screen("command"); s.text("rename-window -t '%%' new"); s.keys("Enter"); s.screen("command ran"); 
    # kmux shows the mark in the status line at once, tmux when it is drawn next.
    tty = s.run("list-clients", "-F", "#{client_name}", show=False).strip()
    for key in ("m", "M"): s.keys(key); s.run("refresh-client", "-t", tty, show=False); s.screen("after " + key)
    pressed(s, "q"); s.run("list-windows", "-a", "-F", "#{session_name} #{window_name}"); s.close()

@group
def tree_follows(s):
    """tmux makes the list again when a client on that window draws its status line."""
    list_setup(s); again = lambda title: (s.run("refresh-client", "-t", tty, show=False), s.screen(title))
    tty = s.run("list-clients", "-F", "#{client_name}", show=False).strip()
    s.run("choose-tree", "-w"); s.settle(); s.run("new-window", "-d", "-t", "two:", "-n", "late", "exec cat"); again("window came")
    s.run("kill-window", "-t", "one:second"); again("window gone"); s.run("rename-session", "-t", "two", "zwei"); again("renamed"); s.keys("End"); s.run("kill-session", "-t", "zwei"); again("session gone"); s.close()

@group
def tree_small(s):
    list_setup(s, cols=30, rows=8); s.run("choose-tree", "-w"); s.screen("small", styles=True); pressed(s, "Down", "Down", "Down", "Down", "F1", "q", "q"); s.close()

@group
def buffer_list(s):
    buffers = [("set-buffer", "-b", "b" + str(i), "text " + str(i) + "\nmore\ttab\033x") for i in range(4)]
    s.run("start-server", show=False); list_setup(s, *buffers); s.run("choose-buffer", "-F", "#{buffer_name} #{buffer_size} #{buffer_sample}"); s.screen("choose-buffer", styles=True); s.run("display-message", "-p", MODE)
    pressed(s, "Down", "O", "O", "r", "t", "d", "End", "d", "h", "F1", "q"); s.keys("C-s"); s.text("more"); s.keys("Enter"); s.screen("found in the data"); s.run("respawn-pane", "-k", "-t", "one:0.0", "stty -echo; " + " ".join(s.command) + " wait-for -S ready; exec cat", show=False); s.run("wait-for", "ready", show=False); s.settle(); s.keys("Enter"); s.screen("pasted"); s.run("list-buffers", "-F", "#{buffer_name}")
    s.run("choose-buffer", "-F", "x", "delete-buffer -b '%%'"); s.keys("Enter"); s.screen("own command"); s.run("list-buffers", "-F", "#{buffer_name}"); s.run("choose-buffer", "-F", "x"); pressed(s, "C-t", "D"); s.run("choose-buffer"); s.screen("no buffers"); s.close()

@group
def buffer_editor(s):
    s.run("start-server", show=False); list_setup(s, ("set-buffer", "-b", "b", "old text"), ("set", "-s", "editor", "sh -c 'printf \"new text\\n\" > $0; read x'"))
    s.run("choose-buffer", "-F", "#{buffer_name} #{buffer_size}"); s.keys("e"); s.settle(); s.run("list-panes", "-F", "#{pane_floating_flag} #{pane_width}x#{pane_height} #{pane_left},#{pane_top} #{pane_active}")
    s.keys("Enter"); time.sleep(0.5); s.screen("edited"); s.run("show-buffer", "-b", "b"); s.keys("q"); s.close()

@group
def client_list(s):
    list_setup(s); f = "#{client_session} #{client_width}"; s.run("choose-client", "-F", f); s.screen("choose-client", styles=True); s.run("display-message", "-p", MODE)
    pressed(s, "O", "O", "O", "O", "t", "F1", "q", "q"); s.run("set", "-g", "status-position", "top"); s.run("set", "-g", "status", "2"); s.run("choose-client", "-F", f); s.screen("status at the top", styles=True); pressed(s, "d")
    s.run("choose-client"); s.close()

@group
def switcher(s):
    list_setup(s); s.run("switch-mode"); s.screen("switch-mode", styles=True); s.run("display-message", "-p", MODE); s.text("tw"); s.screen("typed", styles=True); pressed(s, "C-u", "Down", "Down", "Up", "Escape")
    s.run("switch-mode", "-w"); s.screen("windows", styles=True); s.text("scd"); s.screen("fuzzy", styles=True); s.keys("Enter"); s.screen("switched"); s.run("display-message", "-p", MODE + " #{window_name}")
    s.run("switch-mode", "-Zw", "-F", "#{window_index} #{window_name}", "display-message 'to %%'"); s.text("zzz"); s.screen("nothing"); pressed(s, "Enter", "BSpace", "C-u", "NPage", "PPage", "Enter"); s.close()

@group
def find_window(s):
    list_setup(s)
    for args in (["pane D"], ["-N", "sec"], ["-T", "tc"], ["-C", "pane"], ["-r", "^th"], ["-ri", "^TH"], ["-i", "SEC"], ["-Z", "A"], ["-CN", "first"], ["nothing"], []):
        s.run("find-window", *args); s.screen("find-window " + " ".join(args)); s.run("display-message", "-p", MODE); s.keys("q")
    s.close()

def prompt_setup(s, *options, cols=80, rows=24, pane="cat"):
    s.run("new-session", "-d", "-s", "one", "-x", str(cols), "-y", str(rows), pane, show=False)
    for o in ("escape-time 0", "status-keys emacs", "display-time 0", *options): s.run("set", "-g", *o.split(" ", 1), show=False)
    s.open("attach-session", cols=cols, rows=rows); s.settle()

def result(s, title): s.settle(); s.note(title, s.run("show", "-gqv", "@r", show=False))

def asked(s, title, keys, *args, template="set -g @r '%%'", shot=True, text=None):
    """Opens a prompt with a key, types, and shows the line and then what the command got."""
    s.run("set", "-g", "@r", "none", show=False)
    s.run("bind", "-n", "F1", "command-prompt", *args, *([template] if template else []), show=False); s.keys("F1")
    if text: s.text(text)
    for k in keys:
        s.out("send-keys", *([k] if isinstance(k, str) else k))
        if k == "Escape": time.sleep(0.6)  # not M- and the next key, also while the terminal still has a question to answer
    if shot: s.screen(title, styles=True)
    s.keys("Enter"); result(s, title)

@group
def prompt_emacs(s):
    prompt_setup(s); s.run("set-buffer", "from a buffer\nline two", show=False); asked(s, "empty", [])
    asked(s, "own command", ["r", "e", "f", "Tab"], template=None); s.keys("Escape")
    for name, keys in {"left insert": ["Left", "Left", "X"], "home end": ["Home", "S", "End", "E"], "C-a C-e": ["C-a", "S", "C-e", "E"],
                       "C-b C-f": ["C-b", "C-b", "C-b", "C-f", "X"], "delete": ["Home", "DC", "C-d", "End", "BSpace", "C-h"],
                       "C-u": ["Left", "C-u", "n"], "C-k": ["Left", "Left", "Left", "C-k"], "C-w": ["C-w", "Z"], "C-w twice": ["C-w", "C-w", "C-y", "C-y"],
                       "M-b": ["M-b", "X", "M-b", "M-b", "Y"], "M-f": ["Home", "M-f", "X", "M-f", "M-f", "Y"], "C-Left": ["C-Left", "X", "C-Left", "C-Left", "Y", "C-Right", "Z"],
                       "C-t": ["C-t", "Left", "Left", "Left", "C-t", "Home", "C-t"], "C-y buffer": ["Left", "C-y"], "quoted": ["C-v", "C-a", "C-v", "Escape", "C-v", "BSpace", "C-v"],
                       "unknown": ["C-r", "C-s", "C-o", "M-x", "F5", "PPage", "BTab", "S-Left", "C-j"]}.items():
        asked(s, name, keys, "-I", "one two-three four")
    asked(s, "wide", ["Left", "BSpace", "Left", "X"], text="a\u6f22b\u00e4c\u0301d")
    asked(s, "keypad", [["-H", "1b", "4f", "70"], ["-H", "1b", "4f", "6d"]], text="n")
    s.run("show-prompt-history"); s.close()

@group
def prompt_vi(s):
    prompt_setup(s, "status-keys vi")
    for name, keys in {"insert": ["C-b", "C-f", "C-d", "M-b", "C-a", "S", "C-e", "E", "Left", "C-Left", "Y", "C-w"], "escape": ["Escape"], "h i": ["Escape", "h", "h", "i", "X"],
                       "a": ["Escape", "0", "a", "X"], "A": ["Escape", "0", "A", "X"], "I": ["Escape", "I", "X"], "C": ["Escape", "h", "h", "C", "X"],
                       "s": ["Escape", "0", "s", "X"], "S": ["Escape", "S", "X"], "D": ["Escape", "b", "D"], "d": ["Escape", "b", "d"], "x X": ["Escape", "h", "x", "X"],
                       "b": ["Escape", "b", "b", "i", "Y"], "B": ["Escape", "B", "B", "i", "Y"], "w": ["Escape", "0", "w", "w", "i", "Y"], "W": ["Escape", "0", "W", "W", "i", "Y"],
                       "e": ["Escape", "0", "e", "e", "a", "Y"], "E": ["Escape", "0", "E", "E", "i", "Y"], "p": ["C-w", "Escape", "p", "p"], "keys": ["Escape", "Home", "i", "X", "Escape", "BSpace", "C-h", "DC", "Tab", "z", "$", "x"],
                       "w from space": ["Escape", "0", "e", "l", "w", "i", "Y"], "literal": ["C-v", "Escape", "a"]}.items():
        asked(s, name, keys, "-I", "one two-three  four")
    asked(s, "history", ["Escape", "k", "k", "j", "k"]); asked(s, "q", ["Escape", "q"], "-I", "text"); s.close()

@group
def prompt_flags(s):
    prompt_setup(s); r = "set -g @r '%%'"
    asked(s, "single", ["q"], "-1"); asked(s, "single enter", ["C-m"], "-1"); asked(s, "single control", ["C-c"], "-1"); asked(s, "single arrow", ["Up", "\u00e4"], "-1")
    asked(s, "single input", ["a"], "-1", "-I", "x"); asked(s, "single backspace", ["BSpace"], "-1")
    asked(s, "number", ["7", "8", "x"], "-N", "-I", "5"); asked(s, "number enter", ["1"], "-N"); asked(s, "number move", ["1", "Left"], "-N")
    for k in ("z", "C-a", "M-Up", "F12", "Enter", "Space", "\u00e4", "Escape", "BSpace", "C-Space"): asked(s, "key " + k, [k], "-k")
    asked(s, "backspace exit", ["a", "BSpace", "BSpace"], "-e"); asked(s, "backspace exit C-h", ["C-h"], "-e")
    asked(s, "several", ["a", "Enter", "BSpace", "b"], "-p", "one,two,three", "-I", "1,2", template="set -g @r '%1/%2/%3'")
    asked(s, "literal", [], "-l", "-p", "a,b", "-I", "c,d"); asked(s, "format", [], "-p", "#{session_name} #{client_name}#{prompt_input}-#{prompt_flags}-#{prompt_type}", "-I", "#{pane_id}")
    asked(s, "expanded", ["x"], "-F", template="set -g @r '#{session_name} %%'"); asked(s, "command shown", [], template="set -g @r shown")
    asked(s, "type", ["Tab"], "-T", "search", "-I", "new-w"); asked(s, "commands", ["y"], "-1", template="set -g @r '%1' ; set -ga @r more"); s.run("command-prompt", "-T", "bad")
    s.run("set", "-g", "@r", "", show=False); s.run("bind", "-n", "F1", "command-prompt", "-i", "-p", "(inc)", "-I", "last", "set -ga @r '[%%]'", show=False); s.keys("F1")
    for k in ("C-r", "a", "Left", "b", "C-s", "C-r", "C-u", "C-u", "Up"): s.keys(k); result(s, "incremental " + k)
    s.screen("incremental", styles=True); s.keys("F1"); s.keys("x"); s.keys("Enter"); result(s, "incremental Enter")
    s.text("typed"); s.screen("after", styles=True); s.run("show-prompt-history", "-T", "command"); s.run("clear-prompt-history", "-T", "command"); s.run("showphist"); s.run("clearphist", "-T", "x"); s.close()

@group
def prompt_drawn(s):
    prompt_setup(s, cols=60, rows=15); long = "".join(chr(97 + i % 26) for i in range(90))
    for options in ({}, {"status": "off"}, {"status-position": "top"}, {"status-position": "top", "status": "off"}, {"status": "3", "message-line": "1"}, {"status": "2", "message-line": "4", "status-position": "top"},
                    {"message-style": "bg=red,width=50%,align=centre"}, {"message-style": "bg=red,fill=blue,width=30,align=right"}, {"message-style": "fg=green"},
                    {"message-format": "<#{message}#{?#{==:#{prompt_input},ab},yes,no}>"}, {"prompt-cursor-style": "blinking-bar", "prompt-cursor-colour": "red"}):
        for k, v in options.items(): s.run("set", "-g", k, v, show=False)
        name = " ".join(f"{k}={v}" for k, v in options.items())
        asked(s, "drawn " + name, ["Left"] if "right" in name else [], "-p", "#[bold]label#[default] x", text="ab"); asked(s, "matches " + name, ["Tab"], text="show-"); asked(s, "long " + name, ["Left"] * 5, text=long)
        s.run("display-message", "-d", "0", "a message #[fg=red]red", show=False); s.screen("message " + name, styles=True); s.keys("Space")
        for k in options: s.run("set", "-gu", k, show=False)
    asked(s, "quote at the end", ["C-v"], text=long); asked(s, "no room", [], "-p", long, text="ab"); s.out("resize-window", "-x", "30", "-y", "8"); asked(s, "small", [], text=long); s.close()

@group
def prompt_pane(s):
    prompt_setup(s, rows=20); s.run("split-window", "-h", "cat"); s.run("set-hook", "-g", "pane-prompt-opened", "set -gF @o '#{hook}:#{hook_pane}:#{hook_prompt_type}:#{hook_window}:#{hook_session}'"); s.run("set-hook", "-g", "pane-prompt-closed", "set -gF @c '#{hook}:#{hook_pane}:#{hook_prompt_type}'")
    s.text("below"); s.keys("Enter"); asked(s, "pane", ["Left", "x"], "-P", "-p", "(pane)", text="deep"); s.run("show", "-gv", "@o"); s.run("show", "-gv", "@c")
    asked(s, "pane several", ["a", "Enter", "b"], "-P", "-p", "one,two", template="set -g @r '%1/%2'"); s.run("set", "-g", "status-position", "top"); asked(s, "pane top", [], "-P", text="deep")
    s.run("set", "-g", "status-position", "bottom"); s.keys("F1"); s.run("select-pane", "-L"); s.text("other pane has it"); s.screen("other pane", styles=True); s.keys("Escape"); s.screen("closed", styles=True)
    s.keys("F1"); s.run("kill-pane", "-t", "0"); s.screen("pane killed"); s.text("still here"); s.screen("typed"); s.close()

@group
def prompt_mouse(s):
    prompt_setup(s, "mouse on"); click = lambda x, y, b=0: s.keys("-l", f"\033[<{b};{x};{y}M\033[<{b};{x};{y}m")
    def with_clicks(title, clicks, *args, text="one two", keys=()):
        s.run("bind", "-n", "F1", "command-prompt", *args, "set -g @r '%%'", show=False); s.run("set", "-g", "@r", "none", show=False); s.keys("F1"); s.text(text); s.keys(*keys) if keys else None
        for c in clicks: click(*c)
        s.text("X"); s.screen(title, styles=True); s.keys("Enter"); s.keys("Escape"); result(s, title)
    with_clicks("click", [(8, 24)], "-p", "ab"); with_clicks("label", [(1, 24)], "-p", "ab"); with_clicks("past", [(8, 24), (60, 24)], "-p", "ab"); with_clicks("button 3", [(8, 24, 2)], "-p", "ab")
    with_clicks("other row", [(8, 5)], "-p", "ab"); with_clicks("match", [(40, 24)], "-p", "ab", text="show-", keys=("Tab",)); with_clicks("between", [(9, 24)], "-p", "ab", text="show-", keys=("Tab",))
    with_clicks("pane", [(8, 23)], "-P", "-p", "ab"); s.run("set", "-g", "status-position", "top"); with_clicks("top", [(8, 1)], "-p", "ab"); with_clicks("pane top 1", [(8, 1)], "-P", "-p", "ab"); with_clicks("pane top 2", [(8, 2)], "-P", "-p", "ab")
    s.run("set", "-g", "status", "off"); with_clicks("top off", [(8, 1)], "-p", "ab"); s.run("set", "-g", "status-position", "bottom"); with_clicks("bottom off", [(8, 24)], "-p", "ab"); s.close()

@group
def prompt_queue(s):
    prompt_setup(s); s.run("bind", "-n", "F1", "command-prompt \"set -g @r '%%'\" ; set -g @after yes", show=False)
    s.out("send-keys", "F1", "a", "b", "Enter", "c", "d"); s.screen("typed at once", styles=True); result(s, "typed at once"); s.run("show", "-gv", "@after")
    s.run("bind", "-n", "F2", "confirm-before -p sure? 'set -g @r confirmed'", show=False); s.out("send-keys", "F2", "y", "e"); s.screen("confirm at once"); result(s, "confirm at once")
    s.keys("F2"); s.screen("confirm", styles=True); s.keys("n"); s.screen("not confirmed"); s.run("set", "-g", "@r", "none"); s.run("bind", "-n", "F2", "confirm-before", "kill-server"); s.keys("F2"); s.screen("default question"); s.keys("Enter"); result(s, "enter is no")
    s.run("bind", "-n", "F2", "confirm-before", "-y", "-c", "x", "set -g @r yes"); s.keys("F2"); s.screen("own key"); s.keys("Enter"); result(s, "enter is yes"); s.run("confirm-before", "-c", "xx", "set -g @r yes")
    s.run("bind", "-n", "F3", "command-prompt -b -p back \"set -g @r '%%'\" ; set -g @after now"); s.keys("F3"); s.run("show", "-gv", "@after"); s.keys("b"); s.keys("Enter"); result(s, "background")
    s.run("bind", "-n", "F4", "command-prompt", "nosuch '%%'"); s.keys("F4"); s.keys("x"); s.keys("Enter"); s.screen("bad command", styles=True); s.keys("Escape")
    s.run("bind", "-n", "F5", "command-prompt"); s.keys("F5"); s.text("nosuch"); s.keys("Enter"); s.screen("unknown command", styles=True); s.keys("F5"); s.text("rename-window named"); s.keys("Enter"); s.screen("renamed"); s.keys("F5"); s.keys("Enter"); s.screen("nothing typed")
    s.out("set", "-g", "bracketed-paste-hack", "1"); s.keys("F5"); s.keys("-l", "\033[200~rename-window pasted\rrest\033[201~"); s.screen("pasted"); s.close()

@group
def prompt_freeze(s):
    prompt_setup(s, pane="sleep 1; i=0; while [ $i -lt 400 ]; do i=$((i+1)); echo line $i; sleep 0.02; done; cat")
    s.run("bind", "-n", "F1", "command-prompt"); s.keys("F1"); time.sleep(3); a = s.out("capture-pane", "-p"); s.keys("x"); b = s.out("capture-pane", "-p"); s.note("frozen", str(a.splitlines()[:-1] == b.splitlines()[:-1]))
    time.sleep(8); s.keys("Escape"); s.screen("after"); s.close()

@group
def prompt_history_file(s):
    path = s.folder + "/history"; read = lambda t: s.note(t, open(path).read() if os.path.exists(path) else "no file")
    with open(path, "w") as f: f.write("old one\ncommand:list-keys\nsearch:word\nbad:type\nsearch:word\n\ncommand:last")
    with open(s.config, "a") as f: f.write(f"set -g history-file {path}\n")
    prompt_setup(s); s.run("show-prompt-history"); asked(s, "new", ["Up", "Up", "x"]); s.run("set", "-g", "prompt-history-limit", "3"); asked(s, "limit", ["y"]); s.close(); time.sleep(0.5); read("written")
    os.unlink(path); prompt_setup(s); asked(s, "first", ["f"]); s.close(); time.sleep(0.5); read("new file"); s.note("folder", " ".join(sorted(n for n in os.listdir(s.folder) if "hist" in n)))

@group
def customize_list(s):
    list_setup(s, ("set", "-g", "@user", "text #S"), ("set", "@user", "own"), ("set", "-w", "@w", "x"), ("set", "-p", "window-style", "bg=red"), ("set", "-w", "window-style", "fg=blue"))
    f = "#{?is_option,O #{option_scope},#{?is_environment,E,K}} #{option_name}#{key}=#{option_value}"
    s.run("customize-mode"); s.screen("customize-mode", styles=True); s.run("display-message", "-p", MODE); pressed(s, "Down", "Right", "Down", "F1", "q", "Down", "Down", styles=True)
    pressed(s, "O", "v", "H", "H", "C", "M-+", "t", "Down", "t", "End", "q"); s.run("customize-mode", "-F", f, "-f", "#{m:*style*,#{option_name}}"); pressed(s, "Down", "Right", "Down", "Down"); s.keys("M-+"); s.screen("styles", styles=True); s.close()

@group
def customize_info(s):
    """What is said about each kind of thing. A search goes to it."""
    list_setup(s, ("set", "-g", "@user", "text #S"), ("set", "@user", "own"), ("set", "-p", "window-style", "bg=red"), ("set", "-w", "window-style", "fg=blue"), ("setenv", "-h", "HIDDEN", "secret"),
               ("setenv", "-r", "GONE"), ("setenv", "-g", "BOTH", "global"), ("setenv", "BOTH", "own"), ("set-hook", "-g", "@event", "display hello"), ("bind", "-r", "-N", "A note", "X", "display-message", "x"), ("bind", "c", "kill-server"))
    for name in ("escape-time", "default-terminal", "terminal-overrides", "command-alias", "@user", "status-keys", "display-panes-colour", "status-style", "mouse", "prefix", "window-style", "copy-mode-match-style", "status-format", "pane-border-lines", "remain-on-exit-format"):
        s.run("customize-mode", "-f", "#{m:" + name + "*,#{option_name}}"); s.keys("M-+"); s.keys("C-s"); s.text(name); s.keys("Enter"); s.screen(name, styles=True); pressed(s, "Down"); s.keys("q")
    for name in ("HIDDEN", "GONE", "BOTH"):
        s.run("customize-mode", "-f", "#{m:" + name + ",#{environment_name}}"); s.keys("M-+"); s.screen(name); s.keys("End"); s.keys("C-s"); s.text(name); s.keys("Enter"); s.screen(name + " found"); s.keys("n"); s.screen(name + " again"); s.keys("q")
    for name in ("X", "c", "Space"):
        s.run("customize-mode", "-f", "#{==:#{key}," + name + "}"); s.keys("M-+"); s.keys("C-s"); s.text("Command"); s.keys("Enter"); s.screen("key " + name, styles=True); s.keys("q")
    s.close()

@group
def customize_change(s):
    list_setup(s, ("set", "-g", "@user", "old"), ("bind", "X", "display-message", "x"), ("setenv", "ONE", "1")); show = lambda *a: s.run(*a)
    def on(name, kind="option_name"): s.run("customize-mode", "-F", "#{option_scope} #{option_value}#{environment_value}#{key}", "-f", "#{==:#{" + kind + "}," + name + "}", show=False); s.keys("M-+"); s.keys("C-s"); s.text(name if kind != "key" else "Command"); s.keys("Enter")
    on("mouse"); pressed(s, "Enter", "S", "d", "y"); s.keys("q"); show("show", "-g", "mouse"); show("show", "mouse")
    on("status-keys"); pressed(s, "s", "s", "S"); s.keys("q"); show("show", "status-keys"); on("escape-time"); s.keys("Enter"); s.screen("number"); s.keys("C-u"); s.text("bad"); s.keys("Enter"); handled(s); s.screen("wrong", styles=True); s.keys("Enter"); s.keys("C-u"); s.text("77"); s.keys("Enter"); handled(s); s.screen("changed"); s.keys("q"); show("show", "-s", "escape-time")
    on("@user"); s.keys("Enter"); s.screen("user"); s.text("er"); s.keys("Enter"); s.screen("local"); s.keys("S"); s.screen("global"); s.keys("Escape"); pressed(s, "u", "n", "u", "y", "u", "y", "q"); show("show", "-g", "@user")
    on("window-style"); s.keys("Enter"); s.screen("for the pane"); s.keys("C-u"); s.text("bg=blue"); s.keys("Enter"); s.screen("pane", styles=True); s.keys("w"); s.screen("for the window"); s.keys("Escape"); s.keys("q")
    on("command-alias"); s.keys("Enter"); s.screen("new in array"); s.keys("C-u"); s.text("zz=list-keys"); s.keys("Enter"); pressed(s, "Down", "a"); s.keys("C-u"); s.text("k"); s.keys("Enter"); s.screen("key changed"); pressed(s, "u", "y", "q"); show("show", "-s", "command-alias")
    on("ONE", "environment_name"); s.keys("Enter"); s.text("2"); s.keys("Enter"); s.screen("variable"); pressed(s, "S", "Escape", "u", "y", "q"); show("showenv", "ONE")
    on("X", "key"); s.keys("Enter"); s.screen("command"); s.keys("C-u"); s.text("nosuch"); s.keys("Enter"); s.screen("bad command"); pressed(s, "Down", "Down", "Enter", "u", "y", "q"); show("list-keys", "-T", "prefix", "X"); s.close()

@group
def customize_new(s):
    list_setup(s); s.run("customize-mode", "-F", "#{option_value}", "-f", "#{||:#{m:@*,#{option_name}},#{||:#{==:#{key},User3},#{==:#{environment_name},NEW}}}")
    answers = [["@a b", "x y", "@only"], ["@s 1"], ["@w 2"], ["@h display-message x"], ["@i display-message y"], ["NEW=1", "NEW", "-", "=x"], ["-NEW"], ["User3 display-message z", "Nokey x", "a", "a nosuch"]]
    for number, texts in enumerate(answers):
        for text in texts: s.keys("Home"); s.keys(*["Down"] * number) if number else None; s.keys("Enter"); handled(s); s.screen("ask " + text); s.keys("C-u"); s.text(text); s.keys("Enter"); handled(s); s.screen("new " + text, styles=True); s.run("display-message", "-p", MODE)
    s.keys("q"); s.run("show", "-s", "@a"); s.run("show", "@s"); s.run("show", "-p", "@w"); s.run("showenv", "-g", "NEW"); s.run("showenv", "NEW"); s.run("list-keys", "-T", "copy-mode", "User3"); s.close()

def clicked(s, *events):
    """Mouse events as a terminal sends them: button, column and row from 1, M or m."""
    for what, x, y, end in events: s.keys("-l", f"\033[<{what};{x};{y}{end}")

@group
def tree_mouse(s):
    list_setup(s, ("set", "-g", "mouse", "on")); s.run("choose-tree", "-w"); s.settle()
    clicked(s, (0, 10, 3, "M"), (0, 10, 3, "m")); s.screen("first button", styles=True); time.sleep(0.6); clicked(s, (65, 10, 3, "M"), (65, 10, 3, "M"), (64, 10, 3, "M")); s.screen("wheel", styles=True)
    clicked(s, (0, 50, 15, "M"), (0, 50, 15, "m")); s.screen("on the preview", styles=True); time.sleep(0.6); s.run("choose-tree", "-w", show=False); s.keys("Home"); clicked(s, (0, 10, 23, "M"), (0, 10, 23, "m")); s.screen("below", styles=True)
    s.keys("C-s"); s.text("words here"); time.sleep(0.6); clicked(s, (0, 12, 23, "M"), (0, 12, 23, "m")); s.keys("X"); s.screen("in the prompt"); s.keys("Escape"); time.sleep(0.6)
    clicked(s, (0, 5, 4, "M"), (0, 5, 4, "m"), (0, 5, 4, "M"), (0, 5, 4, "m")); s.screen("twice"); s.run("display-message", "-p", MODE + " #{window_name}")
    s.run("switch-mode", "-w"); clicked(s, (0, 5, 2, "M"), (0, 5, 2, "m")); s.screen("switch-mode", styles=True); clicked(s, (65, 5, 2, "M")); s.screen("switch-mode wheel", styles=True); time.sleep(0.6)
    clicked(s, (0, 5, 1, "M"), (0, 5, 1, "m"), (0, 5, 1, "M"), (0, 5, 1, "m")); s.screen("switch-mode twice"); s.run("display-message", "-p", MODE + " #{window_name}"); s.close()

@group
def tree_ends(s):
    """The pane or its window goes while a list is open, by the list itself or from outside."""
    list_setup(s, ("set-hook", "-ga", "pane-mode-changed", "set -ga @seen ' #{hook_previous_mode}>#{hook_current_mode}'")); s.run("choose-tree", "-k"); pressed(s, "q"); s.run("list-windows", "-a", "-F", "#{window_name} #{window_panes}")
    s.run("choose-tree", "-w"); s.run("choose-buffer"); s.run("choose-client", "-F", "c"); s.screen("on top"); s.run("display-message", "-p", MODE); s.run("choose-tree"); s.run("display-message", "-p", MODE); pressed(s, "q", "q")
    s.run("choose-tree", "-y", "-w", "-f", "#{==:#{window_name},second}"); s.keys("End"); pressed(s, "x"); s.run("show", "-gv", "@seen"); s.run("list-panes", "-a", "-F", "#{window_name}.#{pane_index} " + MODE)
    s.run("choose-tree"); s.out("resize-window", "-x", "50", "-y", "12"); s.screen("smaller"); s.out("resize-window", "-x", "90", "-y", "30"); s.screen("larger"); s.keys("f"); s.run("respawn-pane", "-k", "cat"); s.screen("started again"); s.run("display-message", "-p", MODE); s.close()

@group
def tree_moves(s):
    list_setup(s, ("new-window", "-d", "-t", "one:", "-n", "last", "exec cat")); s.run("choose-tree", "-w", "-O", "index"); pressed(s, "S-Down", "S-Down", "S-Up", "J", "K"); s.run("list-windows", "-t", "one", "-F", "#{window_index} #{window_name}"); s.keys("q")
    s.run("bind", "-n", "F2", "choose-tree -wNF 'n #{window_name}' \"display-message 'chose %%'\""); s.keys("F2"); pressed(s, "End", "M-a", "0"); s.keys("F2"); pressed(s, "NPage", "PPage", "C-n", "C-p", "g", "G", "j", "k", "C-g"); s.close()

@group
def list_status_top(s):
    list_setup(s, ("set", "-g", "status-position", "top"), ("set", "-g", "mode-style", "bg=red"), ("set", "-g", "tree-mode-border-style", "fg=blue"), ("set", "-g", "tree-mode-selection-style", "bold,bg=green"))
    s.run("choose-tree", "-w"); s.screen("choose-tree", styles=True); s.keys("C-s"); s.screen("search at the top", styles=True); s.keys("Escape"); s.keys("F1"); s.screen("help", styles=True); s.keys("q"); s.keys("t"); s.screen("tagged", styles=True); s.close()

COPY = " ".join(f"{n}=#{{{n}}}" for n in ("pane_mode", "scroll_position", "copy_cursor_x", "copy_cursor_y", "selection_start_x", "selection_start_y", "selection_end_x", "selection_end_y",
                                         "selection_active", "selection_present", "search_present", "search_count", "search_match", "copy_cursor_word", "refresh_active"))
def copy_setup(s, *options, cols=60, rows=16, flags=()):
    """A client on a pane with some history: words, a wrapped line, wide characters, tabs, colours and an empty line."""
    with open(s.folder + "/text", "w") as f:
        for i in range(1, 9):
            f.write(f"line {i} foo(bar) [baz]\n\033[31mred {i}\033[0m \033[7minverse\033[0m plain\ttab\n\u6f22\u5b57 {i} \u65e5\u672c\u8a9e foo\n\n" + f"{i} wraps around " * 6 + "end\n")
    s.run("new-session", "-d", "-x", str(cols), "-y", str(rows), f"cat {s.folder}/text; exec cat", show=False)
    for o in options: s.run("set", "-g", *o.split(" ", 1), show=False)
    # The usual format has the time of day in it.
    s.run("set", "-g", "copy-mode-position-format", "#[align=right]#{?copy_line_numbers,n,}[#{copy_position}/#{copy_position_limit}]#{?search_present, (#{search_count}#{?search_count_partial,+,} results),}", show=False)
    s.open("attach-session", cols=cols, rows=rows); s.settle(); s.run("copy-mode", *flags)
def x(s, *command, shot=True, state=True):
    s.run("send-keys", "-X", *command, show=False)
    if shot: s.screen("-X " + " ".join(command), styles=True)
    if state: s.run("display-message", "-p", COPY)
def sgr(s, *events):
    """Mouse events: (button, x, y) for a press or motion, (button, x, y, 'm') for a release."""
    for b, cx, cy, *end in events: s.keys("-l", f"\033[<{b};{cx};{cy}{end[0] if end else 'M'}")

@group
def copy_drawn(s):
    copy_setup(s); s.screen("open", styles=True)
    for c in (["cursor-up"], ["history-top"], ["begin-selection"], ["cursor-down"], ["cursor-right"], ["end-of-line"], ["next-word"], ["rectangle-toggle"], ["cursor-down"], ["other-end"], ["clear-selection"], ["rectangle-off"],
              ["select-line"], ["cursor-down"], ["clear-selection"], ["select-word"], ["clear-selection"], ["toggle-position"], ["toggle-position"], ["set-mark"], ["cursor-down"], ["jump-to-mark"], ["page-down"]): x(s, *c)
    s.run("resize-window", "-x", "40", "-y", "10"); s.screen("smaller", styles=True); s.run("display-message", "-p", COPY); s.run("resize-window", "-x", "70", "-y", "20"); s.screen("larger", styles=True); s.run("display-message", "-p", COPY)
    x(s, "cancel"); s.close()

@group
def copy_searched(s):
    copy_setup(s, "mode-keys vi")
    for c in (["search-backward", "foo"], ["search-again"], ["search-reverse"], ["search-forward", "[a-z]+ [0-9]"], ["search-again"], ["cursor-down"], ["page-up"], ["search-backward-text", "wraps around"], ["search-again"], ["search-forward", "\u672c"],
              ["search-backward", "n\tt"], ["search-backward", "tab$"], ["search-forward", "nothing at all"], ["search-backward-incremental", "=r"], ["search-backward-incremental", "=re"], ["search-backward-incremental", "-re"], ["search-backward-incremental", "=red 3"]): x(s, *c)
    s.run("set", "-g", "mode-keys", "emacs"); x(s, "search-forward", "line"); x(s, "search-again"); x(s, "cursor-left"); s.close()

@group
def copy_numbers(s):
    copy_setup(s, "copy-mode-line-numbers default"); s.screen("default", styles=True)
    for kind in ("absolute", "relative", "hybrid", "default"):
        s.run("set", "-g", "copy-mode-line-numbers", kind); x(s, "middle-line"); x(s, "cursor-up"); x(s, "page-up"); s.run("display-message", "-p", "#{copy_position} #{copy_position_limit} #{copy_line_numbers}")
    x(s, "begin-selection"); x(s, "cursor-down"); x(s, "end-of-line"); x(s, "rectangle-toggle"); x(s, "clear-selection"); x(s, "search-backward", "foo"); x(s, "goto-line", "3"); s.run("set", "-g", "copy-mode-line-numbers", "absolute"); x(s, "goto-line", "3")
    x(s, "line-numbers-off"); s.run("set", "-g", "copy-mode-line-numbers", "off"); x(s, "line-numbers-on"); x(s, "line-numbers-toggle"); x(s, "line-numbers-toggle"); s.run("resize-window", "-x", "5", "-y", "8"); s.screen("narrow", styles=True); x(s, "end-of-line"); s.close()

@group
def copy_styles(s):
    copy_setup(s, "mode-keys vi")
    for o in ("copy-mode-selection-style fg=red,bg=default,underscore", "copy-mode-match-style bg=blue", "copy-mode-current-match-style bg=green,fg=black", "copy-mode-mark-style bg=yellow", "copy-mode-position-style fg=cyan,bold",
              "copy-mode-current-line-style bg=colour236", "copy-mode-line-number-style fg=blue", "copy-mode-current-line-number-style fg=yellow", "copy-mode-line-numbers hybrid"): s.run("set", "-g", *o.split(" ", 1))
    s.screen("styles", styles=True); x(s, "search-backward", "foo"); x(s, "set-mark"); x(s, "begin-selection"); x(s, "previous-word"); x(s, "cursor-up")
    s.run("set", "-g", "copy-mode-position-format", "#[align=left]left #[align=right]#{scroll_position} right"); s.screen("format", styles=True); s.run("set", "-g", "copy-mode-position-format", ""); s.screen("no format", styles=True)
    s.run("set", "-g", "copy-mode-selection-style", "noattr,bg=red"); s.screen("noattr", styles=True); s.close()

@group
def copy_keys(s):
    for keys, lists in (("emacs", ["Up", "C-a", "M-f", "C-Space", "M-f", "C-n", "C-e", "M-w", "M-<", "C-s", "l", "i", "Enter", "n", "N", "C-g", "f", "b", ";", ",", "g", "7", "Enter", "R", "M->", "C-r", "foo", "Enter", "PPage", "M-m", "C-Up", "C-l", "C-l", "3", "Up", "Escape"]),
                        ("vi", ["k", "0", "w", "e", "b", "v", "j", "$", "Escape", "V", "j", "o", "Enter", "g", "G", "g", "/", "foo", "Enter", "n", "N", "*", "#", "?", "red", "Enter", "f", "b", ";", ",", "t", "z", "%", "{", "}", "H", "M", "L", "5", "j", "C-u", "C-d", "C-v", "l", "l", "y", ":", "9", "Enter", "X", "M-x", "z", "P", "q"])):
        # Not 60 columns: tmux loses the colour of a blank that is the last cell it has allocated for a line. It allocates quarters of the
        # width, and "(jump forward) " is as long as a quarter of 60.
        copy_setup(s, "mode-keys " + keys, cols=68)
        for key in lists:
            s.keys("-l", key) if len(key) == 3 and key.islower() else s.keys(key)
            if s.run("display-message", "-p", "#{pane_in_mode}", show=False).strip() == "0": s.run("copy-mode")
            s.screen(f"{keys} {key}", styles=True); s.run("display-message", "-p", COPY)
        s.run("list-buffers"); s.close(); time.sleep(0.4)

@group
def copy_mouse(s):
    copy_setup(s, "mouse on"); s.run("send-keys", "-X", "cancel"); shot = lambda t: (s.screen(t, styles=True), s.run("display-message", "-p", COPY), s.run("list-buffers"))
    sgr(s, (64, 5, 5)); shot("wheel up"); sgr(s, (64, 5, 5), (65, 5, 5)); shot("wheel again"); sgr(s, (65, 5, 5), (65, 5, 5), (65, 5, 5)); shot("wheel out")
    sgr(s, (0, 6, 3), (32, 7, 3), (32, 20, 5)); shot("drag"); sgr(s, (0, 20, 5, "m")); shot("released")
    sgr(s, (64, 5, 5), (0, 10, 6), (0, 10, 6, "m")); shot("click"); sgr(s, (0, 10, 6), (0, 10, 6, "m"), (0, 10, 6)); time.sleep(0.5); shot("double"); s.settle()
    s.run("send-keys", "-X", "cancel"); s.run("copy-mode"); s.run("bind-key", "-n", "MouseDown3Pane", "display-message", "-p", "#{mouse_word}|#{mouse_line}|#{mouse_x},#{mouse_y}"); s.run("send-keys", "-X", "page-up"); sgr(s, (2, 8, 4), (2, 8, 4, "m")); s.screen("words under the mouse"); s.close()

@group
def copy_bars(s):
    copy_setup(s, "mouse on", "pane-scrollbars on"); s.screen("open", styles=True); x(s, "history-top"); x(s, "halfpage-down"); x(s, "cancel")
    sgr(s, (0, 60, 3)); s.screen("above the slider", styles=True); sgr(s, (0, 60, 3, "m")); s.run("display-message", "-p", COPY)
    sgr(s, (0, 60, 12), (32, 60, 9), (32, 60, 4)); s.screen("dragged", styles=True); s.run("display-message", "-p", COPY); sgr(s, (32, 60, 1), (32, 60, 15), (0, 60, 15, "m")); s.screen("to the end", styles=True); s.run("display-message", "-p", COPY)
    s.run("set", "-g", "pane-scrollbars", "modal"); s.screen("modal", styles=True); s.run("copy-mode"); s.screen("modal in the mode", styles=True); s.close()

@group
def copy_opened(s):
    copy_setup(s, flags=("-u",)); s.screen("-u"); s.run("display-message", "-p", COPY); s.run("copy-mode", "-d"); s.run("display-message", "-p", COPY); s.run("copy-mode", "-ed"); s.run("display-message", "-p", COPY)
    for flags in (["-H"], ["-e"], ["-eu"], ["-S"], ["-M"], ["-q"], ["-uH"]):
        s.run("copy-mode", *flags); s.screen("copy-mode " + " ".join(flags), styles=True); s.run("display-message", "-p", COPY + " #{pane_in_mode}"); s.run("send-keys", "-X", "scroll-down"); s.run("display-message", "-p", "#{pane_mode}"); s.run("copy-mode", "-q")
    s.run("split-window", "-h", "printf 'other pane\\nwith text\\n\\n\\n'; exec cat"); s.settle(); s.run("copy-mode", "-s", "0"); s.screen("another pane", styles=True); s.run("display-message", "-p", COPY); x(s, "page-up"); x(s, "refresh-on")
    s.run("copy-mode", "-t", "0", "-s", "1"); s.screen("the other way", styles=True); s.run("display-message", "-p", "-t", "0", COPY); s.run("kill-pane", "-t", "0"); s.screen("source gone"); x(s, "history-top"); x(s, "cancel")
    s.run("choose-tree"); s.run("copy-mode"); s.run("display-message", "-p", "#{pane_mode} #{pane_in_mode}"); s.run("send-keys", "-X", "cancel"); s.run("display-message", "-p", "#{pane_mode} #{pane_in_mode}"); s.run("copy-mode", "-q")
    s.run("send-keys", "-X", "cursor-up"); s.run("copy-mode"); s.run("send-keys", "-X", "no-such-command"); s.run("send-keys", "-X", "goto-line"); s.run("send-keys", "-X"); s.run("display-message", "-p", COPY)
    s.run("split-window", "cat"); s.run("copy-mode", "-k"); s.run("copy-mode", "-q"); s.run("list-panes", "-F", "#{pane_index}"); s.run("split-window", "cat"); s.run("copy-mode", "-k"); s.run("send-keys", "-X", "cancel"); s.run("list-panes", "-F", "#{pane_index}"); s.close()

@group
def copy_output(s):
    """The program goes on writing while the mode is open."""
    more = lambda n, p="new": (s.run("run-shell", f"for i in $(seq {n}); do echo {p} $i; done > #{{pane_tty}}", show=False), s.settle())
    copy_setup(s); more(3); s.screen("not shown"); x(s, "cancel"); s.run("copy-mode"); x(s, "refresh-on"); more(5, "more"); s.screen("follows", styles=True); s.run("display-message", "-p", COPY); x(s, "page-up"); more(30, "again"); s.screen("stays"); s.run("display-message", "-p", COPY)
    x(s, "begin-selection"); more(4, "held"); s.screen("held"); s.run("display-message", "-p", COPY); x(s, "clear-selection"); s.settle(); s.screen("free again"); s.run("display-message", "-p", COPY); x(s, "refresh-off"); more(4, "off"); s.run("display-message", "-p", COPY + " #{pane_unseen_changes}"); x(s, "refresh-now"); x(s, "history-bottom"); x(s, "refresh-now")
    s.run("clear-history"); x(s, "refresh-now"); s.run("set", "-g", "history-limit", "20"); more(60, "limit"); x(s, "refresh-toggle"); x(s, "history-top"); s.run("resize-window", "-x", "30", "-y", "9"); more(5, "resized"); s.screen("after a resize"); s.run("display-message", "-p", COPY); s.close()

@group
def view_mode(s):
    copy_setup(s, "mode-keys vi"); x(s, "cancel", shot=False); s.keys("C-b"); s.keys("?"); s.screen("list-keys"); s.run("display-message", "-p", COPY); x(s, "page-down"); x(s, "history-top"); x(s, "search-forward", "split"); x(s, "copy-line-and-cancel"); s.screen("left"); s.run("show-buffer")
    for command in ("run-shell 'printf \"\\\\033[31mred\\\\033[0m text\\\\ttab\\\\nsecond\\\\n\"'", "display-message -p 'one line'", "display-message -p ''", "show-options -g", "run-shell 'exit 3'", "run-shell 'seq 40'", "display-message -p appended"):
        s.keys("C-b"); s.keys(":"); s.text(command); s.keys("Enter"); s.settle(); s.screen(command, styles=True); s.run("display-message", "-p", COPY)
    x(s, "history-bottom"); x(s, "refresh-on"); s.run("copy-mode"); s.run("display-message", "-p", "#{pane_mode}"); x(s, "cancel"); x(s, "cancel"); s.run("resize-window", "-x", "30", "-y", "10"); s.run("run-shell", "-t", "0", "seq 3; echo wide enough to be wrapped in this small window"); s.screen("run-shell -t"); s.run("resize-window", "-x", "20", "-y", "10"); s.screen("narrower"); s.keys("q"); s.close()

@group
def copy_buffers(s):
    copy_setup(s, "set-clipboard on"); s.run("set", "-g", "copy-command", f"cat >> {s.folder}/piped", show=False); x(s, "history-top"); shown = lambda t: (s.note(t, s.run("list-buffers", "-F", "#{buffer_name} #{buffer_size} #{buffer_sample}", show=False)), time.sleep(0.15), s.note(t + ", piped", open(s.folder + "/piped").read() if os.path.exists(s.folder + "/piped") else "none"))
    for c in (["copy-selection"], ["copy-selection", "pre#{pane_index}"], ["append-selection"], ["copy-line"], ["copy-end-of-line", "eol"], ["copy-pipe"], ["copy-pipe", f"cat > {s.folder}/piped"], ["copy-pipe", "", "named"], ["copy-pipe-no-clear", "-C"], ["copy-pipe", "-P"], ["pipe"], ["pipe-no-clear", f"tr a-z A-Z >> {s.folder}/piped"],
              ["copy-pipe-line", f"cat > {s.folder}/piped", "x"], ["copy-pipe-end-of-line"], ["copy-selection-and-cancel"], ["copy-pipe-and-cancel"], ["append-selection-and-cancel"], ["copy-line-and-cancel"], ["pipe-and-cancel"]):
        s.run("copy-mode"); s.run("send-keys", "-X", "history-top"); s.run("send-keys", "-X", "begin-selection"); s.run("send-keys", "-N", "3", "-X", "cursor-right"); x(s, *c, shot=False); shown(" ".join(c).replace(s.folder, ""))
    s.close()

@group
def signals(s):
    """What clients say and return when they are told to stop."""
    s.run("new-session", "-d", "-s", "one", "cat")
    for sig in (signal.SIGTERM, signal.SIGHUP):
        for words in (["wait-for", "never"], ["-C", "attach-session"]):
            p = subprocess.Popen([*s.command, *words], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=s.env, cwd=s.folder)
            # Not before the client can take it, which is late on a busy machine.
            end = time.time() + 5; bit = 1 << (sig - 1)
            while time.time() < end and not int(re.search(r"SigCgt:\s*(\w+)", open(f"/proc/{p.pid}/status").read())[1], 16) & bit: time.sleep(0.05)
            time.sleep(0.6); p.send_signal(sig); text = p.communicate(timeout=5)[0].decode(errors="replace")
            s.note(f"{sig.name} for {words[0]}: {p.returncode}", text.split("\n")[-2] if "\n" in text else text)
        s.open("attach-session", "-t", "one"); s.settle()
        for line in s.run("list-clients", "-F", "#{client_pid}", show=False).split(): os.kill(int(line), sig)
        time.sleep(0.5); s.screen(f"{sig.name} for a client on a terminal")
    s.run("list-clients"); s.close()

@group
def tree_menu(s):
    """The menus of the lists: the third button in the list and below it."""
    def menu(title, x, y, *keys, styles=False):
        clicked(s, (2, x, y, "M"), (2, x, y, "m")); s.screen("menu " + title, styles=styles)
        for key in keys: s.keys(key); s.screen(f"{title}, {key}")
    list_setup(s, ("set", "-g", "mouse", "on"), ("set-buffer", "-b", "x", "text of x"), ("set-buffer", "-b", "y", "text of y")); s.run("choose-tree", "-w"); s.settle()
    menu("on a window", 20, 3, "t", styles=True); menu("tag all", 2, 2, "Down", "Down", "C-t"); menu("past the last", 40, 9, "T"); menu("expand", 78, 3, "Right")
    menu("below", 40, 20, "q", styles=True); s.run("display-message", "-p", MODE)
    s.run("choose-tree", "-w"); menu("the list changes", 20, 5); s.run("kill-session", "-t", "two"); s.run("refresh-client", "-S", show=False); s.screen("without the line"); s.keys("t"); s.screen("a key for no line")
    menu("the mode ends", 20, 2); s.run("send-keys", "-X", "-t", "one:0", "cancel"); s.run("respawn-pane", "-k", "-t", "one:0", "echo new; exec cat"); s.screen("no list"); s.keys("Enter"); s.screen("chosen for no list"); s.keys("Escape")
    s.run("choose-buffer", "-F", "#{buffer_sample}"); menu("of a buffer", 20, 2, "t"); menu("deletes", 20, 1, "d"); menu("closes", 20, 1, "Escape"); s.keys("q")
    s.run("choose-client", "-F", "client"); menu("of a client", 20, 1, "t"); s.keys("q")
    s.run("customize-mode"); menu("of an option", 20, 2, "Right"); menu("on a heading", 10, 1, "Escape"); s.close()

def started(s, *args):
    """A command that waits, such as display-popup. Its status comes from ended()."""
    p = subprocess.Popen([*s.command, *args], env=s.env, cwd=s.folder, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(0.2); s.settle(); return p
def ended(s, p):
    try: text, status = p.communicate(timeout=3)[0], p.returncode
    except subprocess.TimeoutExpired: p.kill(); text, status = p.communicate()[0], "STILL WAITS"
    s.note("ended", f"{text}status {status}")
def overlay_setup(s, *options, cols=80, rows=24):
    options = ("display-time 0", *options)
    s.open("new-session", "-s", "one", "-n", "first", "printf 'left\\nsecond line\\n'; exec cat", cols=cols, rows=rows)
    for o in options: s.run("set", "-g", *o.split(" ", 1), show=False)
    s.run("split-window", "-dh", "-t", "one:first", "printf 'right\\n'; exec cat", show=False); s.run("new-window", "-d", "-n", "second", "exec cat", show=False); s.settle()
ITEMS = ("First", "f", "set -g @r first", "Second one", "C-b", "set -g @r second", "", "-Not this", "n", "set -g @r wrong", "#{window_name} here", "Enter", "set -g @r '#{window_name}'", "Last", "", "set -g @r last")
def picked(s): s.screen("then"); s.run("show", "-gqv", "@r"); s.run("set", "-gu", "@r", show=False)

@group
def menu_keys(s):
    overlay_setup(s); menu = ("display-menu", "-T", "#[fg=red]A #{pane_index} title")
    s.run(*menu, *ITEMS); s.screen("open", styles=True)
    for key in ("Down", "Down", "j", "k", "Up", "Up", "Home", "End", "NPage", "PPage", "g", "G", "Tab", "BTab", "x"): s.keys(key); s.screen(key, styles=True)
    s.keys("f"); picked(s)
    for keys in (["Escape"], ["q"], ["C-c"], ["C-b"], ["Enter"], ["Down", "Down", "Enter"], ["End", "Enter"], ["C-n", "C-m"], ["n"], ["Tab", "Tab", "Tab", "Tab", "Tab"], ["BSpace"]):
        s.run(*menu, *ITEMS, show=False); s.keys(*keys); picked(s); s.keys("Escape")
    for choice in ("-", "1", "2", "3", "99", "-1", "x", "4294967296"): s.run(*menu, "-C", choice, *ITEMS); s.screen("choice " + choice, styles=True); s.keys("q")
    s.close()

@group
def menu_errors(s):
    overlay_setup(s); s.run("display-menu", "a"); s.run("display-menu", "a", "b"); s.run("display-menu", ""); s.run("display-menu", "-b", "what", "a", "a", ""); s.run("display-menu"); s.run("display-menu", "-c", "nobody", "a", "a", "")
    s.run("display-menu", "-t", "nowhere", "a", "a", ""); s.run("display-menu", "", "", "a", "a", "", "", "", "b", "b", "", ""); s.screen("lines", styles=True); s.keys("q")
    s.run("display-menu", "#{?0,x,}", "a", "kill-server"); s.screen("nothing left"); s.run("display-menu", "a", "a", "no-such-command"); s.keys("a"); s.screen("bad command"); s.keys("q")
    s.run("display-menu", "a", "a", "display-message -p '#{menu}' ; set -g @r two"); s.keys("a"); picked(s); s.keys("q"); s.close()

@group
def menu_places(s):
    overlay_setup(s, "status 2"); items = ("One", "1", "", "Two", "2", "")
    for x in ("C", "R", "P", "M", "L", "W", "0", "7", "200", "-5", "#{popup_pane_right}", "#{e|-:#{popup_width},3}"): s.run("display-menu", "-t", ":.1", "-x", x, *items, show=False); s.screen("x " + x); s.keys("q")
    for y in ("C", "P", "M", "L", "S", "W", "0", "9", "200", "-5", "#{popup_pane_top}", "#{popup_height}"): s.run("display-menu", "-t", ":.1", "-y", y, *items, show=False); s.screen("y " + y); s.keys("q")
    s.run("set", "-g", "status-position", "top")
    for x, y in (("W", "W"), ("P", "S"), ("R", "P"), ("C", "C")): s.run("display-menu", "-x", x, "-y", y, *items, show=False); s.screen(f"top {x} {y}"); s.keys("q")
    s.run("display-menu", "-t", ":second", *items); s.screen("other window"); s.run("select-window", "-t", ":second"); s.screen("the other window", styles=True); s.keys("q"); s.screen("gone"); s.close()

@group
def menu_looks(s):
    overlay_setup(s, "menu-style fg=yellow,bg=blue", "menu-selected-style fg=black,bg=green,bold", "menu-border-style fg=red")
    for lines in ("single", "double", "heavy", "simple", "rounded", "padded", "none"): s.run("display-menu", "-b", lines, "-T", "#[align=centre]Title", *ITEMS, show=False); s.screen(lines, styles=True); s.keys("q")
    s.run("set", "-g", "menu-border-lines", "double"); s.run("display-menu", "-s", "fg=cyan", "-H", "bg=magenta", "-S", "bg=white", "-T", "#[align=right,fg=red]right", *ITEMS); s.screen("own styles", styles=True); s.keys("q")
    s.run("display-menu", "-T", "a title much longer than the names", "#[fg=red]red#[default] plain", "r", "", "a\u6f22\u5b57", "w", "", "#[align=right]right", "M-C-x", ""); s.screen("styled names", styles=True); s.keys("q")
    s.run("display-menu", "".join(chr(33 + i) for i in range(1, 90) if chr(33 + i) not in "#;"), "F12", "", ("abcdefghij" * 8)[:73], "F12", "", "-" + "0123456789" * 9, "", ""); s.screen("too long", styles=True); s.keys("q"); s.close()

@group
def menu_small(s):
    overlay_setup(s, cols=30, rows=8); many = [x for i in range(12) for x in (f"Item number {i}", str(i % 10), f"set -g @r {i}")]
    s.run("display-menu", *many); s.screen("too high"); s.keys("Up"); s.screen("last"); s.keys("Enter"); picked(s); s.run("display-menu", "-x", "R", "-y", "S", *ITEMS); s.screen("fits")
    s.out("resize-window", "-x", "20", "-y", "6"); s.screen("smaller", styles=True); s.out("resize-window", "-x", "50", "-y", "20"); s.screen("larger", styles=True); s.keys("f"); picked(s); s.close()

@group
def menu_mouse_held(s):
    """A menu that a mouse button opened: it goes when the button does, or stays with -O."""
    overlay_setup(s, "mouse on"); items = "First f 'set -g @r first' '' Second s 'set -g @r second' Third t 'set -g @r third'"
    s.run("bind", "-n", "MouseDown3Pane", "display-menu -x M -y M -T 'over #{mouse_x} #{pane_index}' " + items); s.run("bind", "-n", "MouseDown2Pane", "display-menu -O -x M -y M " + items)
    clicked(s, (2, 20, 8, "M")); s.screen("down", styles=True); clicked(s, (34, 20, 9, "M")); s.screen("first", styles=True); clicked(s, (34, 20, 10, "M"), (34, 20, 11, "M")); s.screen("second", styles=True); clicked(s, (2, 20, 11, "m")); picked(s)
    clicked(s, (2, 60, 8, "M"), (34, 5, 5, "M")); s.screen("outside", styles=True); clicked(s, (2, 5, 5, "m")); picked(s); clicked(s, (2, 20, 8, "M"), (2, 20, 8, "m")); s.screen("let go at once"); s.keys("q")
    clicked(s, (1, 20, 8, "M"), (1, 20, 8, "m")); s.screen("stays", styles=True); clicked(s, (35, 20, 12, "M")); s.screen("moved", styles=True); clicked(s, (0, 20, 12, "M"), (0, 20, 12, "m")); picked(s)
    clicked(s, (1, 20, 8, "M"), (1, 20, 8, "m"), (0, 70, 20, "M"), (0, 70, 20, "m")); s.screen("click outside"); s.keys("q")
    for extra in ([], ["-M"], ["-O"], ["-MO"]):
        s.run("display-menu", *extra, "-x", "0", "-y", "5", *ITEMS); clicked(s, (35, 5, 4, "M")); s.screen("move", styles=True); clicked(s, (0, 5, 4, "M")); s.screen("press"); clicked(s, (0, 5, 4, "m")); picked(s)
        clicked(s, (2, 50, 20, "M"), (2, 50, 20, "m")); s.screen("third button"); s.keys("q"); time.sleep(0.4)
    s.close()

@group
def menu_defaults(s):
    """The menus of the default bindings."""
    overlay_setup(s, "mouse on")
    for x, y in ((10, 5), (60, 5), (40, 5), (3, 24), (10, 24), (20, 24)): clicked(s, (2, x, y, "M")); s.screen(f"at {x},{y}", styles=True); clicked(s, (2, x, y, "m")); s.keys("q"); time.sleep(0.4)
    s.keys("C-b", "<"); s.screen("window menu", styles=True); s.keys("q"); s.keys("C-b", ">"); s.screen("pane menu", styles=True); s.keys("h"); s.screen("split"); s.close()

@group
def menu_with_others(s):
    """A menu while something else happens in the window."""
    overlay_setup(s); s.run("display-menu", *ITEMS); s.run("send-keys", "-t", ":.0", "below", "Enter"); s.screen("output below"); s.run("select-window", "-t", ":second"); s.screen("other window"); s.keys("typed"); s.run("select-window", "-t", ":first"); s.screen("back"); s.keys("q")
    s.run("display-menu", *ITEMS); s.run("display-menu", "Other", "o", "set -g @r other"); s.screen("second menu"); s.keys("o"); picked(s); s.run("display-menu", *ITEMS); s.run("display-message", "a message"); s.screen("message", styles=True); s.keys("j"); s.screen("key"); s.keys("q")
    s.run("display-menu", *ITEMS); s.run("command-prompt"); s.screen("prompt"); s.keys("a"); s.screen("typed"); s.keys("q"); s.keys("Escape"); s.run("display-menu", *ITEMS); s.run("kill-pane", "-t", ":.0"); s.screen("pane gone"); s.keys("f"); picked(s)
    s.run("display-menu", *ITEMS); s.run("copy-mode"); s.screen("copy mode"); s.keys("q"); s.keys("q"); s.screen("left"); s.run("display-menu", *ITEMS); s.run("kill-window"); s.screen("window gone"); s.close()

@group
def popup_basic(s):
    overlay_setup(s); p = started(s, "display-popup", "printf 'in \\033[31mred\\033[m\\n'; cat"); s.screen("open", styles=True); s.text("typed"); s.keys("Enter"); s.screen("typed", styles=True); s.run("send-keys", "-t", ":.0", "below", "Enter"); s.screen("output below")
    s.keys("C-c"); s.screen("ended"); ended(s, p)
    for args in (["-E", "exit 3"], ["-EE", "exit 3"], ["-EE", "exit 0"], ["-E", "kill -9 $$"], ["true"], ["-k", "true"], ["-Ek", "exit 2"]):
        p = started(s, "display-popup", *args); s.screen(" ".join(args)); s.keys("x"); s.screen("x"); s.keys("Escape"); s.screen("Escape"); ended(s, p)
    p = started(s, "display-popup", "-E", "cat -v"); s.keys("Escape"); s.keys("Up", "F1", "M-x", "C-Left", "Enter"); s.screen("keys go in"); s.run("display-popup", "-C"); s.screen("closed"); ended(s, p); s.run("display-popup", "-C"); s.close()

@group
def popup_program(s):
    """What the program finds."""
    overlay_setup(s); s.run("set-environment", "FROM", "session")
    for args in (["echo $0 $FROM $X $SHELL; case $PWD in *popup_program-*) echo in its folder;; esac; stty size; stty -a | grep erase; tty | sed s/[0-9]*//g; echo pane $TMUX_PANE"], ["-e", "X=1", "-e", "FROM=me", "-d", "/", "echo $FROM $X $PWD"], ["-d", "/no/such", "pwd"], ["echo", "two  words", "$HOME"], ["-d", "#{pane_index}", "pwd"], ["/no/such/program"], ["no-such", "program"]):
        p = started(s, "display-popup", *args); s.screen(" ".join(args)); s.keys("Escape"); ended(s, p)
    p = started(s, "display-popup"); s.text("echo $0 $-"); s.keys("Enter"); s.screen("a shell"); s.text("exit 4"); s.keys("Enter"); s.screen("left"); s.keys("Escape"); ended(s, p)
    s.run("set", "-g", "default-command", "echo the default; cat"); p = started(s, "display-popup"); s.screen("default-command"); s.keys("C-c"); s.keys("q"); s.screen("q"); s.keys("C-c"); ended(s, p)
    p = started(s, "display-popup", "-E", "sleep 100"); s.run("kill-window", "-t", ":second"); s.screen("a window goes"); s.run("detach-client"); s.screen("detached"); ended(s, p); s.close()

@group
def popup_places(s):
    overlay_setup(s, "status 2")
    for args in ("-x C -y C", "-x R -y P", "-x P -y S", "-x W -y W", "-x M -y M", "-x L -y L", "-x 0 -y 0", "-x 200 -y 200", "-x 5 -y 12 -w 20 -h 5", "-w 100% -h 100%", "-w 3 -h 3", "-w 2 -h 2", "-w 1 -h 1", "-B -w 1 -h 1", "-B -w 10 -h 2", "-w 50% -h 30%", "-x #{popup_pane_right} -y #{popup_pane_top}", "-t :.1 -x P -y P -w 10 -h 4"):
        p = started(s, "display-popup", *args.split(), "printf text; sleep 100"); s.screen(args); s.run("display-popup", "-C", show=False); ended(s, p)
    for args in ("-w 0", "-w 81", "-h 25", "-w 101%", "-h x", "-w -1", "-b what", "-h 0%"): s.run("display-popup", *args.split(), "true")
    s.run("set", "-g", "status-position", "top")
    for args in ("-x C -y C", "-x W -y W", "-x P -y S", "-x R -y P"): p = started(s, "display-popup", *args.split(), "printf text; sleep 100"); s.screen("top " + args); s.run("display-popup", "-C", show=False); ended(s, p)
    s.close()

@group
def popup_looks(s):
    overlay_setup(s, "popup-style fg=yellow,bg=blue", "popup-border-style fg=red,bold"); draws = "printf 'a\\033[32mb\\033[41mc\\033[m d\\033[7me\\033[m\\033[1;34mf\\033[m\\033[90mg\\033[38;5;200mh\\033[m\\n\u6f22x\\n'; sleep 100"
    for lines in ("single", "double", "heavy", "simple", "rounded", "padded", "none"): p = started(s, "display-popup", "-b", lines, "-T", "#[align=centre]Title #{pane_index}", draws); s.screen(lines, styles=True); s.run("display-popup", "-C", show=False); ended(s, p)
    p = started(s, "display-popup", "-B", "-s", "bg=cyan", draws); s.screen("no border", styles=True); s.run("display-popup", "-C", show=False); ended(s, p); s.run("set", "-g", "pane-colours[2]", "#112233")
    p = started(s, "display-popup", "-s", "fg=white", "-S", "bg=green", draws); s.screen("own styles", styles=True)
    s.run("display-popup", "-T", "new title"); s.screen("title", styles=True); s.run("display-popup", "-b", "double", "-S", "fg=blue"); s.screen("border", styles=True); s.run("display-popup", "-B"); s.screen("without", styles=True); s.run("display-popup", "-b", "single", "-s", "bg=red"); s.screen("with", styles=True); s.run("display-popup", "-C", show=False); ended(s, p); s.close()

@group
def popup_change(s):
    overlay_setup(s); p = started(s, "display-popup", "cat"); s.run("display-popup", "-E", "ignored"); s.keys("Escape"); s.screen("Escape goes in"); s.run("display-popup", "-N"); s.keys("Escape"); s.screen("Escape closes"); ended(s, p)
    p = started(s, "display-popup", "-E", "stty size; cat"); s.run("display-popup", "-B", "-k"); s.screen("without a border"); s.run("display-popup", "-b", "heavy"); s.keys("C-c"); s.screen("ended"); s.keys("x"); s.screen("x"); ended(s, p); s.close()

@group
def popup_mouse(s):
    overlay_setup(s, "mouse on"); p = started(s, "display-popup", "-x", "10", "-y", "15", "-w", "30", "-h", "8", "trap 'stty size' WINCH; stty size; printf '\\033[?1002h\\033[?1006h'; while :; do read x; echo; done"); s.screen("open")
    clicked(s, (0, 20, 8, "M"), (32, 25, 10, "M"), (32, 30, 12, "M")); s.screen("inside"); clicked(s, (0, 30, 12, "m"), (0, 60, 20, "M"), (0, 60, 20, "m")); s.screen("outside")
    for name, events in {"by the top": [(0, 15, 8, "M"), (32, 20, 5, "M"), (32, 40, 10, "M"), (0, 40, 10, "m")], "too far": [(0, 40, 10, "M"), (32, 1, 1, "M"), (32, 80, 24, "M"), (32, 30, 12, "M"), (0, 30, 12, "m")],
                         "with meta": [(8, 35, 14, "M"), (40, 45, 15, "M"), (8, 45, 15, "m")], "size with meta": [(10, 45, 15, "M"), (42, 50, 18, "M"), (42, 60, 20, "M"), (10, 60, 20, "m")]}.items():
        time.sleep(0.4); clicked(s, *events); s.screen(name)
    for button in (0, 1, 2):
        s.run("display-popup", "-C", show=False); ended(s, p); p = started(s, "display-popup", "-x", "10", "-y", "15", "-w", "30", "-h", "8", "cat")
        for name, x, y in (("left", 11, 12), ("right", 40, 12), ("top", 20, 8), ("bottom", 20, 15), ("corner", 40, 15)): time.sleep(0.4); clicked(s, (button, x, y, "M"), (button + 32, x + 3, y + 1, "M"), (button + 32, x + 4, y + 2, "M"), (button, x + 4, y + 2, "m")); s.screen(f"{button} {name}")
    s.run("display-popup", "-C", show=False); ended(s, p); s.close()

@group
def popup_resize(s):
    overlay_setup(s); p = started(s, "display-popup", "-x", "30", "-y", "20", "-w", "40", "-h", "10", "trap 'stty size' WINCH; stty size; while :; do read x; done"); s.screen("open")
    for cols, rows in ((60, 24), (30, 12), (10, 5), (3, 3), (90, 30)): s.out("resize-window", "-x", str(cols), "-y", str(rows)); s.screen(f"{cols}x{rows}")
    s.run("display-popup", "-C"); ended(s, p); s.close()

@group
def popup_with_others(s):
    overlay_setup(s); p = started(s, "display-popup", "cat"); s.run("display-message", "a message"); s.screen("message"); s.keys("a"); s.screen("key"); s.run("display-menu", *ITEMS); s.screen("menu below"); s.keys("f"); s.screen("not for the menu")
    s.run("select-window", "-t", ":second"); s.screen("other window"); s.run("select-window", "-t", ":first"); s.keys("C-b", "c"); s.screen("prefix goes in"); s.run("command-prompt"); s.screen("a prompt closes it"); ended(s, p); s.keys("q"); s.keys("Escape")
    p = started(s, "display-popup", "printf '\\033[?2004h'; cat -v"); s.run("set-buffer", "x"); s.out("set-buffer", "pasted\ntext"); s.out("paste-buffer", "-p"); s.settle(); s.screen("paste"); s.run("display-popup", "-C"); ended(s, p)
    p = started(s, "display-popup", "printf '\\033]52;c;aGVsbG8=\\007\\033[6n\\033[>c\\033]11;?\\007'; cat -v"); s.screen("asks"); s.run("show-buffer"); s.run("display-popup", "-C"); s.run("set", "-g", "set-clipboard", "on"); ended(s, p)
    p = started(s, "display-popup", "printf '\\033]52;c;aGVsbG8=\\007'; cat -v"); s.run("show-buffer"); s.run("display-popup", "-C"); ended(s, p)
    p = started(s, "display-popup", "printf '\\033[?1049h\\033[?25lfull\\033[5;5Hscreen\\033]2;title\\007'; cat"); s.screen("full screen"); s.run("display-message", "-p", "#{pane_title}"); s.run("kill-session"); s.screen("session gone"); ended(s, p); s.close()

@group
def panes_numbers(s):
    overlay_setup(s); s.run("display-panes", "-d", "0"); s.screen("open", styles=True); s.run("list-panes", "-F", "#{pane_index} #{pane_mode} #{window_zoomed_flag} #{pane_width}x#{pane_height} #{pane_unzoomed_width}x#{pane_unzoomed_height}"); s.keys("1"); s.screen("one"); s.run("display-message", "-p", "#{pane_index}")
    s.run("split-window", "-d", "exec cat"); s.run("split-window", "-dh", "-t", ":.0", "exec cat"); s.run("split-window", "-d", "-t", ":.1", "exec cat"); s.run("display-panes", "-d", "0"); s.screen("five", styles=True)
    for keys in (["9"], ["C-a"], ["Up"], ["z"]): s.keys(*keys); s.run("display-message", "-p", "#{pane_index} #{pane_mode}"); s.run("display-panes", "-d", "0", show=False)
    s.keys("q"); s.run("display-panes", "-N", "-d", "0"); s.keys("1"); s.run("display-message", "-p", "#{pane_index} #{pane_mode}"); s.keys("q"); s.run("display-panes", "-d", "0", "kill-pane -t '%%'"); s.keys("0"); s.screen("killed")
    s.run("display-panes", "-Z", "-d", "0"); s.screen("not zoomed", styles=True); s.keys("q"); s.run("display-panes", "-d", "x"); s.run("display-panes", "-d", "-1"); s.run("display-panes", "-d", "300", "-Z"); time.sleep(0.5); s.screen("time over")
    s.run("display-panes", "-k", "-d", "0"); s.keys("q"); s.screen("pane gone"); s.run("display-panes", "-d", "0", "what %%"); s.keys("0"); s.screen("bad command"); s.close()

@group
def panes_shapes(s):
    overlay_setup(s, "display-panes-border-style fg=red", "display-panes-active-colour green", "display-panes-colour cyan"); s.run("set", "-g", "display-panes-format", "#[align=centre]#{pane_id} #{pane_index}")
    for i in range(11): s.run("split-window", "-d", "-t", ":.0", "exec cat", show=False); s.run("select-layout", "tiled", show=False)
    s.run("display-panes", "-d", "0"); s.screen("letters", styles=True); s.keys("b"); s.run("display-message", "-p", "#{pane_index}")
    for position in ("top", "bottom"): s.run("set", "-g", "pane-border-status", position); s.run("display-panes", "-d", "0"); s.screen(position, styles=True); s.out("resize-window", "-x", "40", "-y", "12"); s.screen("smaller " + position, styles=True); s.out("resize-window", "-x", "80", "-y", "24"); s.keys("q")
    s.run("set", "-g", "pane-border-status", "off"); s.run("new-pane", "-d", "-x", "30", "-y", "8", "-X", "5", "-Y", "3", "exec cat"); s.run("new-pane", "-d", "-x", "20", "-y", "6", "-X", "60", "-Y", "18", "exec cat"); s.run("new-pane", "-d", "-x", "20", "-y", "5", "-X", "0", "-Y", "0", "exec cat")
    s.run("display-panes", "-d", "0"); s.screen("floating", styles=True); s.keys("q"); s.run("select-window", "-t", ":second"); s.run("split-window", "-v"); s.run("display-panes", "-d", "0", "-s", ":first", "display-message 'chose %%'"); s.screen("another window", styles=True); s.keys("2"); s.screen("chosen"); s.close()

@group
def panes_mouse(s):
    overlay_setup(s, "mouse on"); s.run("display-panes", "-d", "0"); clicked(s, (0, 60, 10, "M"), (0, 60, 10, "m")); s.screen("clicked"); s.run("display-message", "-p", "#{pane_index} #{pane_mode}"); time.sleep(0.4)
    s.run("display-panes", "-d", "0"); clicked(s, (64, 10, 10, "M"), (0, 41, 5, "M"), (0, 41, 5, "m")); s.screen("wheel and border"); s.run("display-message", "-p", "#{pane_index} #{pane_mode}"); s.close()

@group
def clock(s):
    """The time itself differs, so only what is around it and that the digits are there."""
    overlay_setup(s, "clock-mode-colour red"); s.run("clock-mode"); s.run("display-message", "-p", "#{pane_mode} #{cursor_flag} #{pane_in_mode}"); s.note("dots", str("#" in s.out("capture-pane", "-p")))
    s.keys("x"); s.screen("left"); s.run("clock-mode", "-t", ":.1"); s.run("clock-mode", "-t", ":.1"); s.run("display-message", "-p", "-t", ":.1", "#{pane_mode} #{pane_in_mode}"); s.run("send-keys", "-t", ":.1", "x"); s.screen("both left"); s.run("clock-mode", "extra")
    for style in ("0", "1", "2", "3", "12", "24", "12-with-seconds", "x"): s.run("set", "-g", "clock-mode-style", style)
    s.run("clock-mode"); s.out("resize-window", "-x", "20", "-y", "5"); s.settle(); s.note("small", re.sub(r"\d", "9", s.out("capture-pane", "-pe"))); s.close()

@group
def pasted_in_pane(s):
    """Text pasted in the terminal, for a program that wants marks around it and one that does not."""
    overlay_setup(s); s.out("set-buffer", "some\ttext"); s.run("respawn-pane", "-k", "cat -v"); s.settle(); s.out("paste-buffer", "-p"); s.keys("Enter"); s.screen("without")
    s.run("respawn-pane", "-k", "printf '\\033[?2004h'; cat -v"); s.settle(); s.out("paste-buffer", "-p"); s.keys("Enter"); s.screen("with"); s.run("command-prompt"); s.out("paste-buffer", "-p"); s.settle(); s.screen("in a prompt"); s.keys("Escape")
    s.run("display-menu", *ITEMS); s.out("set-buffer", "jxf rest"); s.out("paste-buffer", "-p"); s.settle(); s.screen("in a menu"); picked(s); s.close()

@group
def cursors(s):
    """The shape and colour of the cursor from the options, as the terminal gets them."""
    overlay_setup(s); look = lambda name: (s.settle(), s.note(name, s.out("display-message", "-p", "#{cursor_shape} #{cursor_blinking} #{cursor_colour} #{cursor_flag}")))
    look("start")
    for style in ("block", "blinking-block", "underline", "blinking-underline", "bar", "blinking-bar", "default"): s.run("set", "-g", "cursor-style", style); look(style)
    s.run("set", "-g", "cursor-colour", "red"); look("red"); s.run("set", "-g", "cursor-style", "bar"); s.run("copy-mode"); look("copy mode"); s.keys("q"); s.run("set", "-p", "cursor-style", "underline"); s.run("set", "-p", "cursor-colour", "#00ff00"); look("of the pane")
    p = started(s, "display-popup", "cat"); look("popup"); s.run("display-popup", "-C"); ended(s, p); s.run("respawn-pane", "-k", "printf '\\033[1 q\\033]12;blue\\007'; cat"); look("the program's"); s.run("command-prompt"); look("prompt"); s.close()

@group
def from_a_file(s):
    """What commands of a file know: its name, and the key or the mouse that made source-file run."""
    def file(name, text):
        with open(os.path.join(s.folder, name), "w") as f: f.write(text)
        return os.path.join(s.folder, name)
    s.run("new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat -v"); s.run("set-option", "-g", "mouse", "on"); s.open("attach-session", "-t", "one"); s.settle()
    inner = file("inner 100%d.conf", "set-option -agF @names ' inner:#{current_file}'\n")
    outer = file("outer.conf", f"set-option -gF @names 'outer:#{{current_file}}'\nsource-file '{inner}'\nset-option -agF @names ' again:#{{current_file}}'\nsend-keys\nset-option -gF @mouse 'x#{{mouse_x}} y#{{mouse_y}} #{{mouse_word}}'\n")
    def seen(title): s.settle(); s.note(title, s.run("display-message", "-p", "#{@names} | #{@mouse} | here:#{current_file}", show=False)); s.screen(title); s.run("set-option", "-g", "@names", "none", show=False); s.run("set-option", "-g", "@mouse", "none", show=False)
    s.run("source-file", outer); seen("from a command")
    s.run("bind-key", "-n", "F5", "source-file", outer); s.keys("F5"); seen("from a key")
    s.run("bind-key", "-n", "MouseDown1Pane", "source-file", outer); s.text("one two three"); s.text("\033[<0;6;2M"); s.text("\033[<0;6;2m"); seen("from the mouse")
    s.run("bind-key", "-n", "F6", "if-shell", "-F", "1", f"source-file '{outer}'"); s.keys("F6"); seen("from a key, in if-shell")
    s.run("set-hook", "-g", "after-rename-window", f"source-file '{outer}'"); s.run("rename-window", "new"); seen("from a hook"); s.close()

@group
def display_input(s):
    """Text for an empty pane is there as soon as it is written, and what happens if the pane goes."""
    s.run("new-session", "-d", "-s", "one", "-x", "40", "-y", "10", "cat"); shown = lambda title: (time.sleep(0.5), s.note(title, s.run("capture-pane", "-p", "-t", "one:.1", show=False)))
    s.run("split-window", "-d", "-E"); s.run("display-message", "-I", "-t", "one:.0", stdin="no"); s.run("display-message", "-I", "-t", "one:.1", stdin="at once\n"); shown("at once")
    def start(*words): return subprocess.Popen([*s.command, *words], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=s.env, cwd=s.folder)
    def write(p, text):
        try: p.stdin.write(text); p.stdin.flush()
        except BrokenPipeError: s.note("write", "nobody reads")
    p = start("display-message", "-I", "-t", "one:.1"); write(p, b"first \033[1;"); shown("first part"); write(p, b"31msecond\r\n"); shown("second part"); p.stdin.close(); s.note("end", f"{p.wait(5)} {p.stdout.read()}")
    p = start("display-message", "-I", "-t", "one:.1"); write(p, b"third"); shown("third part"); s.run("kill-pane", "-t", "one:.1"); time.sleep(0.3)
    s.note("while nothing is written", str(p.poll())); write(p, b"more"); time.sleep(0.5); s.note("after more", f"{p.poll()}"); p.kill(); p.wait(); s.run("list-panes", "-F", "#{pane_index} #{pane_dead}"); s.close()

@group
def terminals(s):
    """What becomes of the capabilities of terminals of several kinds."""
    s.run("start-server", ";", "set-option", "-g", "exit-empty", "off", ";", "new-session", "-d", "-s", "one", "-x", "80", "-y", "24", "cat")
    s.run("set-option", "-ga", "terminal-overrides", ",rxvt:Ms=bad,linux:am@"); s.run("set-option", "-ga", "terminal-features", ",ansi:rectfill:margins:utf8:sixel")
    for term, words in (("xterm-256color", ()), ("screen", ("-T", "utf8")), ("linux", ()), ("vt100", ("-T", "256,nosuch")), ("ansi", ()), ("rxvt", ("-u",)), ("tmux-256color", ("-T", "RGB,sync,hyperlinks"))):
        s.open(*words, "attach-session", "-t", "one", before=f"TERM={term} LC_CTYPE=C", alternate=term not in ("vt100", "ansi", "linux")); s.settle(); time.sleep(0.3)
        s.note(term, s.run("list-clients", "-F", "#{client_termname} utf8 #{client_utf8} features #{client_termfeatures}", show=False) + s.run("show-messages", "-T", show=False))
        s.run("refresh-client", "-T", "clipboard,utf8", show=False); s.note("with more features", s.run("list-clients", "-F", "utf8 #{client_utf8} features #{client_termfeatures}", show=False) + s.run("show-messages", "-T", show=False).split("\n")[0])
        s.run("detach-client", "-s", "one", show=False); s.out("kill-server"); time.sleep(0.2)
    s.close()

@group
def jobs_at_exit(s):
    """What still runs when the last session or the server ends, and what copy-mode does with -S after -d has left it."""
    file = s.folder + "/jobs"
    for how in ("kill-session", "kill-server"):
        s.run("new-session", "-d", "cat"); s.run("run-shell", "-b", "sleep 0.5; echo done >>$HOME/jobs"); s.run(how); time.sleep(1.2); s.run("list-sessions")
        s.note("after " + how, open(file).read() if os.path.exists(file) else "nothing was written")
        if os.path.exists(file): os.remove(file)
    s.run("new-session", "-d", "-x", "80", "-y", "24", "cat"); s.open("attach-session"); s.settle()
    s.run("copy-mode", "-u"); s.run("copy-mode", "-d", "-e", "-S"); s.run("display-message", "-p", "#{pane_in_mode} #{pane_mode}"); s.screen("left at the end"); s.close()

@group
def history_counts(s):
    """How many lines went into the history and out of it."""
    counts = lambda title: (time.sleep(0.4), s.note(title, s.run("display-message", "-p", "#{history_size} of #{history_limit} added #{history_added} collected #{history_collected} generation #{history_generation}", show=False)))
    s.run("start-server", ";", "set-option", "-g", "history-limit", "50", show=False)
    s.run("new-session", "-d", "-s", "one", "-x", "40", "-y", "10", "exec sh", ";", "set-option", "-g", "history-limit", "50", ";", "respawn-pane", "-k", "exec sh"); s.run("set-option", "-g", "history-limit", "50", show=False)
    s.run("new-window", "exec sh"); counts("new")
    for title, line in (("a few", "seq 1 30"), ("many", "seq 1 200"), ("cleared screen", "clear"), ("a region", "printf '\\033[2;5r\\033[5;1H\\n\\n\\n\\033[r'"), ("long lines", "seq -s, 1 300")): s.run("send-keys", line, "Enter", show=False); counts(title)
    s.run("resize-window", "-x", "30", show=False); counts("narrower"); s.run("resize-window", "-y", "5", show=False); counts("lower"); s.run("resize-window", "-y", "15", show=False); counts("higher")
    s.run("clear-history", show=False); counts("cleared"); s.run("send-keys", "seq 1 40", "Enter", show=False); counts("again"); s.close()


@group
def lent_terminal(s):
    """While a client is locked, keys are for the lock command, and the server still answers."""
    s.run("new-session", "-d", "-x", "80", "-y", "24", "cat"); s.run("set", "-g", "lock-command", "read a; echo \"got $a\" >$HOME/locked"); s.open("attach-session"); s.settle()
    for how in ("lock-client", "lock-session", "lock-server"):
        s.run(how); time.sleep(0.3); s.text("some words"); s.run("display-message", "-p", "still here"); s.keys("Enter"); time.sleep(0.3)
        s.note("the lock command", open(s.folder + "/locked").read() if os.path.exists(s.folder + "/locked") else "nothing"); s.screen("after " + how)
    s.text("for the pane"); s.screen("typed"); s.close()


def main():
    reference, candidate, *names = sys.argv[1:]
    with open("/sys/class/dmi/id/product_name") as f:
        if f.read().strip() != "BashOS-Disposable": sys.exit("compare.py: only in the test VM")
    # A merge can lose the line with @group, and then nobody would notice that the group does not run.
    lost = [n for n, f in globals().items() if n not in GROUPS and hasattr(f, "__code__") and f.__code__.co_varnames[:f.__code__.co_argcount] == ("s",) and "close" in f.__code__.co_names]
    if lost: sys.exit(f"compare.py: without @group: {' '.join(lost)}")
    if unknown := [n for n in names if n not in GROUPS]: sys.exit(f"compare.py: no such group: {' '.join(unknown)}")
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
        diff = list(difflib.unified_diff(*both, "tmux", "kmux", lineterm="", n=2))
        # A group that ended too early on both sides has compared nothing after that, so it is not the same.
        stopped = [f"{side} stopped: {log[i + 1] if i + 1 < len(log) else ''}" for side, log in zip(("tmux", "kmux"), both) for i, l in enumerate(log) if l == "--- stopped"]
        different += bool(diff or stopped)
        print(f"{'DIFFERENT' if diff or stopped else 'SAME'} {name}: {steps} steps")
        for l in stopped: print("    " + l)
        if diff: print("\n".join("    " + l for l in diff[:80]))
        # Never lost, however much else is different.
        for l in diff[80:][next((i for i, l in enumerate(diff[80:]) if "memory check" in l), len(diff)):][:45]: print("    " + l)
    print(f"groups the same: {len(names) - different}, different: {different}")
    return bool(different)
sys.exit(main())
