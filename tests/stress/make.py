# SPDX-License-Identifier: MIT
"""Makes the list of steps for one round from a random number generator. play.py says what the steps mean."""
import json, re, shlex
from data import garbage
from words import *

def old_layout(r, w, h, x=0, y=0, depth=0):
    """A layout as list-windows prints it, without the checksum. Mostly the sizes fit."""
    text = f"{w}x{h},{x},{y}"
    if depth > 4 or min(w, h) < 5 or r.random() < 0.3 + depth / 8: return f"{text},{r.randrange(20)}"
    across = r.random() < 0.5; total = w if across else h; first = r.randrange(1, total - 2); wrong = r.choice([0] * 20 + [1, -1, 100])
    parts = [(first, 0), (total - first - 1 + wrong, first + 1)]
    children = [old_layout(r, *((size, h, x + at, y) if across else (w, size, x, y + at)), depth + 1) for size, at in parts]
    return text + "{["[not across] + ",".join(children) + "}]"[not across]

def new_layout(r, w, h, x=0, y=0, depth=0):
    cell = {"t": "p", "w": w, "h": h, "x": x, "y": y}
    if depth > 4 or min(w, h) < 5 or r.random() < 0.3 + depth / 8:
        cell.update({k: v for k, v in (("a", True), ("l", r.randrange(4)), ("i", r.randrange(9)), ("z", r.randrange(4)), ("I", r.randrange(20))) if r.random() < (0.8 if k == "i" else 0.15)}); return cell
    across = r.random() < 0.5; total = w if across else h; first = r.randrange(1, total - 2)
    cell.update(t="h" if across else "v", c=[new_layout(r, *((size, h, x + at, y) if across else (w, size, x, y + at)), depth + 1) for size, at in ((first, 0), (total - first - 1, first + 1))])
    if r.random() < 0.1: cell[r.choice(["w", "h", "x", "y", "t", "c", "q"])] = r.choice([-1, 0, 99999, 1e30, "p", None, [], {}])
    return cell

def layout(r):
    w, h = r.choice([(80, 24), (80, 23), (200, 60), (30, 10), (1, 1), (9999, 9999)])
    if r.random() < 0.5: return json.dumps({"V": r.choice([2] * 9 + [1, 3]), "L": new_layout(r, w, h)}, separators=(",", ":"))
    text = old_layout(r, w, h); total = 0
    for c in text.encode(): total = ((total >> 1) + ((total & 1) << 15) + c) & 0xffff
    return f"{total:04x},{text}"

class Maker:
    def __init__(self, random, usage, options, hooks, variables=()):
        """usage: lines of "name usage" from list-commands; options: (flags, name) pairs; hooks: names."""
        self.r = random; self.commands = {}; self.options = options; self.hooks = hooks; self.variables = variables
        for line in usage:
            name, _, text = line.partition(" "); self.commands[name] = self.parse(text)
        self.weights = {n: 1 for n in self.commands}
        for name in ("kill-server", "start-server", "lock-server", "server-access", "suspend-client"): self.weights.pop(name, None)
        for name in ("split-window", "new-pane", "new-window", "join-pane", "break-pane", "swap-pane", "swap-window", "move-pane", "move-window", "resize-pane", "select-layout", "respawn-pane", "link-window",
                     "send-keys", "copy-mode", "choose-tree", "command-prompt", "display-menu", "display-popup", "resize-window", "customize-mode", "select-pane", "kill-pane", "rotate-window", "display-panes"):
            if name in self.weights: self.weights[name] = 4
        for name in ("lock-client", "lock-session", "detach-client", "kill-session", "wait-for"):
            if name in self.weights: self.weights[name] = 0.4
        self.names = list(self.weights); self.numbers = [self.weights[n] for n in self.names]

    @staticmethod
    def parse(text):
        """Flags without a value, flags with the name of their value, and names of what follows."""
        flags, values = [], []
        for m in re.finditer(r"\[-(\w+)(?: ([^\]]+))?\]", text):
            if m[2]: values.append((m[1][0], m[2]))
            else: flags += m[1]
        rest = re.sub(r"\[-(\w+)(?: ([^\]]+))?\]", "", text)
        return flags, values, re.findall(r"[a-z][a-z-]+", rest)

    def pick(self, items): return self.r.choice(items)

    def value(self, name, depth=0):
        r = self.r
        if r.random() < 0.03: return self.pick(TEXTS)
        if name == "layout-name" and r.random() < 0.6: return layout(r)
        if name in ("format", "filter") and self.variables and r.random() < 0.3: return f"#{{{self.pick(self.variables)}}}"
        for part, items in (("session", SESSIONS), ("window-name", TEXTS), ("window", WINDOWS), ("pane", PANES), ("style", STYLES), ("shell-command", None), ("command", None), ("format", FORMATS), ("filter", FORMATS), ("template", None),
                            ("layout-name", LAYOUTS), ("key-table", TABLES), ("key", KEYS), ("path", FILES), ("directory", FILES), ("order", ORDERS), ("prompt-type", ["command", "search", "target", "window-target", "x"]),
                            ("border-lines", WORDS), ("buffer-name", ["b0", "b1", "b2", "buffer0", "buffer1", ""]), ("client", ["", "", "/dev/pts/1", "/dev/pts/2", "/dev/pts/3", "nosuch", "client-1", "="]),
                            ("environment", ["A=b", "A", "=", "", "TERM=screen"]), ("flags", ["read-only", "ignore-size", "active-pane", "no-output", "pause-after=1", "!read-only", "wait-exit", "x", "new-layouts,no-detach-on-destroy"]),
                            ("XxY", ["80x24", "1x1", "200,60", "@1:40x10", "0x0", "10000x10000", "x", "@1:"]), ("pane:state", ["%0:on", "%1:off", "%2:pause", "%1:continue", "x"]), ("name:what:format", ["a:%*:#{pane_id}", "b:@*:#{window_layout}", "c::x", "a", ""]),
                            ("pane:report", ["%0:\033]10;rgb:1/2/3\007", "x"]), ("position", ["C", "R", "P", "M", "W", "S", "0", "5", "-3", "9999", "50%", "#{e|+|:#{popup_width},1}"]), ("option", None), ("hook", self.hooks), ("event", self.hooks),
                            ("menu", None)):
            if part not in name: continue
            if items: return self.pick(items)
            if part == "shell-command": return self.pick(SHELL)
            if part == "option": return self.pick(self.options)[1]
            break
        if name in ("command", "template"): return self.line(depth + 1) if depth < 2 else "display-message nested"
        if name in ("width", "height", "size", "percentage"): return self.pick(SIZES)
        if name in ("lines", "columns", "adjustment", "x-position", "y-position", "z-index", "delay", "duration", "repeat-count", "start-line", "end-line", "position"): return self.pick(NUMBERS)
        return self.pick(r.choice([TEXTS, NUMBERS, WORDS, KEYS, FORMATS]))

    def command(self, name=None, depth=0):
        """One command as a list of words."""
        r = self.r; name = name or r.choices(self.names, self.numbers)[0]; flags, values, rest = self.commands[name]
        few = r.choice([0.05, 0.15, 0.4]); words = [name]
        words += ["-" + f for f in flags if r.random() < few]
        for flag, kind in values:
            if r.random() < (0.6 if flag in "ts" else few): words += ["-" + flag, self.value(kind, depth)]
            # Four thousand million keys take as long in tmux.
            if words[-2:-1] == ["-N"] and name == "send-keys" and re.fullmatch(r"\+?\d{4,}", words[-1]): words[-1] = "1000"
        if r.random() < 0.02: words.append("-" + self.pick("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"))
        if name in ("set-option", "set-window-option"): return ["set-option", *self.option()]
        if name == "set-hook" and r.random() < 0.8: return ["set-hook", *[f for f in ("-g", "-a", "-p", "-w", "-u", "-R") if r.random() < 0.3], self.pick(self.hooks), *([] if r.random() < 0.1 else [self.hook()])]
        if name == "send-keys" and r.random() < 0.4: return [*words, "-X", self.pick(COPY), *([self.pick(TEXTS + NUMBERS)] if r.random() < 0.3 else [])]
        if name == "send-keys": return [*words, *[self.pick(KEYS) for _ in range(r.randrange(6))]]
        if name == "display-menu":
            for _ in range(r.choice([0, 1, 3, 8, 40])): words += [""] if r.random() < 0.2 else [self.pick(TEXTS + FORMATS), self.pick(KEYS), self.line(depth + 1) if depth < 2 else ""]
            return words
        if name in ("run-shell", "if-shell", "pipe-pane"): words += [self.pick(JOBS)] if r.random() < 0.9 else []; rest = ["command"] * r.choice([1, 2]) if name == "if-shell" else []
        if name == "source-file": return [*words, self.pick(FILES)]
        if name == "bind-key": return [*words, self.pick(KEYS), self.line(depth + 1) if depth < 2 else "display-message x"]
        if name in ("wait-for",): return [*words, self.pick(["c1", "c2"])]
        for kind in rest[:2]:
            if r.random() < 0.65: words.append(self.value(kind, depth))
        return words

    def hook(self):
        """What a hook does: mostly it removes what it is about."""
        return self.pick(["kill-pane", "kill-window", "kill-session", "respawn-pane -k cat", "respawn-window -k cat", "break-pane", "swap-pane -U", "unlink-window -k", "detach-client", "rename-window x", "rename-session s9", "select-pane -t :.+", "next-window",
                          "new-window", "split-window cat", "resize-pane -Z", "kill-pane -a", "move-window -r", "select-layout tiled", "choose-tree", "display-message hook", "set-hook -gu after-new-window", "set -g status off", "run-shell -b 'true'", "join-pane -s :.+",
                          "command-prompt", "copy-mode", "run-shell '$K kill-window'", "display-message -p '#{hook} #{hook_pane}'", "nosuch", "{", self.line(1)])

    def option(self):
        r = self.r; flags, name = self.pick(self.options); words = [flags] if r.random() < 0.8 else ["-g"]
        words += [f for f in ("-a", "-u", "-F", "-q", "-o", "-U") if r.random() < 0.07]
        if name in ("exit-empty", "exit-unattached", "default-shell", "lock-command"): name = "@user"
        if "[" not in name and r.random() < 0.05: name += self.pick(["[0]", "[1]", "[99999999999]", "[-1]", "[", "[a]"])
        kind = STYLES if name.endswith("style") else FORMATS if re.search("format|string|status-(left|right)$", name) else SIZES + NUMBERS if re.search("time|limit|length|width|height|interval|size|index", name) else WORDS
        if name.endswith("command"): kind = JOBS if name == "copy-command" else SHELL
        if name in self.hooks: return [*words, name, self.hook()]
        return [*words, name, *([] if r.random() < 0.05 else [self.pick(kind if r.random() < 0.85 else TEXTS + NUMBERS + STYLES + FORMATS)])]

    def line(self, depth=0):
        """A command line as text, sometimes of several commands."""
        r = self.r
        return " ; ".join(" ".join(shlex.quote(w) for w in self.command(depth=depth)) for _ in range(r.choice([1, 1, 1, 2, 3])))

    def config(self):
        """A text that is a configuration file, or was one."""
        r = self.r; lines = [self.line() for _ in range(r.randrange(1, 12))]
        for _ in range(r.randrange(6)): lines.insert(r.randrange(len(lines) + 1), self.pick(["%if 1", "%endif", "%else", "%elif #{", "%hidden A=b", "A=b", "bind x {", "}", "{", "'", '"', "\\", "# x", "set -g @loop '#{E:@loop}'", "source-file $D/conf", "\u6f22", "if -F 1 {\n new-window\n}"]))
        text = "\n".join(lines)
        if r.random() < 0.3: at = r.randrange(len(text) + 1); text = text[:at] + garbage(r, 20).decode("latin1").replace("\0", "") + text[at:]
        return text

    def typed(self):
        """What a terminal sends: keys, mouse, answers and nonsense."""
        r = self.r; out = ""
        for _ in range(r.choice([1, 1, 3, 10, 60])):
            kind = r.random()
            if kind < 0.3: out += self.pick(["a", "q", "y", "n", "\r", "\t", " ", "x", "j", "k", "/", ":", "\033", "\x7f", "0", "\033[A", "\033[B", "\033[C", "\033[D", "\033[5~", "\033[6~", "\033OP", "\u6f22", "\x03", "\x04", "\033a", "\033[H", "\033[F"])
            elif kind < 0.55: out += "\x02" + self.pick(list("%\"cxn!zo{}[]w=sf'?;,.$:&tqdDmM~ pl0123456789-#") + ["\033[A", "\033[1;5C", "\033[1;3B", "\x02", "\x0f", "\033[5~", "\0331", "\0335"]) + self.pick(["", "", "y", "\r", "q"])
            elif kind < 0.85:
                x, y = r.choice([1, 2, 5, 10, 20, 39, 40, 41, 60, 80, 200, 9999]), r.choice([1, 2, 5, 12, 23, 24, 25, 60, 9999]); button = self.pick([0, 0, 0, 1, 2, 2, 32, 32, 34, 35, 64, 65, 8, 16, 4, 128, 255])
                out += f"\033[<{button};{x};{y}{self.pick('MMm')}"
                if r.random() < 0.4: out += f"\033[<32;{x + r.randrange(-3, 9)};{y + r.randrange(-3, 5)}M\033[<0;{x};{y}m"
            elif kind < 0.93: out += self.pick(["\033[I", "\033[O", "\033[200~pasted\ntext\033[201~", "\033[200~unfinished", "\033[201~", "\033[?1;2c", "\033[>41;320;0c", "\033P>|kitty(0.40)\033\\", "\033]10;rgb:ffff/0000/1111\007", "\033]11;rgb:0/0/0\033\\", "\033[?997;1n", "\033]52;c;aGVsbG8=\007",
                                                "\033]52;c;", "\033[4;600;800t", "\033[97;5u", "\033[27;5;97~", "\033[1;1R", "\033[M !!", "\033[M", "\033]4;1;rgb:1/1/1\007", "\033[?62;4;52c"])
            else: out += garbage(r, 30).decode("latin1")
        return out

    def session(self, slot):
        """Someone works in one of the modes for a while, and what the mode shows may go away."""
        r = self.r; mode = self.pick(["customize-mode", "customize-mode", "choose-tree", "choose-tree -w", "choose-tree -s", "choose-buffer", "choose-client", "switch-mode", "command-prompt", "command-prompt -P", "command-prompt -b -p a,b 'display %1'", "copy-mode", "copy-mode -u", "confirm-before 'kill-pane'"])
        if r.random() < 0.3: yield ["open", slot, *r.choice([(80, 24), (200, 60), (40, 12)]), ["attach-session"]]
        for i in range(r.randrange(3)): yield ["wait", ["set-buffer", "-b", f"b{i}", self.pick(TEXTS)]]
        yield ["type", slot, "\x02:" + mode + "\r"]; yield ["sleep", 0.05]
        keys = ["j", "j", "j", "k", "\033[C", "\033[C", "\033[D", "l", "h", "t", "T", "\x14", "g", "G", "\033[5~", "\033[6~", "\r", "\r", "y", "n", "s", "S", "w", "W", "u", "U", "d", "D", "e", "a", "i", "v", "H", "<", ">", "m", "M", "x", "X", "O", "r", "\033+", "\033-", "P", "p", "0", "5", "\t", "\x7f",
                "\x13stat\r", "/a\r", "fname\r", "c", ":kill-pane\r", "\x15on\r", "\x15fg=red\r", "\x15#{pane_id}\r", "\x15\r", "\x03", "\033", "q", "\x15new key\r", "\x16\x02", "\x0b", "\x19", "\033[A", "\033[B", "h\x1b", "V", "v", "$", "^", "\x01", "\x05", " ", "\x00", "N", "?", "F1"]
        for _ in range(r.randrange(2, 12)):
            yield ["type", slot, "".join(self.pick(keys) for _ in range(r.choice([1, 3, 10, 25])))]
            if r.random() < 0.25: yield self.pick([["size", slot, 60, 15], ["size", slot, 5, 3], ["wait", ["kill-pane"]], ["wait", ["kill-window"]], ["wait", ["respawn-pane", "-k", "cat"]], ["wait", ["break-pane"]], ["wait", ["delete-buffer"]], ["wait", ["kill-session"]], ["wait", ["resize-pane", "-Z"]],
                                                  ["wait", ["new-window"]], ["close", slot], ["wait", ["detach-client"]], ["wait", ["set-option", "-g", "@new", "x"]], ["wait", ["set-option", "-gu", "@new"]], ["wait", ["send-keys", "-X", self.pick(COPY)]], ["sleep", 0.2]])

    def controls(self):
        """Lines that only control clients use a lot."""
        return self.pick(["refresh-client -B 'a:%*:#{pane_width}'", "refresh-client -B 'b:@*:#{window_layout}'", "refresh-client -B 'c::#{session_name}'", "refresh-client -B 'd:%1:#{pane_title}'", "refresh-client -B 'e:@1:#{window_name}'", "refresh-client -B a", "refresh-client -B b",
                          "refresh-client -f pause-after=1", "refresh-client -f new-layouts,wait-exit", "refresh-client -f '!pause-after,!new-layouts'", "refresh-client -A '%0:pause'", "refresh-client -A '%0:continue'", "refresh-client -A '%1:off'", "refresh-client -A '%1:on'", "refresh-client -C 100x30",
                          "refresh-client -C '@0:20x5'", "refresh-client -C '@0:'", "refresh-client -f no-output", "detach-client", "", "list-windows -a", "display-message -p '#{window_layout}'", "set-hook -B 'm:%*:#{pane_width}' 'kill-pane'", "set-hook -g -B 'n:@*:#{window_panes}' 'display-message changed'", "set-hook -u -B m"])

    def steps(self, count):
        r = self.r; yield ["source", "\n".join(["set -g exit-empty off", "set -g default-shell /bin/sh", "set -g lock-command true", "set -g @loop '#{E:@loop}'", "set -g mouse on", "set -g history-file $D/history", "set -g get-clipboard both"])]
        yield ["wait", ["new-session", "-d", "-s", "s0", "-x", "80", "-y", "24", "cat"]]
        yield ["open", 0, 80, 24, ["attach-session", "-t", "s0"]]; yield ["control", 0, ["attach-session", "-t", "s0"]]
        for i in range(count):
            kind = r.random(); slot = r.randrange(4)
            if i % 60 == 59: yield ["check"]; yield ["wait", ["new-session", "-d", "-s", f"s{r.randrange(5)}", "-x", self.pick(SIZES), "-y", self.pick(SIZES), self.pick(SHELL)]]
            if r.random() < 0.06: yield from self.session(slot)
            if r.random() < 0.05: yield ["line", r.randrange(2), self.controls()]
            if kind < 0.34: yield ["line", r.randrange(2), self.line()]
            elif kind < 0.40: yield ["wait", self.command()]
            elif kind < 0.52: yield ["start", self.command()]
            elif kind < 0.55: yield ["source", self.config()]
            elif kind < 0.60: yield ["open", slot, *r.choice([(80, 24), (80, 24), (1, 1), (2, 2), (200, 60), (500, 150), (3, 50), (100, 2)]), self.pick([["attach-session"], ["attach-session", "-t", self.pick(SESSIONS)], ["new-session", "-A", "-s", "s1", "cat"], ["attach-session", "-d"], ["attach-session", "-r"], ["new-session", "-t", "s0"]])]
            elif kind < 0.62: yield ["control", slot % 2, self.pick([["attach-session"], ["new-session", "-A", "-s", "s2", "cat"], ["attach-session", "-f", "pause-after=1,new-layouts"], ["attach-session", "-r"]])]
            elif kind < 0.85: yield ["type", slot, self.typed()[:1500]]  # a list draws all again for each key
            elif kind < 0.90: yield ["size", slot, *r.choice([(80, 24), (1, 1), (2, 1), (1, 40), (132, 43), (400, 120), (1000, 300), (79, 23), (10, 5), (0, 0)])]
            elif kind < 0.93: yield ["read", slot, r.random() < 0.6]
            elif kind < 0.955: yield ["signal", slot, self.pick(["STOP", "CONT", "CONT", "KILL", "TERM", "HUP", "WINCH", "INT"])]
            elif kind < 0.97: yield ["close", slot]
            elif kind < 0.975: yield ["raw", garbage(r, 200).decode("latin1")]
            elif kind < 0.98: yield ["killed"]
            else: yield ["sleep", self.pick([0.02, 0.1, 0.4])]
