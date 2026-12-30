#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Layouts as tmux makes them, for tests/unit/layout_test.c.

  layout_cases.py generate --seed 1 --cases 40 --ops 15 >ops   random commands
  layout_cases.py guest ops >script.sh    script that runs them with the reference tmux
  layout_cases.py table output >table     its output as test data

Run the script in a virtual machine only. It wants the reference binary in $T. Lines in ops:
  new COLS ROWS             start a window; the rest work on it. Panes are given by index
  split I h|v SIZE FLAGS    b before, f full size, d stay in the old pane; SIZE - for half
  float I COLS ROWS X Y FLAGS   new-pane; A stay over zoom, - for values not given
  break I COLS ROWS X Y FLAGS   break-pane -W
  tile I FLAGS              join I J h|v SIZE FLAGS    swap I J FLAGS      rotate U|D
  kill I   select I   zoom I   spread I   layout NAME   next   prev   apply TEXT
  resize COLS ROWS          size I L|R|U|D N           sizex I N   sizey I N
  put I PLACE   depth I N   move I X Y   nudge I U|D|L|R N
  option NAME VALUE         for the window
  print                     the old format, as a control client gets it
  bring I h|v SIZE FLAGS    join pane 0 of a new window with two panes
  trade I FLAGS             swap with that pane
"""
import argparse, json, random, re, shlex, sys

LAYOUTS = ["even-horizontal", "even-vertical", "main-horizontal", "main-horizontal-mirrored",
           "main-vertical", "main-vertical-mirrored", "tiled"]
PLACES = ["top-left", "top-centre", "top-right", "centre-left", "centre", "center-right", "bottom-left",
          "bottom-center", "bottom-right", "top-left-centre", "top-right-center", "bottom-left-centre",
          "bottom-right-centre", "front", "back", "forward", "backward", "forward-loop", "backward-loop",
          "nowhere"]


def checksum(text):
    n = 0
    for c in text:
        n = ((n >> 1) + ((n & 1) << 15) + ord(c)) & 0xffff
    return "%04x" % n


class Random(random.Random):
    def cells(self, count, cols, rows, x, y, depth=0):
        """A random tree with that many panes that fits, or as many as fit."""
        kinds = [k for k, n in (("h", cols), ("v", rows)) if n >= 3]
        if count < 2 or not kinds or depth > 6:
            return {"t": "p", "w": cols, "h": rows, "x": x, "y": y}
        kind = self.choice(kinds)
        length = cols if kind == "h" else rows
        children = self.randint(2, min(4, count, (length + 1) // 2))
        room, sizes = length - (children - 1), []
        for i in range(children - 1):
            sizes.append(self.randint(1, room - (children - 1 - i)))
            room -= sizes[-1]
        sizes.append(room)
        share = [count // children + (i < count % children) for i in range(children)]
        out, at = [], 0
        for size, panes in zip(sizes, share):
            out.append(self.cells(panes, size, rows, x + at, y, depth + 1) if kind == "h" else
                       self.cells(panes, cols, size, x, y + at, depth + 1))
            at += size + 1
        return {"t": kind, "w": cols, "h": rows, "x": x, "y": y, "c": out}

    def leaves(self, cell):
        return [cell] if cell["t"] == "p" else [p for c in cell["c"] for p in self.leaves(c)]

    def old(self, cell):
        text = "%dx%d,%d,%d" % (cell["w"], cell["h"], cell["x"], cell["y"])
        if cell["t"] == "p":
            return text + self.choice(["", ",%d" % self.randint(0, 999)])
        marks = "{}" if cell["t"] == "h" else "[]"
        return text + marks[0] + ",".join(self.old(c) for c in cell["c"]) + marks[1]

    def layout(self, count):
        cols, rows = self.randint(1, 120), self.randint(1, 50)
        top = self.cells(max(1, count + self.choice([-1, 0, 0, 0, 0, 1, 2, 5])), cols, rows, 0, 0)
        panes = self.leaves(top)
        wrong = self.random()
        if wrong < .1:
            cell = self.choice(panes)
            cell[self.choice("wh")] += self.choice([1, -1, 10000])
        elif wrong < .2 and top["t"] != "p":
            top["w"] += self.randint(0, 2)
            top["h"] += self.randint(0, 2)
        if self.random() < .4:
            text = self.old(top)
            return checksum(text) + "," + text
        order = list(range(len(panes)))
        if self.random() < .5:
            self.shuffle(order)
        spread = self.choice([1, 1, 3])
        for cell, index in zip(panes, order):
            cell["i"] = index * spread
        if self.random() < .4 and len(panes) > 1:
            floating = self.sample(panes, self.randint(1, len(panes) - self.choice([0, 1, 1])))
            depths = self.sample(range(9 + len(floating)), len(floating))
            for cell, depth in zip(floating, depths):
                cell["z"] = depth
            if wrong > .5:
                # Give the space of the floating ones back, as well as this simple way can.
                top = self.close(top)
                panes = self.leaves(top)
        if self.random() < .7:
            self.choice(panes)["a"] = self.random() < .9
        for i, cell in enumerate(self.sample(panes, self.randint(0, len(panes)))):
            cell["l"] = i
        if self.random() < .06:
            cell, other = self.choice(panes), self.choice(panes)
            for key in "izla":
                if key in other:
                    cell[key] = other[key]
        return json.dumps({"V": 2, "L": top}, separators=(",", ":"))

    def damage(self, text):
        for _ in range(self.randint(1, 2)):
            at, change = self.randrange(len(text)), self.random()
            some = self.choice(list('{}[]:,"0-9tphvwxciazV\\ ') + ["true", "1.5", '""', '"a":[]', "99999999999999999999"])
            text = text[:at] + (some if change < .7 else "") + text[at + (change > .3):]
            if self.random() < .1:
                text = text[:at]
        return text or "x"

    def close(self, cell):
        if cell["t"] == "p":
            return cell
        cell["c"] = [self.close(c) for c in cell["c"]]
        solid = [c for c in cell["c"] if any("z" not in p for p in self.leaves(c))]
        gone = [c for c in cell["c"] if c not in solid]
        if solid and gone:
            key = "w" if cell["t"] == "h" else "h"
            self.grow(solid[-1], key, sum(c[key] + 1 for c in gone))
        return cell

    def grow(self, cell, key, n):
        cell[key] += n
        if cell["t"] != "p":
            along = "w" if cell["t"] == "h" else "h"
            solid = [c for c in cell["c"] if any("z" not in p for p in self.leaves(c))]
            for c in solid[-1:] if along == key else solid:
                self.grow(c, key, n)

    def operation(self, panes):
        i = lambda: str(self.randrange(max(1, panes[0])))
        flags = lambda letters, chance=.4: "".join(c for c in letters if self.random() < chance) or "-"
        some = lambda low, high, chance=.7: str(self.randint(low, high)) if self.random() < chance else "-"
        size = lambda: self.choice(["-", "-", str(self.randint(0, 40)), str(self.randint(0, 6))])
        kind = self.choices(
            ["split", "float", "break", "tile", "join", "kill", "select", "zoom", "swap", "rotate", "resize",
             "size", "sizex", "sizey", "spread", "layout", "next", "prev", "apply", "put", "depth", "move",
             "nudge", "option", "print", "bring", "trade"],
            [26, 7, 5, 4, 6, 6, 7, 6, 4, 2, 9, 12, 5, 5, 4, 8, 1, 1, 7, 5, 2, 2, 2, 5, 3, 2, 2])[0]
        axis = lambda: self.choice("hv")
        if kind == "split":
            panes[0] += 1
            return "split %s %s %s %s" % (i(), axis(), size(), flags("bfd", .3))
        if kind == "float":
            panes[0] += 1
            return "float %s %s %s %s %s %s" % (i(), some(0, 60), some(0, 30), some(-5, 90), some(-5, 40), flags("Abd"))
        if kind == "break":
            return "break %s %s %s %s %s %s" % (i(), some(0, 60), some(0, 30), some(-5, 90), some(-5, 40), flags("d"))
        if kind == "tile":
            return "tile %s %s" % (i(), flags("d"))
        if kind == "join":
            return "join %s %s %s %s %s" % (i(), i(), axis(), size(), flags("bfd", .3))
        if kind == "kill":
            if panes[0] < 2:
                return "spread 0"
            panes[0] -= 1
            return "kill " + i()
        if kind in ("select", "zoom", "spread"):
            return "%s %s" % (kind, i())
        if kind == "swap":
            return "swap %s %s %s" % (i(), i(), flags("d"))
        if kind == "rotate":
            return "rotate " + self.choice("UD")
        if kind == "resize":
            small = self.random() < .3
            return "resize %d %d" % (self.randint(1, 20 if small else 200), self.randint(1, 10 if small else 60))
        if kind == "size":
            return "size %s %s %d" % (i(), self.choice("LRUD"), self.choice([1, 2, 3, 5, 10, 40, 300, -2]))
        if kind in ("sizex", "sizey"):
            return "%s %s %d" % (kind, i(), self.randint(0, 80 if kind == "sizex" else 40))
        if kind == "layout":
            return "layout " + self.choice(LAYOUTS)
        if kind == "apply":
            text = self.layout(panes[0])
            return "apply " + (self.damage(text) if self.random() < .15 else text)
        if kind == "put":
            return "put %s %s" % (i(), self.choice(PLACES))
        if kind == "depth":
            return "depth %s %d" % (i(), self.randint(0, 4))
        if kind == "move":
            return "move %s %d %d" % (i(), self.randint(-20, 100), self.randint(-20, 60))
        if kind == "nudge":
            return "nudge %s %s %d" % (i(), self.choice("UDLR"), self.randint(-3, 30))
        if kind == "bring":
            panes[0] += 1
            return "bring %s %s %s %s" % (i(), axis(), size(), flags("bfd", .3))
        if kind == "trade":
            return "trade %s %s" % (i(), flags("d"))
        if kind == "option":
            percent = lambda n: self.choice(["%d" % self.randint(0, n), "%d%%" % self.randint(0, 110)])
            name, value = self.choice([
                ("main-pane-width", percent(120)), ("main-pane-height", percent(50)),
                ("other-pane-width", percent(120)), ("other-pane-height", percent(50)),
                ("tiled-layout-max-columns", str(self.randint(0, 4))),
                ("pane-border-status", self.choice(["top", "bottom", "off", "top"])),
                ("pane-scrollbars", self.choice(["on", "off", "modal"])),
                ("pane-scrollbars-position", self.choice(["left", "right"])),
                ("pane-scrollbars-style", "width=%d,pad=%d" % (self.randint(1, 4), self.randint(0, 2))),
                ("pane-border-lines", self.choice(["none", "single"]))])
            return "option %s %s" % (name, value)
        return kind


def generate(args):
    rng = Random(args.seed)
    for _ in range(args.cases):
        panes = [1]
        small = rng.random() < .15
        print("new %d %d" % ((rng.randint(1, 20), rng.randint(1, 10)) if small else
                             (rng.randint(20, 200), rng.randint(8, 60))))
        for i in range(args.ops):
            if i < 3 and rng.random() < .8:
                panes[0] += 1
                print("split %d %s - %s" % (rng.randrange(i + 1), rng.choice("hv"), rng.choice("-d")))
            elif rng.random() < args.text:
                text = rng.layout(panes[0])
                print("apply " + (rng.damage(text) if rng.random() < .6 else text))
            else:
                print(rng.operation(panes))


GUEST = r"""
T="${T:?} -Lref -f/dev/null"
F='#{window_layout} #{?window_zoomed_flag,#{window_visible_layout},-} #{window_width}x#{window_height} #{P:#{pane_index}:#{pane_left}.#{pane_top}.#{pane_width}.#{pane_height} }'
show() { $T display -p -t "$W" "$F" || echo gone; }
start() { $T new -d 'exec sleep 100000'; }
new() { $T has 2>/dev/null || start; echo "> new $1 $2"; $T set -g default-size "$1x$2"; W=$($T neww -dE -P -F '#{window_id}'); show; }
O=
r() {
    echo "> $1"; shift; if e=$($T "$@" 2>&1); then e="ok $e"; else e="fail $e"; fi
    if [ "$O" ]; then e="$e$($T display -p -t "$O" '#{window_layout}' 2>/dev/null)"; $T killw -t "$O" 2>/dev/null; O=; fi
    echo "$e"; show
}
other() { O=$($T neww -dE -P -F '#{window_id}'); $T splitw -dh -t "$O.0" '' 2>/dev/null; }
old() {
    echo "> print"
    echo "ok" $($T -C display -p -t "$W" '#{window_layout} #{window_visible_layout}' </dev/null | grep '^[0-9a-f]\{4\},'); show
}
resize() { $T resizew -t "$W" -x "$1" -y "$2"; $T set -w -t "$W" window-size latest; }
rs() { echo "> resize $1 $2"; resize "$1" "$2" 2>&1 && echo ok || echo fail; show; }
$T kill-server 2>/dev/null; start || exit 1
"""


def command(op):
    word = op.split(" ")
    kind, a = word[0], word[1:]
    pane = lambda n: '"$W.%s"' % n
    flag = lambda letters: "".join(" -" + c for c in letters if c != "-")
    given = lambda *pairs: "".join(" -%s %s" % p for p in pairs if p[1] != "-")
    if kind == "split":
        return "split-window -t %s -%s%s%s ''" % (pane(a[0]), a[1], given(("l", a[2])), flag(a[3]))
    if kind in ("float", "break"):
        what = "new-pane -t %s" if kind == "float" else "break-pane -W -s %s"
        return what % pane(a[0]) + given(*zip("xyXY", a[1:5])) + flag(a[5]) + (" ''" if kind == "float" else "")
    if kind == "tile":
        return "join-pane -s %s -t %s%s" % (pane(a[0]), pane(a[0]), flag(a[1]))
    if kind == "join":
        return "join-pane -s %s -t %s -%s%s%s" % (pane(a[0]), pane(a[1]), a[2], given(("l", a[3])), flag(a[4]))
    if kind == "bring":
        return 'join-pane -s "$O.0" -t %s -%s%s%s' % (pane(a[0]), a[1], given(("l", a[2])), flag(a[3]))
    if kind == "trade":
        return 'swap-pane -s "$O.0" -t %s%s' % (pane(a[0]), flag(a[1]))
    if kind == "swap":
        return "swap-pane -s %s -t %s%s" % (pane(a[0]), pane(a[1]), flag(a[2]))
    if kind == "rotate":
        return 'rotate-window -t "$W" -' + a[0]
    if kind == "size":
        return "resize-pane -t %s -%s %s" % (pane(a[0]), a[1], a[2])
    if kind in ("sizex", "sizey"):
        return "resize-pane -t %s -%s %s" % (pane(a[0]), kind[-1], a[1])
    if kind in ("next", "prev"):
        return 'select-layout -t "$W" -' + kind[0]
    if kind in ("layout", "apply"):
        return 'select-layout -t "$W" ' + shlex.quote(op.split(" ", 1)[1])
    if kind == "put":
        return "move-pane -t %s -P %s" % (pane(a[0]), a[1])
    if kind == "depth":
        return "move-pane -t %s -z %s" % (pane(a[0]), a[1])
    if kind == "move":
        return "move-pane -t %s -X %s -Y %s" % (pane(a[0]), a[1], a[2])
    if kind == "nudge":
        return "move-pane -t %s -%s %s" % (pane(a[0]), a[1], a[2])
    if kind == "option":
        return 'set-option -w -t "$W" %s %s' % (a[0], shlex.quote(a[1]))
    return {"kill": "kill-pane -t ", "select": "select-pane -t ", "zoom": "resize-pane -Z -t ",
            "spread": "select-layout -E -t "}[kind] + pane(a[0])


def guest(args):
    print(GUEST)
    for op in args.file:
        op = op.rstrip("\n")
        if op.startswith("new ") or op.startswith("resize "):
            print({"new": "new ", "resize": "rs "}[op.split()[0]] + op.split(" ", 1)[1])
        elif op == "print":
            print("old")
        elif op and op[0] != "#":
            if op.split()[0] in ("bring", "trade"):
                print("other")
            print("r %s %s" % (shlex.quote(op), command(op)))
    print("echo end; $T kill-server")


def renumber_old(line, first):
    texts = line.split(" ")[1:]
    for i, text in enumerate(texts):
        mark, text = text[:4], text[5:]
        if checksum(text) != mark:
            sys.exit("the checksum in tmux is made in another way: " + line)
        text = re.sub(r"(\d+x\d+,-?\d+,-?\d+),(\d+)(?=[],}]|$)", lambda m: "%s,%d" % (m[1], int(m[2]) - first), text)
        texts[i] = checksum(text) + "," + text
    return " ".join(["ok"] + texts)


def table(args):
    """Numbers panes from 0 in each case. Some cases crash the reference: they end before that command."""
    cases, lost, wraps = [], 0, 0
    for line in args.file:
        line = line.rstrip("\n").rstrip(" ")
        if line == "end":
            break
        if line.startswith("> new"):
            cases.append([])
        cases[-1].append(line)
    for lines in cases:
        gone = next((i for i, line in enumerate(lines) if line == "gone" or
                     re.search("server exited unexpectedly|lost server|no server running", line)), None)
        if gone is not None:
            lost += 1
            while not lines[gone].startswith("> "):
                gone -= 1
            print("crash of the reference: " + lines[gone][:200], file=sys.stderr)
            lines = lines[:gone]
        # Sizes below zero wrap around in the reference. That is not copied.
        wrapped = next((i for i, line in enumerate(lines) if re.search(r'"[wh]":42949\d{5}', line)), None)
        if wrapped is not None:
            wraps += 1
            while not lines[wrapped].startswith("> "):
                wrapped -= 1
            lines = lines[:wrapped]
        closed = next((i for i, line in enumerate(lines) if line.endswith("- x")), None)
        if closed is not None:
            lines = lines[:closed - 2]
        if len(lines) < 2:
            continue
        first = int(re.search(r'"I":"%(\d+)"', lines[1])[1])
        for line in lines:
            if line.startswith("|"):
                print(line)
                continue
            if re.match(r"ok %\d+:\d", line):
                line = re.sub(r"%(\d+):", lambda m: "%%%d:" % (int(m[1]) - first), line)
            if line[0] != ">":
                line = re.sub(r'"I":"%(\d+)"', lambda m: '"I":"%%%d"' % (int(m[1]) - first), line)
            if re.match("ok [0-9a-f]{4},", line):
                line = renumber_old(line, first)
            if line.startswith('{"V"'):
                # The reference lists panes by age here.
                state, places = re.fullmatch(r"(.* \d+x\d+) (.*)", line).groups()
                places = sorted(places.split(" "), key=lambda place: int(place.split(":")[0]))
                line = " ".join([state] + places)
            print(line)
    print("%d cases, %d cut at a crash, %d at a wrapped size" % (len(cases), lost, wraps), file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    p = commands.add_parser("generate")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--cases", type=int, default=40)
    p.add_argument("--ops", type=int, default=15)
    p.add_argument("--text", type=float, default=0, help="share of more layout text, mostly damaged")
    p.set_defaults(run=generate)
    for name, run in (("guest", guest), ("table", table)):
        p = commands.add_parser(name)
        p.add_argument("file", type=argparse.FileType())
        p.set_defaults(run=run)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
