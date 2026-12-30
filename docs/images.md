# Images

kmux shows two kinds of images from programs in panes: Sixel, as tmux built with `--enable-sixel` does, and the Kitty
graphics protocol, which tmux does not have. An image belongs to its pane. It is cut where the pane ends and where
something lies on top, scrolls with the text, and is there again after attaching.

## The model

- **`KmImage`** (`image.h`) is one picture as the program sent it: RGB, RGBA or PNG, compressed or not. kmux never
  decodes it. It is kept as a list of *steps*: the first data, then animation frames and changes to them. Each step has
  a serial number, so a terminal that has seen all up to some number needs only the later ones.
- **`KmImages`** (`image_screen.h`) holds the images of one screen and where they are placed. The main and the alternate
  screen each have their own, like their text. A Kitty placement is anchored to a line, so it goes into the history
  with it. A Sixel image is a part of the visible text, as in tmux: writing over it removes it.
- **`KmFrameImage`** (`image.h`) is one visible rectangle of a placement in the frame of a client. The compositor
  knows for each cell which pane it shows, so it cuts placements at pane edges, floating panes, menus, popups, prompts
  and messages. One placement can become several rectangles.
- **The terminal writer** (`tty_images.c`) remembers what its terminal has. It gives images numbers of its own, since
  programs in different panes choose the same ones, sends data once and only when it is visible, moves what moved
  and deletes what is gone.

```
program -> vt.c -> graphics.c / sixel.c -> KmImages of the screen
                                               |  compose_images.c cuts
                                           KmFrame.images -> tty_images.c -> terminal
```

## Placeholders

A program can show an image with the character U+10EEEE instead of a position. The number of the image is in the text
colour. The compositor looks up which image of the pane is meant, writes row and column into the cell and marks it
`KM_CELL_IMAGE`; the writer puts the terminal's number into the colour. An unknown number is left as it is, because
the image may have been sent past kmux with `allow-passthrough`.

## Slow terminals

Data goes out in small pieces with the text of other panes in between. A terminal never shows part of an
image. To delete another one can stop an image that is on its way, but not more than twice; then the deletion waits. When a program replaces images faster than the terminal takes them, those in between are never sent.

## The Kitty graphics protocol

All actions are there: sending (`a=t`, `T`, directly, from files, temporary files and shared memory, in chunks, compressed),
placing (`a=p`, with relative placements and placeholders), deleting, animations (`a=f`, `a`, `c`) and questions (`a=q`).
It was written from the specification; answers, cursor movement, scrolling and deletion were compared with Kitty 0.41.1 from
outside. `tests/data/graphics_cases.txt` has what it answered.

| File | What |
|---|---|
| `graphics.c` | reads commands, sends answers, places and deletes |
| `graphics_data.c` | base64, the size of a PNG, files and shared memory |
| `graphics_frames.c` | animations as steps, and tidying them |
| `graphics_store.c` | images and placements of a screen, limits, scrolling |
| `graphics_pane.c` | connects it with the pane and the options |

### Who answers

A program gets an answer from kmux only if an attached terminal that shows Kitty graphics has the window in its session.
Otherwise there is silence, so programs do not send images that nobody can see. A client in control mode finds the commands
in `%output` and answers them itself with `send-keys -H`; while one is attached that wants output, kmux does not answer.

Each terminal is asked when it attaches. The feature `kitty` in `terminal-features` sets it by hand:
`set -as terminal-features ',myterm*:kitty'`.

### Settings

These are kmux's own. Only the whole name counts, so that short names mean what they do in tmux, and lists such as
`show-options -s` and customize mode have them only after they were changed.

| Option | Scope | Default | |
|---|---|---|---|
| `allow-graphics` | window, pane | `on` | whether programs may use the protocol |
| `graphics-limit` | server | `320` | megabytes of image data for one screen of a pane; animation frames may have five times as much |
| `graphics-total-limit` | server | `1024` | megabytes for all panes together |

When there is no room, images without a place go first, then the oldest. An image has at most 10000 pixels in each
direction, a screen 4096 images and 2048 placements, and parents go 8 levels up. Images can hang on at most 16 different images
that placeholders show.

### Files

The server reads them with the rights of its user, and only regular files. Nothing below `/proc`, `/sys` and `/dev` is read
except `/dev/shm`, also not through links or other mounts. A temporary file is removed only if its name has
`tty-graphics-protocol` in it and it is in a folder for temporary files. Every failure to read a file
gives the same answer, without the reason. As in Kitty, a program can still find out that a readable file is there and
that it has at least some length, because then its command works; that includes programs on another computer over SSH.
`allow-graphics off` stops all of it. One screen can read 1 GB in a second; what is more fails with `EAGAIN`.
A file on a slow file system holds up the server while it is read.

### Not the same as in Kitty

- Compressed data and PNG are not decoded. Only their start is checked, so damaged data gets `OK` and the terminal shows
  nothing.
- `ESC [ 2 J` does not end an upload in chunks. A reset (`ESC c`) does.
- Of images at the same height the later one is on top, as in Kitty; the specification says the one with the higher id. For
  an image with new data kmux may use a z that is higher by one for those above it. That is not possible for z=-1.
- An image with both columns and rows keeps its shape, as specified. Kitty before that change stretches it, but not
  when kmux has to cut it at an edge. A scaled image that is cut can be a few pixels larger or smaller.
- Error texts for files have no details, and some rare errors have other names (`ENOSPC` when there is no room).
- Very long animations that are changed step by step are tidied up. A terminal that attaches later can then miss the
  oldest changes of one that has more than 1024 of them that cannot be merged.
