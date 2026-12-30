#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make the expected results for tests/unit/vt_cases_test.c from a real tmux 3.8a.

Every case gets a session of its own. A program in it writes the bytes to the raw terminal
and keeps what tmux answers. Then tmux reports the state, and the whole grid as
"capture-pane -R" shows it. Run this only where starting tmux servers is fine, such as in a VM.

  vt_reference.py TMUX CASES >EXPECTED
"""
import argparse, os, re, socket, subprocess, sys, tempfile, time

STATE = ('state #{cursor_x},#{cursor_y} region=#{scroll_region_upper}-#{scroll_region_lower} '
         'alternate=#{alternate_on} insert=#{insert_flag} keypad=#{keypad_flag} modes=#{pane_private_modes} '
         'cursor=#{cursor_shape},#{cursor_colour} tabs=#{pane_tabs} '
         'progress=#{pane_pb_state},#{pane_pb_progress} path=#{pane_path} title=#{pane_title}')


def unescape(text):
    names = {'e': b'\x1b', 'n': b'\n', 'r': b'\r', '\\': b'\\', 't': b'\t'}
    parts = re.split(r'\\(x[0-9a-f]{2}|.)', text)
    return b''.join(p.encode() if i % 2 == 0 else bytes([int(p[1:], 16)]) if p[0] == 'x' and len(p) == 3
                    else names[p] for i, p in enumerate(parts))


def escape(data):
    names = {27: '\\e', 10: '\\n', 13: '\\r', 92: '\\\\'}
    return ''.join(names.get(c) or (chr(c) if 32 <= c < 127 else '\\x%02x' % c) for c in data)


def read_cases(path):
    cases = []
    for line in open(path, encoding='ascii'):
        word, _, rest = line.rstrip('\n').partition(' ')
        if word == 'case':
            name, cols, rows, history = rest.split(' ')
            cases.append({'name': name, 'cols': cols, 'rows': rows, 'history': history, 'steps': []})
        elif word in ('feed', 'size'):
            cases[-1]['steps'].append((word, rest))
    return cases


def shorten(dump):
    """Leave out blank cells, and put runs of plain ones in one line. The rest is as it was."""
    plain = re.compile(r'\t\tC (\d+),(\d+) data=\(1,1,(.)\) flags=(NONE|CLEARED)\[\w+\] attr=NONE\[0\] '
                       r'fg=default\[8\] bg=default\[8\] us=default\[8\] link=NONE linkid=NONE$')
    lines, follows = [], None
    for line in dump.split('\n'):
        cell = plain.match(line)
        if not cell:
            lines += [line] if line else []
        elif cell[3] != ' ':
            if (cell[1], int(cell[2])) != follows:
                lines.append(f'\t\t{cell[1]},{cell[2]} ')
            lines[-1] += cell[3]
            follows = cell[1], int(cell[2]) + 1
    return lines


class Reference:
    def __init__(self, tmux, folder):
        self.base, self.folder = [tmux, '-S', folder + '/socket', '-f/dev/null'], folder
        self.environment = {'PATH': '/usr/bin:/bin', 'LC_CTYPE': 'C.UTF-8', 'TERM': 'screen', 'SHELL': '/bin/sh'}

    def run(self, *args):
        done = subprocess.run(self.base + list(args), env=self.environment, capture_output=True, check=True)
        return done.stdout.decode('utf-8', 'backslashreplace')

    def results(self, cases):
        self.run('new-session', '-d', '-s', 'first', 'sleep 1000')
        for option in ('window-size manual', 'status off', 'escape-time 0'):
            self.run('set-option', '-g', *option.split())
        for n, case in enumerate(cases):
            self.run('set-option', '-g', 'history-limit', case['history'])
            self.run('new-session', '-d', '-x', case['cols'], '-y', case['rows'], '-s', f'c{n}',
                     f'stty raw -echo; : >{self.folder}/{n}.ready; exec cat >{self.folder}/{n}.reply')
            # A later change of the global value would reach this session as well.
            self.run('set-option', '-t', f'c{n}:', 'history-limit', case['history'])
        end = time.time() + 30
        while not all(os.path.exists(f'{self.folder}/{n}.ready') for n in range(len(cases))):
            if time.time() > end:
                sys.exit('vt_reference: a pane did not start')
            time.sleep(0.05)
        terminals = dict(line.split() for line in
                         self.run('list-panes', '-a', '-F', '#{session_name} #{pane_tty}').splitlines())
        for i in range(max(len(case['steps']) for case in cases)):
            for n, case in enumerate(cases):
                if i >= len(case['steps']):
                    continue
                kind, value = case['steps'][i]
                if kind == 'size':
                    cols, rows = value.split()
                    self.run('resize-window', '-t', f'c{n}:', '-x', cols, '-y', rows)
                else:
                    with open(terminals[f'c{n}'], 'wb', buffering=0) as terminal:
                        terminal.write(unescape(value))
            time.sleep(0.5)  # tmux still has to read the last bytes
        host = socket.gethostname()
        for n, case in enumerate(cases):
            yield 'case ' + case['name']
            state = self.run('display-message', '-p', '-t', f'c{n}:', STATE)
            yield re.sub(' title=' + re.escape(host) + '$', ' title=', state.rstrip('\n'))
            reply = open(f'{self.folder}/{n}.reply', 'rb').read()
            if reply:
                yield 'reply ' + escape(reply)
            yield from shorten(self.run('capture-pane', '-pR', '-t', f'c{n}:'))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('tmux')
    parser.add_argument('cases')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        reference = Reference(args.tmux, folder)
        try:
            print('\n'.join(reference.results(read_cases(args.cases))))
        finally:
            subprocess.run(reference.base + ['kill-server'], stderr=subprocess.DEVNULL)


if __name__ == '__main__':
    main()
