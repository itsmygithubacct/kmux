# SPDX-License-Identifier: MIT
"""Makes a list of steps short while the same fault still shows."""
import time

def shorten(steps, shows, workers, seconds):
    """shows(list) says if the fault is there; workers is an executor that tries several at once."""
    end = time.time() + seconds; size = max(1, len(steps) // 2)
    while time.time() < end:
        parts = [steps[:i] + steps[i + size:] for i in range(0, len(steps), size)]
        for part, good in zip(parts, workers.map(shows, parts)):
            if good and len(part) < len(steps): steps = part; break
        else:
            if size == 1: break
            size = max(1, size // 2)
            continue
        size = min(size, max(1, len(steps) // 2))
    return steps

def reduce(steps, shows, workers, seconds):
    """First whole steps, then lines and commands inside the texts that are left."""
    end = time.time() + seconds; steps = shorten(steps, shows, workers, seconds)
    for mark in ("\n", " ; "):
        for i, step in enumerate(steps):
            if step[0] not in ("line", "source") or mark not in step[-1]: continue
            whole = lambda parts, i=i, step=step: [*steps[:i], [*step[:-1], mark.join(parts)], *steps[i + 1:]]
            steps = whole(shorten(step[-1].split(mark), Whole(shows, steps, i, mark), workers, end - time.time()))
    return steps

class Whole:
    """Whether the fault shows with these parts of one text. A class, since it goes to other processes."""
    def __init__(self, shows, steps, at, mark): self.shows, self.steps, self.at, self.mark = shows, steps, at, mark
    def __call__(self, parts): return self.shows([*self.steps[:self.at], [*self.steps[self.at][:-1], self.mark.join(parts)], *self.steps[self.at + 1:]])
