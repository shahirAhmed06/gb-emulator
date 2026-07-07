import sys

# font.bin: 1bpp 8x8 glyphs, glyph i corresponds to ASCII (i + 0x20)
font = open(sys.argv[1] if len(sys.argv) > 2 else 'font.bin', 'rb').read()
glyphs = {}
for i in range(len(font) // 8):
    rows = tuple(font[i * 8 + r] for r in range(8))
    glyphs.setdefault(rows, i)

txt = open(sys.argv[-1]).read().splitlines()
grid = [line.ljust(160) for line in txt] + [' ' * 160] * 144
out = []
for ty in range(18):
    line = ''
    for tx in range(20):
        rows = []
        for r in range(8):
            v = 0
            for c in range(8):
                if grid[ty * 8 + r][tx * 8 + c] == '#':
                    v |= 0x80 >> c
            rows.append(v)
        rows = tuple(rows)
        if all(v == 0 for v in rows):
            line += ' '
            continue
        i = glyphs.get(rows)
        line += chr(i + 0x20) if i is not None and 0 <= i + 0x20 < 127 else '?'
    out.append(line.rstrip())
print('\n'.join(l for l in out))
