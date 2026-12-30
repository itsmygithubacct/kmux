#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""random_commands.py REFERENCE CANDIDATE [SEED]

Runs random commands in many kmux servers for about 40 seconds and shows what made one of them crash
or stop answering. Use a build with SANITIZE=1. Only for a VM: the programs under test start shells. To run it:
KMUX_COMPARE_SCRIPT=tests/e2e/random_commands.py vm/compare build-asan/kmux [SEED]
The same seed gives the same commands. Exit status: 0 nothing found, 1 problems."""
import os, random, shlex, signal, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

SECONDS, SERVERS, LINE = 40, 12, 25
# Not kill-server, which ends the test, and nothing that waits for somebody.
LEFT_OUT = {"kill-server", "wait-for", "start-server", "lock-server", "lock-session", "lock-client"}
TARGETS = ["", "one", "two", "one:0", "two:1", "one:0.0", "one:.1", ":.+", ":+", ":-", "%0", "%1", "%2", "%5", "@0", "@1", "$0", "$1", "~", "!",
           "{last}", "{marked}", ":{end}", ":.{top-right}", ":.{left-of}", "=", "none", "x:y.z", "%99999999999", ":.-1", "\x01"]
WORDS = ["", "0", "1", "2", "7", "-1", "50%", "100%", "99999", "4294967295", "-99999999999", "name", "a:b.c", "é漢字", "#{pane_id}", "#{W:#{P:#{pane_index}}}",
         "#{E:@v}", "#(echo hi)", "#{pane_command_output_start}", "#{pane_command_output_end}", "-3.7", "0.99999", "cat",
         "while printf '\\033]133;C\\007a\\nb\\033]133;D;1\\007\\033]133;A\\007'; do sleep 0.2; done", "exit 1", "sleep 0.1", "", "red", "bg=red,fg=blue", "top-left", "back", "forward-loop", "C-a", "M-Left", "F5", "status", "mode-keys",
         "status-left", "main-pane-width", "pane-border-status", "top", "remain-on-exit", "synchronize-panes", "on", "off", "@v", "after-new-window", "display-message x",
         "set -g @v 1", "split-window", "tiled", "even-horizontal", "main-vertical", "{\"V\":2,\"L\":{\"t\":\"p\",\"w\":80,\"h\":24,\"x\":0,\"y\":0,\"i\":0}}",
         "b25d,80x24,0,0,0", "buffer0", "root", "prefix", "x" * 300, "-", ";", "%", "[", "command-alias[1]", "zz=ls"]

class Server:
    def __init__(self, binary, folder, seed):
        self.binary, self.folder, self.random, self.log = binary, folder, random.Random(seed), []
        self.good = 0; self.errors = set()
        os.makedirs(folder)
        self.env = {"PATH": "/usr/bin:/bin", "LC_CTYPE": "C.UTF-8", "HOME": folder, "TMUX_TMPDIR": folder, "TERM": "xterm-256color", "SHELL": "/bin/sh"}
        self.env["ASAN_OPTIONS"] = self.env["UBSAN_OPTIONS"] = f"detect_leaks=0:handle_abort=1:print_stacktrace=1:log_path={folder}/check"
        text = self.run("list-commands", "-F", "#{command_list_name}\t#{command_list_usage}", start=True).stdout
        self.commands = []
        for line in text.splitlines():
            name, usage = line.split("\t", 1)
            if name in LEFT_OUT: continue
            flags = []
            for part in usage.replace("]", "").split("["):
                if not part.startswith("-"): continue
                words = part.split()
                if len(words) == 1: flags += [(f, False) for f in words[0][1:]]
                else: flags.append((words[0][1:2], True))
            words = [p for p in usage.replace("[", " [").split() if not p.startswith("[-")]
            takes = usage.rstrip("]").split("]")[-1].strip() or (usage.endswith("]") and not usage.split("[")[-1].startswith("-"))
            self.commands.append((name, flags, bool(takes and words)))

    def run(self, *args, start=False, stdin=""):
        if start: args = ("new-session", "-d", "-s", "one", "cat", ";", "new-session", "-d", "-s", "two", "cat", ";", *args)
        return subprocess.run([self.binary, "-f/dev/null", *args], env=self.env, cwd=self.folder, capture_output=True, text=True,
                              errors="replace", timeout=10, input=stdin)

    def command(self):
        r = self.random; name, flags, takes = r.choice(self.commands); out = [name]
        for flag, value in r.sample(flags, min(len(flags), r.choice((0, 1, 1, 2, 3)))):
            if flag == "W" and name in ("split-window", "new-pane"): continue # waits
            out.append("-" + flag)
            if flag == "N" and name == "send-keys": out.append("3"); continue # billions of keys take long in tmux too
            if value: out.append(r.choice(TARGETS[:16] if r.random() < 0.8 else TARGETS) if flag in "st" else r.choice(WORDS))
        return out + [r.choice(WORDS) for _ in range(r.choice((0, 1, 1, 2, 3) if takes else (0,) * 9 + (1,)))]

    def work(self, end):
        done = 0
        while time.time() < end:
            # Each command in a run-shell -C of its own, so that an error in one does not stop the others.
            line = [shlex.join(self.command()) for _ in range(LINE)]
            self.log.append(line); done += LINE
            try:
                r = self.run("source-file", "-", stdin="".join("run-shell -C " + shlex.quote(l) + "\n" for l in line)); errors = r.stderr.splitlines(); self.good += LINE - len(errors); self.errors |= {l[:14] for l in errors}
                if "server exited unexpectedly" in r.stderr or "lost server" in r.stderr: return done, "server gone"
            except subprocess.TimeoutExpired:
                try: self.run("list-sessions")
                except subprocess.TimeoutExpired:
                    for pid in filter(str.isdigit, os.listdir("/proc")): # where is it? The report says
                        try:
                            with open(f"/proc/{pid}/environ", "rb") as f: mine = f"TMUX_TMPDIR={self.folder}\0".encode() in f.read()
                            if mine and os.readlink(f"/proc/{pid}/exe") == os.path.realpath(self.binary): os.kill(int(pid), signal.SIGABRT)
                        except OSError: pass
                    time.sleep(2); return done, "does not answer"
            except ValueError: continue
            if any(n.startswith("check.") for n in os.listdir(self.folder)): return done, "memory check"
            if self.random.random() < 0.1 or "one" not in self.run("list-sessions").stdout:
                self.run("list-sessions", start=True)
        return done, None

def main():
    _, candidate, *seed = sys.argv[1:]
    with open("/sys/class/dmi/id/product_name") as f:
        if f.read().strip() != "BashOS-Disposable": sys.exit("random_commands.py: only in the test VM")
    seed = int(seed[0]) if seed else 1; root = tempfile.mkdtemp(prefix="rnd."); end = time.time() + SECONDS
    servers = [Server(candidate, f"{root}/{n}", seed * 1000 + n) for n in range(SERVERS)]
    with ThreadPoolExecutor(SERVERS) as pool: results = list(pool.map(lambda s: s.work(end), servers))
    seen = set()
    for n, (s, (done, problem)) in enumerate(zip(servers, results)):
        if not problem: continue
        report = ""
        for name in sorted(os.listdir(s.folder)):
            if name.startswith("check."):
                with open(f"{s.folder}/{name}", errors="replace") as f: report += f.read()
        frames = [l.strip() for l in report.splitlines() if l.strip().startswith("#") and " in " in l or "ERROR:" in l or "runtime error" in l]
        key = tuple(l.split(" in ")[-1] for l in [f for f in frames if " in " in f][:3])
        print(f"server {n}: {problem} after {done} commands")
        if report and key in seen: print("  as before"); continue
        seen.add(key); print("  last commands:")
        for line in s.log[-1]: print("   ", line[:160])
        print("\n".join("  " + l[:160] for l in frames[:24]))
    print(f"{len(servers[0].commands)} commands, {sum(len(f) for _, f, _ in servers[0].commands)} flags; {sum(s.good for s in servers)} commands without "
          f"an error, {len(set().union(*(s.errors for s in servers)))} kinds of errors")
    print(f"seed {seed}: {sum(r[0] for r in results)} commands run, {sum(bool(r[1]) for r in results)} of {SERVERS} servers had problems")
    return any(r[1] for r in results)
if __name__ == "__main__": sys.exit(main())
