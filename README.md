# kmux

A terminal multiplexer in C, made for [Kilix](https://github.com/itsmygithubacct/kilix).
It is a reimplementation of tmux. The goal is to behave like tmux 3.8a, and then
to add support for Kilix features.

**kmux is at the start and cannot be used yet.** [How kmux is built](docs/architecture.md) describes the design.

## Using it in place of tmux

kmux installs only as `kmux`. It never installs a program or link called `tmux`,
and it does not change your shell's startup files. If you want `tmux` to start
kmux in your own shell, add this alias yourself:

```sh
alias tmux=kmux
```

An alias works only for commands typed in an interactive shell. Scripts and other
programs that start `tmux` still get the real one.

## Licence

MIT. See [LICENSE](LICENSE). tmux is a separate project under the ISC licence. Any
file that contains code from tmux keeps its original copyright and permission notice.
