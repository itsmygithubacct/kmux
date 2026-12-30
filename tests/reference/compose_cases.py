#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Screens as tmux draws them, for tests/unit/compose_test.c. Used like layout_cases.py, which it extends:

  compose_cases.py generate --seed 1 --cases 40 >ops
  compose_cases.py guest ops >script.sh
  compose_cases.py table output >table

A client of 60x20 is attached in a pane of another server, and that pane is captured. More lines in ops:
  draw NAME VALUE    an option of the window that only changes how it looks
  mark I             the marked pane
  screen             fill the panes with text and capture what the client shows
"""
import argparse, re, shlex, sys
import layout_cases

COLOURS = ["red", "green", "yellow", "blue", "magenta", "cyan", "colour100", "colour202", "brightred", "#5f8700"]


class Random(layout_cases.Random):
    def drawing(self):
        colour = lambda: self.choice(COLOURS)
        name = self.choice(["pane-border-lines"] * 4 + ["pane-border-indicators"] * 3 + ["pane-border-status"] * 2 + [
            "pane-border-style", "pane-active-border-style", "window-style", "window-active-style", "pane-scrollbars",
            "pane-scrollbars", "pane-scrollbars-position", "pane-scrollbars-style", "status", "status-position", "fill-character"])
        value = {
            "pane-border-lines": lambda: self.choice(["single", "double", "heavy", "simple", "number", "spaces", "none"]),
            "pane-border-indicators": lambda: self.choice(["off", "colour", "arrows", "both", "both"]),
            "pane-border-status": lambda: self.choice(["off", "top", "bottom", "top", "bottom", "top-floating", "bottom-floating"]),
            "pane-border-style": lambda: "fg=%s" % colour() + self.choice(["", ",bg=%s" % colour(), ",bold"]),
            "pane-active-border-style": lambda: "fg=%s" % colour() + self.choice(["", ",bg=%s" % colour(), ",reverse"]),
            "window-style": lambda: self.choice(["default", "bg=%s" % colour(), "fg=%s,bg=%s,dim=%d" % (colour(), colour(), self.choice([20, 50, 100]))]),
            "window-active-style": lambda: self.choice(["default", "bg=%s" % colour(), "fg=%s" % colour()]),
            "pane-scrollbars": lambda: self.choice(["on", "on", "off"]),
            "pane-scrollbars-position": lambda: self.choice(["left", "right"]),
            "pane-scrollbars-style": lambda: "width=%d,pad=%d,bg=black,fg=white" % (self.randint(1, 3), self.randint(0, 2)),
            "status": lambda: self.choice(["on", "off"]),
            "status-position": lambda: self.choice(["top", "bottom"]),
            "fill-character": lambda: self.choice(["#[fg=yellow]%", "#{?is_inside,#[bg=blue] ,#[fg=yellow]#[acs]~}"]),
        }[name]()
        layout = name in ("pane-border-lines", "pane-border-status", "pane-scrollbars", "pane-scrollbars-position", "pane-scrollbars-style")
        return "%s %s %s" % ("option" if layout else "draw", name, value)

    def command(self, panes):
        op = self.operation(panes)
        # What clients see does not depend on these, or they need another window.
        while op.split()[0] in ("print", "bring", "trade", "apply") or (op.startswith("option") and ("lines" in op or "bars-style" in op)):
            op = self.operation(panes)
        if op.startswith("resize"):
            op = "resize %d %d" % (self.randint(30, 80), self.randint(10, 28))
        return op


def generate(args):
    rng = Random(args.seed)
    for _ in range(args.cases):
        panes = [1]
        print("new %d %d" % rng.choice([(60, 19), (60, 20), (60, 19), (40, 14), (75, 26), (30, 24), (80, 12)]))
        for _ in range(rng.randint(2, 6)):
            print(rng.drawing())
        for _ in range(rng.randint(0, 3)):
            panes[0] += 1
            print("split %d %s - %s" % (rng.randrange(panes[0] - 1), rng.choice("hv"), rng.choice("-d")))
        if rng.random() < .4:
            panes[0] += 1
            print("float 0 %d %d %d %d %s" % (rng.randint(3, 30), rng.randint(3, 12), rng.randint(-2, 55), rng.randint(-2, 18), rng.choice(["-", "d", "A"])))
        print("screen")
        for _ in range(args.ops):
            choice = rng.random()
            if choice < .4:
                print(rng.command(panes))
            elif choice < .45:
                print("mark %d" % rng.randrange(panes[0]))
            else:
                print(rng.drawing())
            if rng.random() < .6:
                print("screen")


# The text of each pane depends only on its number and size. compose_test.c writes the same.
GUEST = r"""
$T kill-server 2>/dev/null
start() {
    $T new -d 'exec sleep 100000'; $T set -g window-size manual; $T set -g scroll-on-clear off
    $T set -g status-left ''; $T set -g status-right ''; $T set -g 'status-format[0]' 'STATUS line'; $T set -g status-style bg=blue
    $T set -g pane-border-format 'P#{pane_index}-abc漢def'; $T set -g fill-character '#[fg=yellow]%'
    $T set -g pane-scrollbars-style 'width=1,pad=0,bg=black,fg=white'
    $T set -g pane-border-style fg=green; $T set -g pane-active-border-style fg=red
    $OUT kill-server 2>/dev/null
    $OUT new -d -x 60 -y 20 "$T -u attach"; $OUT set -g status off; $OUT resizew -x 60 -y 20
    sleep .3
}
resize() { $T resizew -t "$W" -x "$1" -y "$2"; }
new() {
    $T has 2>/dev/null || start
    echo "> new $1 $2"; $T set -g default-size "$1x$2"; $T set status on; $T set status-position bottom; $T selectp -M
    W=$($T neww -dE -P -F '#{window_id}'); $T selectw -t "$W"
    for o in main-pane-width=80 main-pane-height=24 other-pane-width=0 other-pane-height=0; do $T set -w -t "$W" ${o%=*} ${o#*=}; done
    show
}
cat >/tmp/fill.awk <<'END'
BEGIN {
    printf "\033[?25h\033[?7l\033[r\033[m\033[H\033[2J\033[%d;1H", h
    for (i = 0; i < id % 4; i++) printf "\n"
    r = int(h / 2)
    for (y = 0; y < h; y++) {
        printf "\033[%d;1H\033[m", y + 1
        if (y != r && y % 3 == 1) printf "\033[3%dm", id % 8
        if (y != r && y % 3 == 2) printf "\033[4%dm", (id + 1) % 8
        s = ""
        for (x = 0; x < w; x++) {
            p = (x + y) % 5
            if (y != r && p == 3 && x + 1 < w) { s = s "漢"; x++ }
            else s = s sprintf("%c", 97 + id % 26)
        }
        printf "%s", s
    }
    if (id % 3 == 0) printf "\033[m\033[?7h\033[%d;%dHz", r + 1, w
    else printf "\033[m\033[%d;%dH", r + 1, int(w / 2) + 1
}
END
screen() {
    $T list-panes -t "$W" -F '#{pane_id} #{pane_width} #{pane_height}' >/tmp/panes
    while read -r id w h; do awk -v id="$((${id#%} - FIRST))" -v w="$w" -v h="$h" -f /tmp/fill.awk | $T display -I -t "$id"; done </tmp/panes
    sleep .02; $T refresh-client -t "$($T list-clients -F '#{client_name}')"
    a=; for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
        sleep .04; b=$($OUT display -p '#{cursor_x} #{cursor_y} #{cursor_flag}'; $OUT capturep -peN)
        [ "$a" = "$b" ] && break; a=$b
    done
    echo "> screen"; echo "ok" $($T list-panes -t "$W" -F '#{pane_id}:#{history_size}'); show; echo "$b" | sed 's/.*/|&|/'
}
OUT="${T%% *} -Lout -f/dev/null"
export TERM=tmux-256color; unset TMUX
"""


def guest(args):
    head = layout_cases.GUEST
    print(head[:head.index("$T kill-server")] + GUEST)
    for op in args.file:
        op = op.rstrip("\n")
        kind, _, rest = op.partition(" ")
        if kind == "new":
            print("new %s; FIRST=$($T display -p -t \"$W\" '#{pane_id}'); FIRST=${FIRST#%%}" % rest)
        elif kind == "resize":
            print("rs " + rest)
        elif kind == "screen":
            print("screen")
        elif kind == "mark":
            print('r %s select-pane -m -t "$W.%s"' % (shlex.quote(op), rest))
        elif kind == "draw":
            name, value = rest.split(" ", 1)
            where = '-t "$W" -w' if not name.startswith("status") else ""
            print("r %s set-option %s %s %s" % (shlex.quote(op), where, name, shlex.quote(value)))
        elif kind:
            print("r %s %s" % (shlex.quote(op), layout_cases.command(op)))
    print("echo end; $T kill-server; $OUT kill-server")


def table(args):
    layout_cases.table(args)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    p = commands.add_parser("generate")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--cases", type=int, default=40)
    p.add_argument("--ops", type=int, default=8)
    p.set_defaults(run=generate)
    for name, run in (("guest", guest), ("table", table)):
        p = commands.add_parser(name)
        p.add_argument("file", type=argparse.FileType())
        p.set_defaults(run=run)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
