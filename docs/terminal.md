# The terminal of a pane

`src/vt.c` reads what a program writes and changes a `KmScreen`. It behaves as tmux 3.8a does,
odd cases included, because programs and tmux's own tests depend on them.

| File | What it does |
| --- | --- |
| `vt.c` | states, control characters, CSI, SGR, modes |
| `vt_strings.c` | OSC, DCS, APC and `ESC k` |
| `vt_reply.c` | answers, in the order of the questions |
| `screen_draw.c` | what each operation does to the grid |
| `screen.c` | size, alternate screen, tabs, titles, text for menus and status lines |
| `grid*.c` | lines, history, wrapping again at another width, text |

Everything that is not cells goes to the host through `KmVtHost` in `vt.h`.

## Tests

`vt_cases_test` runs `tests/data/vt_cases.txt` and compares state, answers and every cell with
`vt_cases.expected`, which a real tmux 3.8a made. Run one case with `vt_cases_test NAME`.
To add a case, write its input into `vt_cases.txt` and make the results again, on a machine where
starting tmux servers is fine, such as a VM:

    python3 tools/vt_reference.py /path/to/tmux-3.8a tests/data/vt_cases.txt >vt_cases.expected

`vt_random_test` feeds random bytes, cut at random places, to two parsers. They must agree, and
cursor, region and grid must stay inside their limits. `vt_timer_test` checks what happens when
an answer or the end of a string never comes.

## Easy to get wrong

- `cx` equals `cols` while a wrap is pending. After an alternate screen gets smaller it can be
  larger still, until the cursor moves.
- Lines can hold cells beyond the last column. They count when the line is wrapped again.
- A line grows in steps, and `capture-pane -R` shows its size. So text is written in runs, not
  character by character.
- A cell whose text reaches 32 bytes loses it, as in tmux.
