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
| Text and screens | `utf8` `colour` `links` `grid` `screen` `vt` | Base |
| Client terminal | `terminfo` `keys` `tty` | Base, cells and frames |
| Compositor | `compose` `compose_map` | Cells, screens, frames, layout places. No server objects |
| Language | `args` `parse` `command` `options` `options_table` `style` `format` | Base. Reaches objects only through callbacks |
| Layout | `layout` `layout_floating` `layout_named` `layout_text` `json` | Base. Works on numbers, not panes |
| Objects | `model` `session` `window` `pane` `spawn` `environ` | All of the above |
| Server | `server` `client` `queue` `target` `variables` `draw` | Objects |
| Commands | `cmd_*` `command_table` | Everything |

Modules use each other only through their headers. A module that would need to know about an object
from a lower row takes a callback instead.

## Drawing

Programs change a pane's `KmScreen`. Nothing is sent to a client at that moment. Before the loop
sleeps, the compositor builds a `KmFrame` for each client that needs one: panes, borders, status
line and anything on top. `draw.c` describes these in a `KmScene`, and `compose.c` makes the frame from
that alone, so it can be tested without a server. The terminal writer compares it with what the terminal already shows and
sends the difference. If a client's terminal is slow, frames are skipped until it has caught up, so a
slow client cannot hold up a pane or fill the server's memory.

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
