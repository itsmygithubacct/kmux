#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make the expected results for tests/unit/copy_test.c from a real tmux 3.8a.

Every case gets a server of its own with one pane that shows the text. Then its commands run in copy mode, and after
each one tmux reports the state, and after a copy the newest buffer. Run this only where starting tmux servers is fine,
such as in a VM.

  copy_reference.py TMUX CASES >EXPECTED
"""
import argparse, os, re, subprocess, sys, tempfile, time

STATE = ('#{scroll_position}/#{copy_position_limit} #{copy_cursor_x},#{copy_cursor_y} selection=#{selection_present},#{selection_active},'
         '#{rectangle_toggle},#{selection_mode} #{selection_start_x},#{selection_start_y}-#{selection_end_x},#{selection_end_y} '
         'search=#{search_present},#{search_count} [#{search_match}]')


def unescape(text):
    names = {'e': b'\x1b', 'n': b'\n', '\\': b'\\', 't': b'\t', 's': b' '}
    parts = re.split(r'\\(x[0-9a-f]{2}|.)', text)
    return b''.join(p.encode() if i % 2 == 0 else bytes([int(p[1:], 16)]) if p[0] == 'x' and len(p) == 3
                    else names[p] for i, p in enumerate(parts))


def escape(data):
    names = {27: '\\e', 9: '\\t', 10: '\\n', 92: '\\\\'}
    return ''.join(names.get(c) or (chr(c) if 32 <= c < 127 else '\\x%02x' % c) for c in data)


def read_cases(path):
    cases = []
    for line in open(path, encoding='ascii'):
        word, _, rest = line.rstrip('\n').partition(' ')
        if word == 'case':
            name, keys, cols, rows = rest.split(' ')
            cases.append({'name': name, 'keys': keys, 'cols': cols, 'rows': rows, 'text': '', 'steps': []})
        elif word == 'text':
            cases[-1]['text'] = rest
        elif word in ('do', 'size'):
            cases[-1]['steps'].append((word, rest))
    return cases


def results(tmux, case, folder):
    environment = {'PATH': '/usr/bin:/bin', 'LC_CTYPE': 'C.UTF-8', 'TERM': 'screen', 'SHELL': '/bin/sh'}

    def run(*args, check=True):
        return subprocess.run([tmux, '-S', folder + '/socket', '-f/dev/null', *args], env=environment, capture_output=True, check=check)

    with open(folder + '/text', 'wb') as f:
        f.write(unescape(case['text']))
    try:
        run('new-session', '-d', '-x', case['cols'], '-y', case['rows'], f'cat {folder}/text; : >{folder}/ready; exec cat')
        end = time.time() + 20
        while not os.path.exists(folder + '/ready'):
            if time.time() > end:
                sys.exit('copy_reference: a pane did not start')
            time.sleep(0.02)
        time.sleep(0.4)  # tmux still has to read the last bytes
        run('set-option', '-g', 'window-size', 'manual')
        run('set-option', '-g', 'mode-keys', case['keys'])
        run('copy-mode')
        yield 'case ' + case['name']
        for kind, value in case['steps']:
            if kind == 'size':
                cols, rows = value.split()
                run('resize-window', '-x', cols, '-y', rows)
            else:
                run('send-keys', '-X', *(unescape(w).decode() for w in value.split(' ')))
            yield escape(run('display-message', '-p', STATE).stdout.rstrip(b'\n'))
            if re.match(r'(-N \d+ )?(copy|append)-', value):
                buffer = run('show-buffer', check=False)  # fails if there is none
                yield 'no buffer' if buffer.returncode else 'buffer ' + escape(buffer.stdout)
    finally:
        subprocess.run([tmux, '-S', folder + '/socket', 'kill-server'], stderr=subprocess.DEVNULL)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('tmux')
    parser.add_argument('cases')
    args = parser.parse_args()
    for case in read_cases(args.cases):
        with tempfile.TemporaryDirectory() as folder:
            print('\n'.join(results(args.tmux, case, folder)))


if __name__ == '__main__':
    main()
