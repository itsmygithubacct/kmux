#!/usr/bin/python3 -I
# SPDX-License-Identifier: MIT
"""pictures.py show FRAMEBUFFER FOLDER [CASE ...]   in a terminal: shows each case and keeps what the X server has then
   pictures.py compare FOLDER FOLDER RESULTS         says which pictures are not the same, and writes them as PNG

A terminal with the Kitty graphics protocol shows the same programs with kmux in between and without it. Only for a VM."""
import base64, os, struct, sys, time, tty, zlib

CW, CH = 10, 19
def command(keys, data=b""): return b"\033_G" + keys.encode() + (b";" + base64.b64encode(data) if data else b"") + b"\033\\"
def pixels(w, h, seed=0, alpha=None):
    """Every pixel says where it is, so that a shift or another scale shows."""
    out = bytearray()
    for y in range(h):
        for x in range(w):
            out += bytes(((x * 7 + seed * 50) % 256, (y * 11 + seed * 90) % 256, (128 if (x // 5 + y // 5) % 2 else 30) + seed * 14))
            if alpha is not None: out.append(alpha)
    return bytes(out)
def image(w, h, keys, seed=0): # in chunks, as programs do
    text = base64.b64encode(pixels(w, h, seed)); parts = [text[i:i + 4096] for i in range(0, len(text), 4096)]
    out = f"\033_Gf=24,s={w},v={h},q=2,{keys},m={int(len(parts) > 1)};".encode() + parts[0] + b"\033\\"
    more = "a=f," if "a=f" in keys else "" # the chunks of a frame have to say so
    for i, p in enumerate(parts[1:], 2): out += f"\033_G{more}m={int(i < len(parts))};".encode() + p + b"\033\\"
    return out
def png(w, h, seed=0):
    def part(kind, data): return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    raw = pixels(w, h, seed); rows = b"".join(b"\0" + raw[y * w * 3:(y + 1) * w * 3] for y in range(h))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")
def at(y, x=1): return b"\033[%d;%dH" % (y, x)
MARKS = [0x305, 0x30d, 0x30e, 0x310, 0x312, 0x33d, 0x33e, 0x33f, 0x346, 0x34a]
def holders(image_id, y, x, rows, cols, marks=2, place=0):
    out = b"\033[38;5;%dm" % image_id if image_id < 256 else b"\033[38;2;%d;%d;%dm" % (image_id >> 16 & 255, image_id >> 8 & 255, image_id & 255)
    if place: out += b"\033[58:5:%dm" % place
    for r in range(rows):
        out += at(y + r, x)
        for c in range(cols): out += ("\U0010eeee" + (chr(MARKS[r]) if marks or not c else "") + (chr(MARKS[c]) if marks > 1 or not c else "")).encode()
    return out + b"\033[39;59m"
TEXT = b"".join(at(y) + bytes(33 + (x + y) % 90 for x in range(80)) for y in range(2, 14))
A = image(CW * 6, CH * 3, "a=T,i=5,p=1,C=1")
F = image(CW * 4, CH * 2, "a=t,i=5") + image(CW * 4, CH * 2, "a=f,i=5", 1) + image(CW * 4, CH * 2, "a=f,i=5", 2)
LATER = b"\0" * 7 # wait until this is drawn
SHOW = at(3, 3) + command("a=p,i=5,C=1,q=2")
CASES = {
    "plain": at(3, 5) + A, "small": at(3, 5) + image(7, 5, "a=T,i=5"), "offset": at(3, 5) + image(37, 41, "a=T,i=5,X=7,Y=13") + b"x",
    "cols": at(3, 5) + image(60, 40, "a=T,i=5,c=12") + b"x", "rows": at(3, 5) + image(60, 40, "a=T,i=5,r=5") + b"x", "cols rows": at(3, 5) + image(60, 40, "a=T,i=5,c=20,r=3") + b"x", "cols offset": at(3, 5) + image(60, 40, "a=T,i=5,c=12,X=6,Y=9") + b"x",
    "cols rows high": at(3, 5) + image(60, 40, "a=T,i=5,c=4,r=8") + b"x", "part": at(3, 5) + image(90, 80, "a=T,i=5,x=20,y=30,w=40,h=33") + b"x", "part scaled": at(3, 5) + image(90, 80, "a=T,i=5,x=20,y=30,w=40,h=33,c=10,r=5"),
    "png": at(3, 5) + command("a=T,f=100,i=5,q=2", png(66, 44)), "compressed": at(3, 5) + command("a=T,f=24,s=50,v=40,o=z,i=5,q=2", zlib.compress(pixels(50, 40))), "alpha": TEXT + at(3, 5) + command("a=T,f=32,s=50,v=40,i=5,q=2", pixels(50, 40, 0, 128)),
    "text under": TEXT + at(3, 5) + A, "text over": TEXT + at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,z=-1,C=1"), "text later": at(3, 5) + A + TEXT, "far under": TEXT + b"\033[41m" + at(4, 6) + b"  red  \033[m" + at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,z=-1073741825,C=1"),
    "two": at(3, 5) + A + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1), "two z": at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,z=2") + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6,z=1", 1), "same z by id": at(3, 5) + image(CW * 6, CH * 3, "a=T,i=9") + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1), "same z": at(3, 5) + image(CW * 6, CH * 3, "a=T,i=6") + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=9", 1), "same z later": at(3, 5) + image(CW * 6, CH * 3, "a=T,i=9") + LATER + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1),
    "same z replaced": at(3, 5) + A + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1) + at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,p=1,C=1", 2), "same z film": at(3, 5) + A + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1) + b"".join(LATER * (n < 3) + at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,p=1,C=1", n + 1) for n in range(9)), "same z film under text": TEXT + at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,p=1,C=1,z=-9") + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6,z=-9", 1) + LATER + at(3, 5) + image(CW * 6, CH * 3, "a=T,i=5,p=1,C=1,z=-9", 2), "same z moved": at(3, 5) + A + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1) + at(5, 9) + command("a=p,i=5,p=1,q=2"), "places over": at(3, 5) + A + at(4, 8) + command("a=p,i=5,p=9,q=2") + at(5, 11) + command("a=p,i=5,p=4,q=2"),
    "three places": at(3, 5) + A + b"".join(at(6 + n, 9 * n + 9) + command(f"a=p,i=5,p={n + 2},q=2") for n in range(3)),
    "moved": at(3, 5) + A + at(9, 20) + command("a=p,i=5,p=1,q=2"), "replaced": at(3, 5) + A + image(CW * 5, CH * 3, "a=T,i=5,p=1", 2), "deleted": at(3, 5) + A + at(4, 8) + image(CW * 6, CH * 3, "a=T,i=6", 1) + command("a=d,d=i,i=5"),
    "right edge": at(3, 77) + image(CW * 8, CH * 3, "a=T,i=5") + b"x", "right edge scaled": at(3, 75) + image(47, 31, "a=T,i=5,c=12,r=6"), "right edge cols": at(3, 75) + image(47, 31, "a=T,i=5,c=12"), "right edge rows": at(3, 75) + image(47, 31, "a=T,i=5,r=6"), "bottom": at(23, 5) + image(CW * 4, CH * 5, "a=T,i=5") + b"x", "bottom C=1": at(23, 5) + image(CW * 4, CH * 5, "a=T,i=5,C=1"), "large": at(1) + image(900, 500, "a=T,i=5"),
    "scrolled": at(3, 5) + A + at(24) + b"\n" * 3 + b"end", "scrolled part": at(3, 5) + A + at(24) + b"\n" * 4 + b"end", "scrolled off": at(3, 5) + A + at(24) + b"\n" * 9, "scrolled scaled": at(3, 5) + image(47, 31, "a=T,i=5,c=12,r=6") + at(24) + b"\n" * 5, "scrolled cols": at(3, 5) + image(47, 31, "a=T,i=5,c=12") + at(24) + b"\n" * 4, "scrolled rows": at(3, 5) + image(47, 31, "a=T,i=5,r=6") + at(24) + b"\n" * 5, "scrolled down": at(3, 5) + A + b"\033[2T",
    "region": at(5, 5) + A + b"\033[4;9r\033[1S", "region cut": at(5, 5) + A + b"\033[4;9r\033[2S\033[1T", "region not in": at(3, 5) + A + b"\033[4;9r\033[1S", "alternate": at(3, 5) + A + b"\033[?1049h" + at(6, 6) + image(CW * 2, CH * 2, "a=T,i=5", 1), "alternate back": at(3, 5) + A + b"\033[?1049h" + at(6, 6) + image(CW * 2, CH * 2, "a=T,i=5", 1) + b"\033[?1049l",
    "erased": at(3, 5) + A + b"\033[2J", "erased below": at(3, 5) + A + at(1) + b"\033[J", "relative": at(3, 5) + A + image(CW * 2, CH, "a=T,i=6,P=5,Q=1,H=8,V=2", 1), "relative moved": at(3, 5) + A + image(CW * 2, CH, "a=T,i=6,P=5,Q=1,H=-3,V=1", 1) + at(8, 30) + command("a=p,i=5,p=1,q=2"),
    "holders": image(CW * 6, CH * 3, "a=T,U=1,i=5,c=6,r=3") + holders(5, 4, 7, 3, 6), "holders few marks": image(CW * 6, CH * 3, "a=T,U=1,i=5,c=6,r=3") + holders(5, 4, 7, 3, 6, 0), "holders row mark": image(CW * 6, CH * 3, "a=T,U=1,i=5,c=6,r=3") + holders(5, 4, 7, 3, 6, 1), "holders high id": image(CW * 6, CH * 3, "a=T,U=1,i=70000,c=6,r=3") + holders(70000, 4, 7, 3, 6), "holders shape": image(50, 90, "a=T,U=1,i=5,c=8,r=3") + holders(5, 4, 7, 3, 8), "holders partly": image(CW * 6, CH * 3, "a=T,U=1,i=5,c=6,r=3") + holders(5, 4, 7, 2, 4) + at(4, 8) + b"ab",
    "holders place": image(CW * 6, CH * 3, "a=T,U=1,i=5,p=3,c=6,r=3") + command("a=p,U=1,i=5,p=4,c=3,r=2,q=2") + holders(5, 4, 7, 2, 3, 2, 4) + holders(5, 9, 7, 3, 6, 2, 3), "holders none": holders(77, 4, 7, 2, 3), "holders scrolled": image(CW * 6, CH * 3, "a=T,U=1,i=5,c=6,r=3") + holders(5, 4, 7, 3, 6) + at(24) + b"\n" * 4, "relative to holders": image(CW * 6, CH * 3, "a=T,U=1,i=5,p=1,c=6,r=3") + holders(5, 4, 7, 3, 6) + image(CW * 2, CH, "a=T,i=6,P=5,Q=1,H=8,V=2", 1),
    "frame 2": F + SHOW + command("a=a,i=5,s=1,c=2,q=2"), "frame 3": F + SHOW + command("a=a,i=5,s=1,c=3,q=2"), "frame part": F + SHOW + image(12, 9, "a=f,i=5,r=1,x=9,y=7,X=1", 2), "frame blend": F + SHOW + command("a=f,i=5,r=1,x=5,y=5,f=32,s=20,v=20,q=2", pixels(20, 20, 2, 128)), "compose": F + SHOW + command("a=c,i=5,r=2,c=1,w=15,h=12,X=3,Y=4,x=9,y=8,q=2"), "frame gone": F + SHOW + command("a=d,d=f,i=5"), "frame base": image(CW * 4, CH * 2, "a=t,i=5") + image(12, 9, "a=f,i=5,c=1,x=9,y=7", 2) + SHOW + command("a=a,i=5,c=2,q=2"), "frame background": image(CW * 4, CH * 2, "a=t,i=5") + image(12, 9, f"a=f,i=5,Y={0x30c050ff},x=9,y=7", 2) + SHOW + command("a=a,i=5,c=2,q=2"),
    "many": b"".join(at(1 + n // 12 * 2, 1 + n % 12 * 6) + image(CW * 5, CH, f"a=T,i={n + 1}", n % 9) for n in range(120)), "video": b"".join(at(3, 5) + image(CW * 9, CH * 4, "a=T,i=5,p=1,C=1", n % 9) for n in range(30)), "video by frames": at(3, 5) + image(CW * 9, CH * 4, "a=T,i=5,p=1,C=1") + b"".join(image(CW * 9, CH * 4, "a=f,i=5,r=1", n % 9) for n in range(31)),
}
# The specification wants an image with columns and rows to keep its shape. Kitty 0.41 still stretches it, kmux does as specified when it cuts one.
STRETCHED = {"right edge scaled", "scrolled scaled"}
# Scaled and cut in the middle of a pixel of the image: the size can be a little different, so here only that is compared.
ROUNDED = {"right edge cols": 2, "scrolled rows": 4}
def show(framebuffer, folder, names):
    os.makedirs(folder, exist_ok=True); tty.setraw(0)
    def picture():
        with open(framebuffer, "rb") as f: return f.read()
    def put(data):
        while data: data = data[os.write(1, data):]
    put(b"\033[?25l"); time.sleep(0.5)
    for name, data in CASES.items():
        if names and name not in names: continue
        put(b"\033[r\033[?1049l\033c\033[3J\033[?25l"); time.sleep(0.1); empty = picture()
        for i, part in enumerate(data.split(LATER)): time.sleep(0.5 * bool(i)); put(part)
        end = time.time() + 2.0; last, since = None, time.time()
        while time.time() < end:
            now = picture()
            if now != last: last, since = now, time.time()
            # What is drawn late must not be missed: wait longer while there is nothing.
            elif time.time() - since > (0.35 if now != empty else 0.6): break
            time.sleep(0.03)
        with open(f"{folder}/{name}", "wb") as f: f.write(zlib.compress(last, 1))
    open(f"{folder}/.done", "w").close()
def read(path):
    raw = zlib.decompress(open(path, "rb").read()); head = struct.unpack(">25I", raw[:100]); start = head[0] + head[19] * 12
    return head[4], head[5], head[12], raw[start:]
def write_png(path, w, h, step, raw):
    rows = b"".join(b"\0" + bytes(v for x in range(w) for v in (raw[y * step + x * 4 + 2], raw[y * step + x * 4 + 1], raw[y * step + x * 4])) for y in range(h))
    part = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    with open(path, "wb") as f: f.write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows, 1)) + part(b"IEND", b""))
def compare(one, two, results):
    bad = blank = written = 0; names = [n for n in CASES if os.path.exists(f"{one}/{n}")]
    for name in names:
        if not os.path.exists(f"{two}/{name}"): print(f"missing: {name}"); bad += 1; continue
        w, h, step, a = read(f"{one}/{name}"); b = read(f"{two}/{name}")[3]; blank += len(set(a[i:i + 4] for i in range(0, len(a), 4))) < 3
        if a == b: continue
        # A scaled image that is cut can differ by the rounding of its edge: count pixels that are clearly different.
        rows = [y for y in range(h) if a[y * step:(y + 1) * step] != b[y * step:(y + 1) * step]]; far = []
        for y in rows: far += [(x, y) for x in range(w) if max(abs(a[y * step + x * 4 + k] - b[y * step + x * 4 + k]) for k in range(3)) > 40]
        if name in STRETCHED: print(f"stretched by this Kitty: {name}: {len(far)} pixels"); continue
        if name in ROUNDED:
            sizes = []
            for x in (a, b):
                lit = [(i % step // 4, i // step) for i in range(0, h * step, 4) if max(x[i:i + 3]) > 40]; sizes.append((min(p[0] for p in lit), min(p[1] for p in lit), max(p[0] for p in lit), max(p[1] for p in lit)))
            if all(abs(p - q) <= ROUNDED[name] for p, q in zip(*sizes)): print(f"rounded: {name}: {sizes}"); continue
        if len(far) <= 45: print(f"nearly: {name}: {len(far)} pixels, {len(rows)} rows"); continue
        bad += 1; print(f"differs: {name}: {len(far)} pixels in {min(x for x, _ in far)},{min(y for _, y in far)} to {max(x for x, _ in far)},{max(y for _, y in far)}")
        if written < 12: written += 1; write_png(f"{results}/{name}.direct.png", w, h, step, a); write_png(f"{results}/{name}.kmux.png", w, h, step, b)
    print(f"{len(names)} pictures, {blank} of them empty, {bad} differ"); return bool(bad or not names)
if __name__ == "__main__":
    if sys.argv[1] == "show": show(sys.argv[2], sys.argv[3], sys.argv[4:])
    else: sys.exit(compare(*sys.argv[2:5]))
