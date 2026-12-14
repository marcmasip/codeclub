#!/usr/bin/env python3
"""Offline PNG -> C header baker for X11 _NET_WM_ICON (zero runtime libpng dep)."""
import struct, sys, zlib

def load_png_rgba(path):
    raw = open(path, "rb").read()
    assert raw[:8] == b"\x89PNG\r\n\x1a\n", "Not a PNG"
    pos = 8
    w = h = bd = ct = 0
    idat = bytearray()
    while pos < len(raw):
        clen, ctype = struct.unpack(">I4s", raw[pos:pos+8])
        cdata = raw[pos+8:pos+8+clen]
        pos += 12 + clen
        if ctype == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", cdata[:10])
            assert bd == 8 and ct in (2, 6), f"Unsupported PNG bitdepth={bd} colortype={ct}"
        elif ctype == b"IDAT":
            idat.extend(cdata)
        elif ctype == b"IEND":
            break
    bpp = 4 if ct == 6 else 3
    stride = w * bpp
    dec = zlib.decompress(bytes(idat))
    out = bytearray(w * h * 4)
    prev = bytearray(stride)
    idx = 0
    for y in range(h):
        ft = dec[idx]; idx += 1
        row = bytearray(dec[idx:idx+stride]); idx += stride
        for i in range(stride):
            a = row[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ft == 1: row[i] = (row[i] + a) & 0xFF
            elif ft == 2: row[i] = (row[i] + b) & 0xFF
            elif ft == 3: row[i] = (row[i] + ((a + b) >> 1)) & 0xFF
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        prev = row
        for x in range(w):
            o = (y * w + x) * 4
            out[o:o+3] = row[x*bpp:x*bpp+3]
            out[o+3] = row[x*bpp+3] if bpp == 4 else 255
    return w, h, out

def downscale_argb(w, h, rgba, tw, th):
    res = []
    for dy in range(th):
        y0 = int(dy * h / th); y1 = max(y0 + 1, int((dy + 1) * h / th))
        for dx in range(tw):
            x0 = int(dx * w / tw); x1 = max(x0 + 1, int((dx + 1) * w / tw))
            sr = sg = sb = sa = cnt = 0
            for sy in range(y0, min(y1, h)):
                for sx in range(x0, min(x1, w)):
                    o = (sy * w + sx) * 4
                    a = rgba[o+3]
                    sr += rgba[o] * a; sg += rgba[o+1] * a; sb += rgba[o+2] * a
                    sa += a; cnt += 1
            a8 = sa // cnt if cnt else 0
            if sa > 0:
                r8 = min(255, sr // sa); g8 = min(255, sg // sa); b8 = min(255, sb // sa)
            else:
                r8 = g8 = b8 = 0
            res.append((a8 << 24) | (r8 << 16) | (g8 << 8) | b8)
    return res

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "logo.png"
    dst = sys.argv[2] if len(sys.argv) > 2 else "src/logo_icon.h"
    w, h, rgba = load_png_rgba(src)
    i48 = downscale_argb(w, h, rgba, 48, 48)
    i24 = downscale_argb(w, h, rgba, 24, 24)

    with open(dst, "w") as f:
        f.write("/* Auto-baked from logo.png by tools/bake_icon.py (X11 _NET_WM_ICON ARGB) */\n")
        f.write("#ifndef CLUB_XTERM_LOGO_ICON_H\n#define CLUB_XTERM_LOGO_ICON_H\n\n")
        f.write("#include <stdint.h>\n\n")
        for sz, arr in ((48, i48), (24, i24)):
            f.write(f"static const uint32_t g_logo_icon_{sz}[{sz * sz}] = {{\n")
            for y in range(sz):
                row = ",".join(f"0x{v:08X}u" for v in arr[y*sz:(y+1)*sz])
                f.write(f"    {row},\n")
            f.write("};\n\n")
        f.write("#endif /* CLUB_XTERM_LOGO_ICON_H */\n")
    print(f"Baked {dst} from {src} ({w}x{h} -> 48x48 + 24x24 ARGB)")

if __name__ == "__main__":
    main()
