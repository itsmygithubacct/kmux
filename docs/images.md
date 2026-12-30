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

Data goes out in small pieces with the text of other panes in between. An image that has been started is always
finished. When a program replaces images faster than the terminal takes them, those in between are never sent.
