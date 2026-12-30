# kmux

A terminal multiplexer in C, made for [Kilix](https://github.com/itsmygithubacct/kilix).
It is a new program that behaves like tmux 3.8a: the same commands, key bindings, options,
formats, configuration language and control mode. It also shows [images](docs/images.md) in panes, from the Kitty graphics
protocol and Sixel, and a program can ask how a command in a pane ended and what exactly it wrote. Support for more Kilix
features is being added on top.

**kmux is new.** It works and is tested against tmux all the time, but nobody has used it for
long, and there is no release yet. Do not trust it with work you cannot lose.

## Build and try it

You need Linux, a C compiler and make. Only the C library is linked.

```sh
make
./build/kmux
```

It reads `~/.kmux.conf` or `~/.config/kmux/kmux.conf`. To use your tmux settings, put this line there:

```
source-file ~/.tmux.conf
```

`make install` installs the program and its manual under `/usr/local`; `make install PREFIX=~/.local` for your user
only. The manual lists how kmux differs from tmux. kmux has its own socket, so it can run next to tmux.

## Using it in place of tmux

kmux installs only as `kmux`. It never installs a program or link called `tmux`,
and it does not change your shell's startup files. If you want `tmux` to start
kmux in your own shell, add this alias yourself:

```sh
alias tmux=kmux
```

An alias works only for commands typed in an interactive shell. Scripts and other
programs that start `tmux` still get the real one.

## For developers

[How kmux is built](docs/architecture.md) describes the design, the rules for code and the tests. The tests run shells
with test input, so they start only in a virtual machine.

## Licence

MIT. See [LICENSE](LICENSE). tmux is a separate project under the ISC licence. Any
file that contains code from tmux keeps its original copyright and permission notice.
