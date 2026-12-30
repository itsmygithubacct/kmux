# Stress test

`stress.py` starts servers built with `SANITIZE=1`, does random things to them from several clients at once, and says
which of them crashed, stopped answering, leaked memory, got into a wrong state or left something behind. The same seed
makes the same steps, though not the same timing. It runs only in a virtual machine, because it starts random programs
and kills processes; outside one it stops at once.

| File | What it does |
|---|---|
| `stress.py` | The program: rounds, the list of faults, and the options (`--help`) |
| `make.py`, `words.py`, `data.py` | Make the steps from the usage that `list-commands` prints, so a new command needs no change here |
| `play.py` | Does the steps of one round and checks the server. Its first lines say what the steps are |
| `reduce.py` | Makes the list of steps of a fault short |
| `cases.json` | Faults that were found and mended. `--cases` does them all |
| `speed.py` | Seconds, processor time and memory of tmux and kmux for large amounts of text, windows, panes and history |

    stress.py BINARY --seed 7000 --rounds 24 --steps 250     # random rounds
    stress.py BINARY --cases                                 # the ones that must stay good
    stress.py BINARY --case FAULT.json --rounds 8            # one list of steps, eight times

Put a normal build next to the binary, with `-plain` at the end of its name: most command clients then use it, and start
many times faster. Each fault is written to the folder of `--out` as a list of steps (`.json`) and a report (`.txt`).

## From a fault to a case

1. Do the `.json` again with `--case`. If it shows only now and then, use more rounds.
2. Give `--reduce` more seconds, or take away steps by hand. A few commands are usually enough.
3. Mend the fault. Add the steps to `cases.json` under a name that says what happens.
4. `--cases` must fail with the old build and pass with the new one.

## What counts as a hang

A server hangs if it uses 30 seconds of processor time without answering. If it does not answer for 90 seconds and does
nothing, it is blocked: that is always a fault, usually a read or write that waits. A hang may only be slow. The checks
make some work up to a hundred times slower, above all in the list modes, which draw everything again for each key. So do
the same steps with a normal build before you look for an endless loop: if that one answers, it was only slow.

An answer that takes more than 5 seconds is no fault, but it is printed with the first steps after the last time the
server had nothing to do. One of them is usually the slow one. Do them with tmux too: it is often as slow.
