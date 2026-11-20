#!/usr/bin/env python3
"""
mkicon.py - genera un icono .info de AmigaOS a partir de un PNG:
  imagen planar clasica (4 planos, paleta de Workbench) + GlowIcon (FORM ICON:
  FACE + IMAG, hasta 255 colores con transparencia), que OS 3.5+ y OS4 muestran.
uso: mkicon.py entrada.png salida.info [tool|project|drawer] [--deftool=RUTA] [TOOLTYPE ...]
"""
import sys, struct
from PIL import Image

WB_PAL = [(149, 149, 149), (0, 0, 0), (255, 255, 255), (59, 103, 162), (123, 123, 123), (175, 175, 175),
          (170, 144, 124), (255, 169, 151), (0, 0, 255), (50, 50, 50), (96, 128, 96), (226, 209, 119),
          (255, 212, 203), (122, 96, 72), (210, 210, 210), (229, 93, 93)]


def planar(img_rgba, depth=4):
    w, h = img_rgba.size
    px = img_rgba.load()
    idx = [[0] * w for _ in range(h)]
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a < 128:
                continue
            best = min(range(1, 16), key=lambda i: (WB_PAL[i][0] - r) ** 2 + (WB_PAL[i][1] - g) ** 2 + (WB_PAL[i][2] - b) ** 2)
            idx[y][x] = best
    bpr = ((w + 15) // 16) * 2
    data = bytearray()
    for p in range(depth):
        for y in range(h):
            row = bytearray(bpr)
            for x in range(w):
                if idx[y][x] & (1 << p):
                    row[x >> 3] |= 0x80 >> (x & 7)
            data += row
    return bytes(data)


def chunk(cid, data):
    d = cid + struct.pack('>I', len(data)) + data
    if len(data) & 1:
        d += b'\0'
    return d


def glow(img_rgba):
    w, h = img_rgba.size
    # cuantiza a 255 colores; indice 0 = transparente
    rgb = Image.new('RGB', (w, h), (0, 0, 0))
    rgb.paste(img_rgba, mask=img_rgba.split()[3])
    q = rgb.quantize(colors=255, method=Image.MEDIANCUT)
    pal = q.getpalette()[:255 * 3]
    ncol = len(pal) // 3
    alpha = img_rgba.split()[3].load()
    qp = q.load()
    pixels = bytearray()
    for y in range(h):
        for x in range(w):
            pixels.append(0 if alpha[x, y] < 128 else qp[x, y] + 1)
    palette = bytes([0, 0, 0]) + bytes(pal)
    ncol += 1
    face = struct.pack('>BBBBH', w - 1, h - 1, 0, 0x11, len(palette) - 1)
    imag = struct.pack('>BBBBBBHH', 0, ncol - 1, 0x03, 0, 0, 8, len(pixels) - 1, len(palette) - 1) + bytes(pixels) + palette
    body = b'ICON' + chunk(b'FACE', face) + chunk(b'IMAG', imag) + chunk(b'IMAG', imag)
    return b'FORM' + struct.pack('>I', len(body)) + body


def drawerdata():
    # do_DrawerData != 0 obliga a que vaya aqui la NewWindow + CurrentX/Y (56 bytes)
    nw = struct.pack('>hhhhBBIIIIIIIhhHHH', 50, 50, 420, 180, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0,
                     90, 40, 0xffff, 0xffff, 1)
    assert len(nw) == 48
    return nw + struct.pack('>ii', 0, 0)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    kind = sys.argv[3] if len(sys.argv) > 3 else 'tool'
    tooltypes = sys.argv[4:]
    deftool = None
    if tooltypes and tooltypes[0].startswith('--deftool='):
        deftool = tooltypes.pop(0).split('=', 1)[1]
    img = Image.open(src).convert('RGBA')
    w, h = img.size
    dtype = {'tool': 3, 'project': 4, 'drawer': 2}[kind]
    plane = planar(img)
    gadget = struct.pack('>IhhhhHHHIIIIIhI', 0, 0, 0, w, h + 1, 0x0004, 0x0003, 0x0001, 1, 0, 0, 0, 0, 0, 1)
    do = struct.pack('>HH', 0xE310, 1) + gadget + struct.pack('>BBIIiiIII', dtype, 0, 1 if deftool else 0, 1 if tooltypes else 0,
                                                              -0x80000000, -0x80000000, 1 if kind == 'drawer' else 0, 0,
                                                              200000 if kind == 'tool' else 0)
    assert len(do) == 78, len(do)
    out = bytearray(do)
    if kind == 'drawer':
        out += drawerdata()
    out += struct.pack('>hhhhhIBBI', 0, 0, w, h, 4, 1, 0x0f, 0, 0) + plane
    if deftool:
        b = deftool.encode('latin-1') + b'\0'
        out += struct.pack('>I', len(b)) + b
    if tooltypes:
        out += struct.pack('>I', (len(tooltypes) + 1) * 4)
        for t in tooltypes:
            b = t.encode('latin-1') + b'\0'
            out += struct.pack('>I', len(b)) + b
    if kind == 'drawer':
        out += struct.pack('>IH', 0, 0)   # DrawerData2 (UserData=1): dd_Flags, dd_ViewModes
    out += glow(img)
    open(dst, 'wb').write(out)
    print(dst, len(out), 'bytes')


if __name__ == '__main__':
    main()
