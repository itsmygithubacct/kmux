# SPDX-License-Identifier: MIT
"""Random output of a program: mostly escape sequences that nearly make sense, since pure noise is dropped early."""

TEXT = ["hello", " ", "\r\n", "\n", "\r", "\t", "\b", "x" * 79, "x" * 81, "\u6f22", "\u6f22\u5b57" * 41, "e\u0301", "\u0301", "\u200d", "\ufe0f", "\u2764\ufe0f", "\U0001f469\u200d\U0001f469\u200d\U0001f467", "\U0001f1e6\U0001f1e7", "\U0001f44d\U0001f3fd",
        "\u202e", "\u0628\u0627", "\x0e", "\x0f", "\x07", "\x05", "\x1a", "\x18", "\u1100\u1161\u11a8", "a" + "\u0300" * 60]
NUMBERS = ["", "0", "1", "2", "3", "5", "10", "24", "38", "48", "80", "81", "255", "999", "9999", "65535", "65536", "2147483647", "4294967296", "99999999999999"]
MODES = [1, 3, 4, 5, 6, 7, 12, 25, 47, 66, 69, 1000, 1002, 1003, 1004, 1005, 1006, 1047, 1048, 1049, 2004, 2026, 2027, 2031]
STRINGS = ["0;title", "2;" + "t" * 5000, "1;icon", "7;file:///tmp", "8;;http://x", "8;id=a;http://y", "8;;", "4;1;?", "4;300;red", "4;1;#ff0000;2;rgb:1/2/3", "9;4;1;50", "9;4;9;x", "10;?", "11;?", "10;#123456", "11;red", "12;x", "52;c;?", "52;c;aGVsbG8=",
           "52;;!!!!", "52;c;" + "QUFB" * 3000, "104", "104;1", "110", "111", "112", "133;A", "133;B", "133;C", "133;D;1", "133;D", "1337;File=x", "99999;x", "", ";", "\u6f22"]

def sequence(r):
    kind = r.random()
    if kind < 0.45: return r.choice(TEXT)
    if kind < 0.75:
        middle = r.choice([";", ";", ";", ":"]).join(r.choice(NUMBERS) for _ in range(r.choice([0, 1, 1, 2, 2, 3, 5, 40])))
        return "\033[" + r.choice(["", "", "", "", "?", ">", "<", "=", "!"]) + middle + r.choice(["", "", "", "", " ", "$", "'", '"', "#", "*"]) + chr(r.randrange(0x40, 0x7f))
    if kind < 0.84: return f"\033[?{r.choice(MODES)}{r.choice('hhllrs')}"
    if kind < 0.89: return "\033" + r.choice(list("78DEMHcZ=>NO\\") + ["(0", "(B", ")0", "#8", "%G", "k name\033\\"])
    if kind < 0.95: return "\033]" + r.choice(STRINGS) + r.choice(["\007", "\033\\", "", "\x18"])
    if kind < 0.98: return "\033" + r.choice("P_^X") + r.choice(["$qm", "$q q", "$q\"p", "+q544e", "tmux;\033\033]0;x\007", "q#0;2;0;0;0~~@@vv", "Gf=24,s=1,v=1;AAAA", "x" * 2000, "=1s"]) + r.choice(["\033\\", "\033\\", ""])
    return "\n".join(["line"] * r.choice([3, 100, 600]))  # each is five keys, and a list draws all again for each

def garbage(r, size):
    """About size bytes."""
    out = bytearray()
    while len(out) < size:
        if r.random() < 0.03: out += bytes(r.randrange(256) for _ in range(r.choice([1, 2, 5, 50])))
        else: out += sequence(r).encode()
    return bytes(out)

def files(r):
    """The files 0 to 7 of a round."""
    yield garbage(r, 300); yield garbage(r, 5000); yield garbage(r, 60000)
    yield b"".join(b"%d %s\r\n" % (i, b"w" * r.randrange(200)) for i in range(5000))
    yield "\u6f22e\u0301x".encode() * 20000
    yield garbage(r, 20000); yield garbage(r, 2000); yield garbage(r, 200)
