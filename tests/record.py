#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fill in the expected results in tests/data/*.txt from the real tmux 3.8a.

A data file has one case on each line: the input, a tab, and what tmux printed. Both use \\n, \\t,
\\\\ and \\xNN, and \\z is nothing. To add cases, append lines with only the input, run this and review the difference.
Lines that start with "# " are comments, "#!" says which guest function below handles the file,
and names files with commands to run first.

tmux starts only in a virtual machine. The runner is a command that takes --script FILE and
--extra NAME=PATH, starts the script in a guest and prints "VM evidence: DIR", where DIR/results is
what the guest left in /out.

To see how kmux itself does, copy tests/data, run this on the copy with --all and kmux as the --reference, and
compare the two directories.
"""
import argparse, pathlib, re, shlex, subprocess, sys, tempfile

GUEST = r'''
set -eu
[ "$(cat /sys/class/dmi/id/product_name)" = BashOS-Disposable ] || { echo "guest only" >&2; exit 78; }
in=/job/extra libs=/tmp/deps; mkdir -p $libs /tmp/w /out/r
for f in $in/debs/*.deb; do dpkg-deb -x "$f" $libs; done
install -m 755 $in/reference /tmp/w/tmux
export LD_LIBRARY_PATH=$libs/usr/lib/x86_64-linux-gnu TMUX_TMPDIR=/tmp/w
cd /tmp/w
clean() { env -i LD_LIBRARY_PATH=$LD_LIBRARY_PATH TMUX_TMPDIR=/tmp/w PATH=/usr/bin:/bin LC_ALL=C.UTF-8 TZ=UTC \
    TERM=screen SHELL=/bin/sh HOME=/home/test FOO=bar EMPTY= SPACE='a b' "$@"; }

# source-file -v prints every group of commands and every error as FILE:LINE: TEXT.
do_parse() {
    mkdir -p "p$1"; cp "$2" "p$1/c"
    (cd "p$1"; clean timeout 10 ../tmux -Lp$1 -f/dev/null start \; source -v c 2>&1 </dev/null) | sed "s|^$PWD/p$1/c:|c:|" | grep -a '^c:' || :
}
# One server for all formats. The input is expanded by list-windows for one window, without strftime first.
prepare_format() {
    clean ./tmux -Lf -f/dev/null new -d -s main -n win -x 80 -y 24 'sleep 1000'
    clean ./tmux -Lf source $in/setup
}
do_format() { clean timeout 10 ./tmux -Lf lsw -t main -f '#{==:#{window_index},0}' -F "$(cat "$2"; echo x)" 2>&1 | sed -z 's/x\n$//'; }
prepare_time() { prepare_format; }
do_time() { clean timeout 10 ./tmux -Lf display -t main -p "$(cat "$2"; echo x)" 2>&1 | sed -z 's/x\n$//'; }
# What display-message -v says about a format.
prepare_log() { prepare_format; }
do_log() { clean timeout 10 ./tmux -Lf display -t main -pv "$(cat "$2")" 2>&1; }
# A status line 40 columns wide, as a terminal shows it: another tmux, which prints it with its styles. The
# second status line says when it is there. Then what the mouse finds in each column.
prepare_draw() {
    prepare_format
    clean ./tmux -Lf set -g status 2 \; set -g status-interval 0 \; set -g default-terminal tmux-256color \; unbind -a
    for i in Status StatusLeft StatusRight StatusDefault $(seq -f Control%g 0 9); do
        clean ./tmux -Lf bind -n WheelUp$i set -gaF @hits '#{mouse_status_range},'
    done
    clean ./tmux -Lo -f/dev/null new -d -x 40 -y 5 "TERM=tmux-256color TMUX= exec ./tmux -Lf attach -t main" \; set -g status off
    wheel=$(for i in $(seq 40); do printf '\033[<64;%d;4M' $i; done)
}
do_draw() {
    clean ./tmux -Lf set -g @hits '' \; set -g 'status-format[0]' "$(cat "$2")" \; set -g 'status-format[1]' "ready $1"
    for i in $(seq 100); do
        case "$(clean ./tmux -Lo capture-pane -p -S 4 -E 4)" in "ready $1"*) break;; esac; sleep 0.02
    done
    clean ./tmux -Lo capture-pane -e -p -S 3 -E 3
    clean ./tmux -Lo send-keys -l "$wheel"
    for i in $(seq 100); do
        hits=$(clean ./tmux -Lf show -gv @hits)
        [ "$(printf %s "$hits" | tr -dc , | wc -c)" = 40 ] && break; sleep 0.02
    done
    printf %s "$hits"
}
# Commands on lines, in a server of their own; all they print, then all errors.
do_commands() {
    mkdir -p "c$1"; cp "$2" "c$1/c"
    (cd "c$1"; clean timeout 10 ../tmux -Lc$1 -f/dev/null new -d -s main -n win 'sleep 1000'
     clean timeout 10 ../tmux -Lc$1 source c 2>e; cat e; clean ../tmux -Lc$1 kill-server) || :
}
mode=$(cat $in/mode)
type prepare_$mode >/dev/null 2>&1 && prepare_$mode
for f in $in/cases/*; do
    n=$(basename "$f"); do_$mode "$n" "$f" </dev/null >"/out/r/$n" || :
done
ls /out/r | wc -l
'''

def unescape(text):
    table = {'n': b'\n', 't': b'\t', '\\': b'\\'}
    def one(match):
        code = match.group(1)
        return (bytes([int(code[1:], 16)]) if code[0] == 'x' else table[code]).decode('latin-1')
    raw = text.encode().decode('latin-1')
    return re.sub(r'\\(x[0-9a-fA-F]{2}|.)', one, raw).encode('latin-1')

def escape(data):
    if not data:
        return '\\z' # so that no line ends with a tab
    try:
        text = data.decode()
    except UnicodeDecodeError:
        return ''.join(chr(c) if 32 <= c < 127 and c != 92 else '\\x%02x' % c for c in data)
    text = text.replace('\\', '\\\\').replace('\n', '\\n').replace('\t', '\\t')
    return re.sub('[\x00-\x1f\x7f-\x9f]', lambda m: ''.join('\\x%02x' % b for b in m.group().encode()), text)

def record(path, args):
    lines = path.read_text().splitlines()
    mode, *setups = next(line[2:].split() for line in lines if line.startswith('#!'))
    wanted = [i for i, line in enumerate(lines)
              if line and not line.startswith(('# ', '#!')) and (args.all or '\t' not in line)]
    if not wanted:
        return
    with tempfile.TemporaryDirectory(prefix='kmux-record.') as name:
        work = pathlib.Path(name)
        (work / 'cases').mkdir()
        for i in wanted:
            (work / 'cases' / f'{i:05}').write_bytes(unescape(lines[i].split('\t')[0]))
        (work / 'mode').write_text(mode + '\n')
        (work / 'setup').write_text(''.join((path.parent / name).read_text() for name in setups))
        (work / 'guest.sh').write_text(GUEST)
        command = shlex.split(args.runner) + ['--script', str(work / 'guest.sh'),
            '--extra', f'cases={work}/cases', '--extra', f'mode={work}/mode', '--extra', f'setup={work}/setup',
            '--extra', f'debs={args.debs}', '--extra', f'reference={args.reference}']
        result = subprocess.run(command, stdout=subprocess.PIPE, text=True)
        evidence = re.search('^VM evidence: (.*)$', result.stdout, re.M)
        if result.returncode or not evidence:
            sys.exit(f'{path}: the guest failed\n{result.stdout}')
        for i in wanted:
            output = pathlib.Path(evidence.group(1), 'results', 'r', f'{i:05}').read_bytes()
            lines[i] = lines[i].split('\t')[0] + '\t' + re.sub(' $', r'\\x20', escape(output))
    path.write_text('\n'.join(lines) + '\n')
    print(f'{path}: {len(wanted)} cases')

parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
parser.add_argument('files', nargs='+', type=pathlib.Path)
parser.add_argument('--runner', required=True, help='command that starts a guest')
parser.add_argument('--reference', required=True, help='the tmux 3.8a program')
parser.add_argument('--debs', required=True, help='directory with the libevent packages')
parser.add_argument('--all', action='store_true', help='record cases again that have a result')
options = parser.parse_args()
for file in options.files:
    record(file, options)
