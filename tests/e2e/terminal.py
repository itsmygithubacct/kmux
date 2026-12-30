# SPDX-License-Identifier: MIT
"""A small terminal for tests: a program on a PTY, the text it draws, and its images. It knows what tmux and kmux send for
TERM=xterm-256color, Sixel (kept as they came), and enough of the Kitty graphics protocol to say what would be seen."""
import base64, fcntl, os, pty, re, select, struct, termios, time, zlib

class Image:
    def __init__(self, width, height, data, form): self.width, self.height, self.data, self.form, self.frames = width, height, data, form, []

class Terminal:
    def __init__(self, command, env, cwd, cols=80, rows=24, cell=(10, 20), kitty=False, sixel=False, limit=None):
        self.cols, self.rows, self.cell, self.kitty, self.sixel = cols, rows, cell, kitty, sixel
        self.x = self.y = 0; self.top, self.bottom = 0, rows - 1; self.wrap = False
        self.text = [[" "] * cols for _ in range(rows)]; self.fg = self.us = None; self.colours = {}
        self.sixels = []; self.images = {}; self.places = {}; self.upload = None; self.errors = []; self.log = []
        self.rest = b""; self.sent = 0; self.commands = []; self.limit = limit; self.synchronised = False
        self.pid, self.fd = pty.fork()
        if not self.pid:
            os.chdir(cwd)
            time.sleep(0.05); os.execve(command[0], command, env)
        self.size(cols, rows)
    def size(self, cols, rows):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, cols * self.cell[0], rows * self.cell[1]))
        if (cols, rows) != (self.cols, self.rows):
            self.text = [(self.text[y] if y < len(self.text) else []) for y in range(rows)]
            self.text = [(l + [" "] * cols)[:cols] for l in self.text]
            self.cols, self.rows = cols, rows; self.top, self.bottom = 0, rows - 1
    def type(self, data): os.write(self.fd, data)

    def pump(self, seconds):
        """Reads for at most this long. False if nothing came."""
        if not select.select([self.fd], [], [], seconds)[0]: return False
        try: data = os.read(self.fd, self.limit or 65536)
        except OSError: return False
        self.sent += len(data); self.feed(data); return bool(data)
    def settle(self, quiet=0.12, limit=6.0):
        end = time.time() + limit
        while time.time() < end and self.pump(quiet): pass
    def until(self, found, limit=5.0):
        end = time.time() + limit
        while not found() and time.time() < end: self.pump(0.05)
        return found()

    PART = re.compile(rb"\033P(.*?)\033\\|\033_(.*?)\033\\|\033\](.*?)(?:\a|\033\\)|\033\[([<-?]?)([\d;:]*)([ $]?)([@-~])|\033([ -/]?)([0-~])"
                      rb"|([\0-\032\034-\037])|([ -~]+)|((?:[\xc0-\xdf].|[\xe0-\xef]..|[\xf0-\xf7]...))", re.S)
    def feed(self, data):
        data = self.rest + data; at = 0
        while at < len(data):
            m = self.PART.match(data, at)
            if not m or (m[9] is not None and m[9] in (b"[", b"]", b"P", b"_")): break
            at = m.end()
            if m[1] is not None: self.dcs(m[1])
            elif m[2] is not None: self.apc(m[2])
            elif m[3] is not None: pass
            elif m[7]: self.csi(m[4], m[5], m[6], m[7])
            elif m[9]: self.escape(m[8], m[9])
            elif m[10]: self.control(m[10][0])
            elif m[11]: [self.put(chr(c)) for c in m[11]]
            else: self.put(m[12].decode(errors="replace"))
        self.rest = data[at:]

    def put(self, c):
        if ord(c) in range(0x300, 0x370) or (self.x and self.text[self.y][self.x - 1][0] == "\U0010eeee" and ord(c) > 0x300 and c != "\U0010eeee" and ord(c) < 0x20000 and not c.isprintable() is False and __import__("unicodedata").combining(c)):
            if self.x: self.text[self.y][self.x - 1] += c
            return
        if ord(c) in (0x2069, 0x2066): return
        if self.x >= self.cols: self.x = 0; self.index()
        self.text[self.y][self.x] = c; self.colours[self.y, self.x] = (self.fg, self.us); self.x += 1
    def control(self, c):
        if c == 13: self.x = 0
        elif c == 10: self.index()
        elif c == 8: self.x = max(0, min(self.x, self.cols - 1) - 1)
    def index(self):
        if self.y == self.bottom: self.scroll(1)
        elif self.y < self.rows - 1: self.y += 1
    def scroll(self, n):
        blank = lambda: [" "] * self.cols
        for _ in range(abs(n)):
            if n > 0: self.text.pop(self.top); self.text.insert(self.bottom, blank())
            else: self.text.pop(self.bottom); self.text.insert(self.top, blank())
        whole = self.top == 0 and self.bottom == self.rows - 1
        for key, p in list(self.places.items()):
            if p.get("U"): continue
            if whole or (p["y"] >= self.top and p["y"] + p["rows"] <= self.bottom + 1): p["y"] -= n
            if p["y"] + p["rows"] <= self.top or p["y"] > self.bottom: del self.places[key]
    def escape(self, kind, c):
        if kind: return
        if c == b"D": self.index()
        elif c == b"M":
            if self.y == self.top: self.scroll(-1)
            elif self.y: self.y -= 1
    def erase(self, y, x0, x1):
        for x in range(x0, min(x1, self.cols)): self.text[y][x] = " "; self.colours.pop((y, x), None)
    def csi(self, private, params, between, final):
        if private == b"?":
            if params == b"2026": self.synchronised = final == b"h"
            return
        if private or between: return
        if final == b"m": self.style(params); return
        if final == b"c" and self.sixel is not None: self.type(b"\033[?62;4c" if self.sixel else b"\033[?62c"); return
        n = [int(v) if v.isdigit() else 0 for v in params.split(b";")]; one = max(1, n[0]); x = min(self.x, self.cols - 1)
        if final in b"Hf": self.y = min(self.rows, one) - 1; self.x = min(self.cols, max(1, n[1] if len(n) > 1 else 1)) - 1
        elif final == b"A": self.y = max(0, self.y - one); self.x = x
        elif final == b"B": self.y = min(self.rows - 1, self.y + one); self.x = x
        elif final == b"C": self.x = min(self.cols - 1, x + one)
        elif final == b"D": self.x = max(0, x - one)
        elif final == b"G": self.x = min(self.cols, one) - 1
        elif final == b"d": self.y = min(self.rows, one) - 1
        elif final == b"r": self.top = one - 1; self.bottom = (n[1] if len(n) > 1 and n[1] else self.rows) - 1; self.x = self.y = 0
        elif final == b"S": self.scroll(one)
        elif final == b"T": self.scroll(-one)
        elif final == b"X": self.erase(self.y, x, x + one)
        elif final == b"b": [self.put(self.text[self.y][self.x - 1]) for _ in range(one)]
        elif final == b"K": self.erase(self.y, 0 if n[0] else x, self.cols if n[0] != 1 else x + 1)
        elif final == b"J":
            if n[0] == 2:
                for y in range(self.rows): self.erase(y, 0, self.cols)
                self.places = {k: p for k, p in self.places.items() if p.get("U")}; self.sixels.append("clear")
            elif not n[0]:
                self.erase(self.y, x, self.cols)
                for y in range(self.y + 1, self.rows): self.erase(y, 0, self.cols)
    def style(self, params):
        parts = params.split(b";"); i = 0
        while i < len(parts):
            p = parts[i]
            if p in (b"", b"0"): self.fg = self.us = None
            elif p == b"39": self.fg = None
            elif p == b"59": self.us = None
            elif p == b"38" and parts[i + 1:i + 2] == [b"2"]: self.fg = int(parts[i + 2]) << 16 | int(parts[i + 3]) << 8 | int(parts[i + 4]); i += 4
            elif p in (b"38", b"48"): i += 4 if parts[i + 1:i + 2] == [b"2"] else 2
            elif p.startswith(b"58:2"): v = p.split(b":"); self.us = int(v[-3]) << 16 | int(v[-2]) << 8 | int(v[-1])
            i += 1

    def dcs(self, body):
        if re.match(rb"[\d;]*q", body): self.sixels.append((self.x, self.y, body.decode()))

    def answer(self, k, text):
        if not self.kitty: return
        quiet = int(k.get("q", 0)); good = text == "OK"
        if not good: self.errors.append((k, text))
        if quiet >= (1 if good else 2) or not k.get("i"): return
        self.type(f"\033_Gi={k['i']}{',p=' + k['p'] if k.get('p') else ''};{text}\033\\".encode())
    def apc(self, body):
        if body[:1] != b"G": return
        head, _, payload = body[1:].partition(b";"); k = dict(v.split("=", 1) for v in head.decode().split(",") if "=" in v)
        self.commands.append((k, len(payload)))
        if not self.kitty: return
        action = k.get("a", "t")
        if self.upload and action not in "dpac":
            self.upload[1].append(base64.b64decode(payload)); k = dict(self.upload[0], m=k.get("m", "0"))
        elif action in "tTqf": self.upload = (k, [base64.b64decode(payload)])
        if action in "tTqf":
            if k.get("m") == "1": return
            first, parts = self.upload; self.upload = None; self.transmit(first, b"".join(parts)); return
        if action == "d": self.delete(k)
        elif action == "p": self.place(k)
        elif action == "a":
            if k["i"] not in self.images: self.answer(k, "ENOENT:")
        elif action == "c": self.images[k["i"]].frames.append(k)
    def transmit(self, k, data):
        form = int(k.get("f", 32))
        if k.get("o") == "z": data = zlib.decompress(data)
        if form == 100:
            if data[:8] != b"\x89PNG\r\n\x1a\n": self.answer(k, "EBADPNG:"); return
            w, h = struct.unpack(">II", data[16:24])
        else:
            w, h = int(k.get("s", 0)), int(k.get("v", 0))
            if len(data) != w * h * form // 8: self.answer(k, f"ENODATA:{len(data)}"); return
        if k.get("a") == "q": self.answer(k, "OK"); return
        if k.get("a") == "f":
            if k["i"] not in self.images: self.answer(k, "ENOENT:"); return
            image = self.images[k["i"]]; frame = int(k.get("r", 0))
            if frame == 1 and (w, h) == (image.width, image.height): image.data, image.form = data, form
            image.frames.append((k, data))
        else:
            self.places = {n: p for n, p in self.places.items() if n[0] != k["i"]}
            self.images[k["i"]] = Image(w, h, data, form)
        self.answer(k, "OK")
    def place(self, k):
        if k["i"] not in self.images: self.answer(k, "ENOENT:"); return
        image = self.images[k["i"]]; n = lambda name: int(k.get(name, 0)); cw, ch = self.cell
        w = min(n("w") or image.width, image.width - n("x")); h = min(n("h") or image.height, image.height - n("y"))
        cols = n("c") or (-(-(n("X") + w) // cw) if not n("r") else -(-(w * n("r") * ch) // (h * cw)))
        rows = n("r") or (-(-(n("Y") + h) // ch) if not n("c") else -(-(h * n("c") * cw) // (w * ch)))
        self.places[k["i"], k.get("p", "0")] = {"x": self.x, "y": self.y, "cols": cols, "rows": rows, "source": (n("x"), n("y"), w, h),
            "offset": (n("X"), n("Y")), "asked": (n("c"), n("r")), "z": n("z"), "U": n("U"), "image": image}
        self.answer(k, "OK")
    def delete(self, k):
        self.upload = None; d = k.get("d", "a")
        if d == "f": self.images.get(k["i"], Image(0, 0, b"", 0)).frames.append(k); return
        gone = [n for n in self.places if d in "aA" or (n[0] == k.get("i") and k.get("p", n[1]) == n[1])]
        for n in gone: del self.places[n]
        if d == "I": self.images.pop(k.get("i"), None)

    def seen(self):
        """What is on the screen: for each placement its cells, part of the image, and pixels."""
        return sorted(((p["x"], p["y"], p["cols"], p["rows"]), p["source"], p["offset"], p["asked"], p["z"], zlib.crc32(p["image"].data) & 0xffff)
                      for p in self.places.values() if not p["U"])
    def lines(self): return ["".join(l).rstrip() for l in self.text]
