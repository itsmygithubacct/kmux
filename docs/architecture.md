# How kmux is built

kmux is new code that behaves like tmux 3.8a. This page is for people who change it.

## Processes

- **Server.** One process per socket. It owns every session, window and pane, parses pane output,
  and draws every client's terminal. It never blocks: all waiting happens in one `poll()`.
- **Client.** Started by each `kmux` command. It connects to the server, starting it first if the
  command allows that. It sends its arguments, environment, terminal description and terminal
  descriptors, then waits. While attached, the server reads and writes the terminal directly and
  the client only passes on signals such as a resize.

## Modules

| Module | Files in `src/` | Knows about |
| --- | --- | --- |
| Base | `base` `loop` `stream` `wire` | Nothing else |
| Text and screens | `utf8*` `colour*` `links` `grid*` `screen*` `image*` `sixel` `graphics*` (not `graphics_pane`) `vt*` | Base |
| Client terminal | `terminfo` `keys*` `tty*` | Base, cells and frames |
| Compositor | `compose*` | Cells, screens, frames, layout places. No server objects |
| Language | `args` `parse` `command` `options*` `style*` `format*` | Base. Reaches objects only through callbacks |
| Layout | `layout*` `json` | Base. Works on numbers, not panes |
| Objects | `model` `session` `window` `pane` `program` `environ` `buffers` `bindings*` | All of the above |
| Prompts | `prompt` `prompt_text` `prompt_complete` `prompt_draw` `prompt_history` | Options, formats and command names. Not where they are shown |
| Server | `server` `client` `queue` `target` `variables*` `events` `monitor` `jobs` `files` `access` `config` `draw` `status` `input` `mouse` `control` `prompt_pane` `graphics_pane` | Objects |
| On top of panes | `overlay` `menu` `popup` `box` | Objects and the parser for programs |
| Modes | `mode` `copy*` `clock` `panes_mode` `tree` `tree_draw` `choose_*` `switcher` `customize*` `editor` | Objects and prompts |
| Commands | `cmd_*` `command_table` | Everything |
| The program | `main` `front` | `front` is the client process. It knows only the language and the messages in `wire.h` |

Modules use each other only through their headers. A module that would need to know about an object
from a lower row takes a callback instead.

## Drawing

Programs change a pane's `KmScreen`. Nothing is sent to a client at that moment. Before the loop
sleeps, the compositor builds a `KmFrame` for each client that needs one: panes, borders, status
line and anything on top. `draw.c` describes these in a `KmScene`, and `compose.c` makes the frame from
that alone, so it can be tested without a server. The terminal writer compares it with what the terminal already shows and
sends the difference. If a client's terminal is slow, frames are skipped until it has caught up, so a
slow client cannot hold up a pane or fill the server's memory.

Each step looks only at what can have changed:

- A line of a grid has a revision that no other line of the server has. `compose.c` keeps where everything was and which
  revision it showed. If the scene is the same but for lines (`compose_same.c`), only those with a new revision are drawn
  again, and lines that moved are moved in the frame. Anything else that differs makes a complete frame. So a new field of
  `KmScene` that changes the picture has to be compared in `compose_same.c`.
- The frame marks the rows that changed (`changed`, `km_frame_scroll()`), and `tty_draw.c` looks at no others. Whoever
  writes cells into a frame sets the marks. For each row it also keeps where the text ends (`shown_ends`, `wanted_ends`),
  and does not compare the blanks after that. Whoever writes to `shown` sets the end, or `cols` if it is not known.
- `km_client_redraw_output()` is for what programs write: `draw.c` then uses the borders, fill, titles and status lines it
  has. `km_client_redraw()` and `km_client_redraw_status()` expand their formats and styles again, as in tmux. While a
  program writes a lot, its clients are drawn every 10 ms, and at once after a short piece of output.

`compose_test.c` and `tty_draw_test.c` compare this with drawing everything, for random changes.

## Prompts

A `KmPrompt` is one line that asks for text. Whoever shows it passes on keys and draws it: `status.c` for a
client, `prompt_pane.c` for `command-prompt -P`, and modes such as choose-tree. Its callback may free it, so
after a key look at `gone` in the result before using the prompt again. `input.c` offers a key to a message,
then to prompts, and only then to the key tables. While a command waits for its prompt, `offer` in `KmItem` lets
later keys reach that prompt instead of queueing behind the command.

Most prompts and messages freeze the panes on that client: `draw.c` marks their rows as `kept` in the frame, and
the terminal writer leaves those alone. They are drawn again when the prompt closes.

The history file belongs to the user. It is written only if all of it was read and nobody has changed it since. If
it did change, it is read again and the new lines are put after it. The new file gets a name of its own first and
then takes the place of the old one.

## Menus, popups and other things on top

A menu (`menu.h`) belongs to a window. Every client that shows the window sees it and can use it, and its place is one
in the window. A popup (`overlay.h`, `popup.c`) belongs to one client, lies over everything and is placed on the terminal.
Both keep their own `KmScreen`, and `draw.c` puts these into the scene, so nothing below has to be drawn again or stopped.

A popup runs a program as a pane does. `program.c` starts one for both. The rest differs: a popup has no number, no
options and no history, and its program does not learn about other kinds of clients. `KmVtHost` in `popup.c` says what the
program may do outside its box: nearly nothing.

`taken()` in `input.c` is the order in which keys are offered: message, popup, dead or modal pane, menu, prompts, and then
the key tables. A command that ran before a key can open a menu, so all but the prompts are asked again when it is the
key's turn.

Pasted text takes the same way in one piece. The marks at its start and end are keys of their own, which reach a program
only if it asked for them, so `km_client_paste()` never adds any. What no popup, menu or prompt takes waits behind the
keys that came before it.

With a prompt and also a menu or popup open, the cursor is at the prompt, but the one on top says if it shows.

`display-panes` and `clock-mode` are modes of a pane (`panes_mode.c`, `clock.c`), as in tmux 3.8a. They share the big digits.

## Lists to choose from

`choose-tree`, `choose-client`, `choose-buffer`, `customize-mode` and `switch-mode` replace what a pane shows. Each
is a `KmMode`; `cmd_choose.c` opens them. The first four share `tree.c`, which has the lines, keys, tags, search,
filter, questions, menus and help, and `tree_draw.c`, which has what they draw with. A `KmTreeKind` says what is different:
`build` adds the lines, `draw` makes the preview and `act` gets the keys the list has no use for.

- The list is built again whenever something changes. A line is known by its tag, so tags must stay the same for the
  same thing. Items keep numbers or names, or a reference to a client, and are checked when they are used: anything
  in a list can be gone by then. `build` may run inside any call that changes the list, and frees all items.
- Commands and questions can close the mode that started them. Work that is done later keeps `km_tree_id()` and asks
  `km_tree_find()`; the list itself counts who is using it.
- `editor.c` opens a text in the user's editor in a modal pane, and gives back the text when the program ends well.
- `tests/unit/tree_cases.h` was recorded from tmux. The groups `tree_*`, `customize_*`, `buffer_*`, `client_list`,
  `switcher` and `find_window` in `tests/e2e/compare.py` compare the modes on a real server.

## Rules for code

- C11, no warnings with `-Wall -Wextra -Wshadow`. Only the C library is linked. Linux only for now.
- The first line is `/* SPDX-License-Identifier: MIT */`.
- Names start with `Km` for types, `km_` for functions and `KM_` for constants.
- Functions that can fail return -1 or false, with `errno` set or a message in `char **error`.
- Memory from `km_alloc()` never fails. The one who creates something frees it, unless the header
  says that ownership moves.
- Everything from outside is checked: pane output, client messages, layouts, files. A program in a
  pane must not be able to crash the server or make it use memory without limit.
- Comments say why.

tmux is under the ISC licence. If a file follows tmux's code closely, or has a table taken from it,
it uses `SPDX-License-Identifier: ISC` and keeps the copyright and permission notice of the tmux
file. Code under the GPL is never used.

## Tests

`tests/unit/*_test.c` are small programs that test one module. They and kmux itself run only in a
virtual machine, because panes run shells and commands from test input.

`tests/e2e/` runs whole servers, also only in the virtual machine. Each script takes the path of tmux and of kmux:

| Script | What it does |
|---|---|
| `compare.py` | The same steps with both, with attached clients, their screens and control mode |
| `compare_commands.py` | Many command lines with both, comparing output, errors and exit status. A new command line is one more line in `GROUPS` |
| `compare_images.py` | Sixel images with a tmux that has them and with kmux |
| `graphics.py` | The Kitty graphics protocol through a whole kmux, with `terminal.py` as the terminal: windows, splits, popups, copy mode, answers, a slow terminal |
| `marks.py` | What the marks of a shell (OSC 133) tell about its commands, and reading exactly what one wrote |
| `pictures.py` | Programs with images in a real Kitty, with kmux in between and without it, compared pixel by pixel |
| `hostile_client.py` | Broken and hostile messages to a kmux built with `SANITIZE=1`. Looks for crashes, a server that stops answering and descriptors left open |
| `random_commands.py` | Random commands in a kmux built with `SANITIZE=1`, looking for crashes and servers that stop answering |

`tests/stress/` does the same with terminals, keys, the mouse, output of programs and clients that vanish, makes the
steps to a fault short, and keeps them as cases. It also compares speed and memory with tmux. See its README.

`tests/speed/speed.py` measures how much processor time, output and memory servers need for the same steps, in about a
minute: small updates one after the other, 100 MB of text, a changing status line, attaching, resizing with a long
history, and doing nothing with 50 panes. Also only in the virtual machine.
