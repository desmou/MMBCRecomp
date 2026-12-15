"""Rasterize the launcher's icon from source: a cut-corner tile with a racing wheel and a lightning bolt (an original
design; release/LauncherView.cpp draws the same emblem in the window)."""
import math
import struct


def circle(cx, cy, r, sides=48):
    return [(cx + r * math.cos(2 * math.pi * i / sides), cy + r * math.sin(2 * math.pi * i / sides)) for i in range(sides)]


def emblem(cx, cy, k):
    """The window's emblem (LauncherView.cpp emblem()), centred on (cx, cy) at k icon units per emblem unit."""
    at = lambda x, y: (cx + x * k, cy + y * k)
    bolt = [(7, -28), (-9, 3), (-1, 3), (-7, 28), (11, -5), (3, -5)]
    shapes = [((225, 233, 255), circle(cx, cy, 22 * k)), ((14, 22, 52), circle(cx, cy, 17 * k)),
              ((46, 104, 214), circle(cx, cy, 15 * k))]
    for i in range(5):
        a = math.radians(i * 72 - 90)
        dx, dy = math.cos(a), math.sin(a)
        nx, ny = -dy * 1.2, dx * 1.2
        shapes.append(((14, 22, 52), [at(nx, ny), at(dx * 15 + nx, dy * 15 + ny), at(dx * 15 - nx, dy * 15 - ny), at(-nx, -ny)]))
    shapes.append(((225, 233, 255), circle(cx, cy, 4 * k, 24)))
    shapes.append(((14, 22, 52), [at(x * 1.16 + .6, y * 1.1 + .6) for x, y in bolt]))
    shapes.append(((255, 200, 56), [at(x, y) for x, y in bolt]))
    return shapes


# Coordinates on a 64-unit square. Each facet uses a flat, fully opaque color; later facets cover earlier ones.
FACETS = [
    ((10, 16, 38), [(3, 0), (63, 0), (63, 53), (53, 63), (0, 63), (0, 4)]),
    ((23, 33, 68), [(3, 0), (51, 0), (0, 52), (0, 4)]),
    ((255, 92, 84), [(47, 4), (59, 4), (56, 7), (44, 7)]),
    *emblem(31.5, 34, 0.94),
]


def rgba(size):
    """Sample each pixel on a 4×4 grid and retain transparency at the tile edges."""
    side = size * 4
    canvas = bytearray(side * side * 4)
    for color, points in FACETS:
        scaled = [(x * side / 64, y * side / 64) for x, y in points]
        edges = list(zip(scaled, scaled[1:] + scaled[:1]))
        pixel = bytes((*color, 255))
        for row in range(side):
            y = row + 0.5
            xs = sorted(x1 + (y-y1) * (x2-x1) / (y2-y1)
                        for (x1, y1), (x2, y2) in edges if min(y1,y2) <= y < max(y1,y2))
            for first, last in zip(xs[::2], xs[1::2]):
                start, end = math.ceil(first - 0.5), math.ceil(last - 0.5)
                offset = 4 * (row * side + start)
                canvas[offset:offset + (end-start)*4] = pixel * (end-start)
    result = bytearray(size * size * 4)
    for y in range(size):
        for x in range(size):
            offset = (4*y*side + 4*x) * 4
            samples = b''.join(canvas[i:i+16] for i in range(offset, offset+4*side*4, side*4))
            count = sum(samples[3::4]) // 255
            if count:
                color = [sum(samples[channel::4]) // count for channel in range(3)]
                i = 4 * (y * size + x)
                result[i:i+4] = bytes((*color, (255 * count + 8) // 16))
    return bytes(result)


def icon_image(size, pixels):
    row_size = size * 4
    xor = bytearray()
    mask = bytearray()
    for y in reversed(range(size)):
        row = pixels[y*row_size:(y+1)*row_size]
        bgra = bytearray(row)
        bgra[0::4], bgra[2::4] = row[2::4], row[0::4]
        xor.extend(bgra)
        bits = bytearray(4 * ((size + 31) // 32))
        for x, alpha in enumerate(row[3::4]):
            if alpha == 0:
                bits[x // 8] |= 128 >> (x % 8)
        mask.extend(bits)
    return struct.pack('<IiiHHIIiiII', 40, size, 2*size, 1, 32, 0, len(xor), 0, 0, 0, 0) + xor + mask


def windows_icon(render=rgba):
    """Return the .ico file and the expected PE resources in directory order."""
    images = {size: icon_image(size, render(size)) for size in (16, 24, 32, 48, 64, 128, 256)}
    header = bytearray(struct.pack('<HHH', 0, 1, len(images)))
    position = len(header) + 16 * len(images)
    for size, image in images.items():
        dim = size % 256
        header.extend(struct.pack('<BBBBHHII', dim, dim, 0, 0, 1, 32, len(image), position))
        position += len(image)
    return bytes(header) + b''.join(images.values()), images


def png(size):
    """The icon as a PNG file, for a store listing (python release/launcher_icon.py 1024 icon.png)."""
    import zlib
    pixels = rgba(size)
    rows = b''.join(b'\0' + pixels[y*4*size:(y+1)*4*size] for y in range(size))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


if __name__ == '__main__':
    import sys
    if len(sys.argv) != 3 or not sys.argv[1].isdigit() or not 16 <= int(sys.argv[1]) <= 2048:
        sys.exit('usage: launcher_icon.py SIZE OUTPUT.png   (SIZE from 16 to 2048)')
    with open(sys.argv[2], 'xb') as out:
        out.write(png(int(sys.argv[1])))
