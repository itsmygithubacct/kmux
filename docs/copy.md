# Copy mode and view mode

Both behave as `window-copy.c` and `grid-reader.c` of tmux 3.8a do, odd cases included. Copy mode shows
the text of a pane, view mode what commands print. `copy.h` is for the rest of the server, `copy_internal.h`
for these files only.

| File | What it does |
| --- | --- |
| `copy.c` | the two `KmMode` objects, where the text comes from, formats, output of commands |
| `copy_commands.c` | the table of all `send-keys -X` commands, and repeating them |
| `copy_reader.c` | a cursor that walks over a grid: characters, words, jumps |
| `copy_move.c` | moving the cursor and the view |
| `copy_select.c` | the selection, and copying it to a buffer, the clipboard or a command |
| `copy_search.c` | searches, and the marks on the matches in view |
| `copy_draw.c` | the picture: text, colours, line numbers, the position |
| `copy_mouse.c` | dragging, and the scroll bar |
| `cmd_copy.c` | the `copy-mode` command |

## State

A `Copy` has a text of its own, a screen with history. Opening the mode copies it from the pane, so new output
changes nothing until `refresh-now` or `refresh-on`. Then `km_grid_follow()` adds only the new lines, if it can.

A line is a row of that grid, counted from the oldest. The view starts `oy` lines above the end of the history.
Functions in the modules only change this state. The entry points, a command, a timer or the mouse, call
`copy_draw()` once at the end.

## Tests

`copy_test` runs `tests/data/copy_cases.txt` and compares the state after each command, and what was copied, with
`copy_cases.expected`, which a real tmux 3.8a made. Run one case with `copy_test NAME`. To add a case, write it into
`copy_cases.txt` and make the results again, on a machine where starting tmux servers is fine, such as a VM:

    python3 tools/copy_reference.py /path/to/tmux-3.8a tests/data/copy_cases.txt >copy_cases.expected

The same test runs random commands on hostile text while the pane changes. The groups `copy_*` and `view_mode` in
`tests/e2e/compare.py` compare how it looks, keys, the mouse and scroll bars.

## Easy to get wrong

- The cursor can be in a row below the view: `other-end`, searches with emacs keys, and moving in a pane of less than
  four rows put it there. It is never below the text. `copy_stay_inside()` sees to that.
- The cursor can be to the right of the text: `next-word` ends one column after the last line, and the mark keeps
  its column when the pane gets narrower. The grid functions accept any position.
- Whether a command removes the marks of a search depends on the command and on the keys, see the rules in the table.
- `send-keys -N` can ask for 4294967295 times. `again()` stops when nothing changes any more, or after ten seconds.
- A variable of the mode is worked out only if a format asks for it (`km_format_wants()`). The match and the word under
  the cursor cost too much to have them ready for each format.
