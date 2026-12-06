#!/usr/bin/env python3
# Builds dlls/haiku.msstyles from the output of haikulook (run on Haiku: ./haikulook <rawdir>):
#   generate.py <rawdir>   writes ../haiku.rc and the replaced ../blue_*.bmp (same sizes and headers as the Aero files)
# The text colours come from the Haiku theme at the time haikulook was run; run both again when the theme changes.
import glob, os, re, struct, sys

here = os.path.dirname(os.path.abspath(__file__))
out = os.path.dirname(here)
aero = os.path.join(os.path.dirname(out), 'aero.msstyles')
raw = sys.argv[1]

# 1. the bitmaps
names = []
for p in sorted(glob.glob(raw + '/*.raw')):
    name = os.path.basename(p)[:-4]
    d = open(p, 'rb').read()
    w, h = struct.unpack('<ii', d[:8]); px = d[8:]
    tpl = open(f'{aero}/{name}.bmp', 'rb').read()
    off = struct.unpack('<I', tpl[10:14])[0]
    tw, th = struct.unpack('<ii', tpl[18:26]); bpp = struct.unpack('<H', tpl[28:30])[0]
    assert (tw, abs(th)) == (w, h), (name, tw, th, w, h)
    hdr = bytearray(tpl[:off])
    rows = []
    for y in range(h - 1, -1, -1):
        row = px[y * w * 4:(y + 1) * w * 4]
        if bpp == 32:
            rows.append(bytes(row))
        else:
            r = bytearray()
            for x in range(w):
                r += bytes(row[x * 4:x * 4 + 3])
            r += b'\0' * ((-len(r)) % 4)
            rows.append(bytes(r))
    body = b''.join(rows)
    hdr[2:6] = struct.pack('<I', len(hdr) + len(body))
    hdr[34:38] = struct.pack('<I', len(body))
    open(f'{out}/{name}.bmp', 'wb').write(bytes(hdr) + body)
    names.append(name)

# 2. the resource script: the Aero one with the Haiku colours; its bitmaps come from here when replaced, else from the Aero folder
col = {}
for l in open(raw + '/colors.txt'):
    k, *v = l.split(); col[k] = tuple(map(int, v))
text, panel = col['text'], col['panel']
disabled = tuple((a + b) // 2 for a, b in zip(text, panel))
rc = open(aero + '/aero.rc', encoding='latin-1').read()

def textcolor(m):
    v = tuple(map(int, m.group(1).split()))
    if v == (0, 0, 0): n = text
    elif v[0] == v[1] == v[2] and 100 <= v[0] <= 200: n = disabled
    else: return m.group(0)
    return 'TextColor = %d %d %d' % n
rc = re.sub(r'TextColor = (\d+ \d+ \d+)', textcolor, rc)
rc = rc.replace('"FillColor = 255 255 255\\r\\n"\n"BorderSize = 0', '"FillColor = %d %d %d\\r\\n"\n"BorderSize = 0' % panel, 1)
def sect(rc, name, old, new):
    i = rc.index('"[%s]' % name)
    j = rc.index(old, i)
    return rc[:j] + new + rc[j + len(old):]
C = lambda k: 'Color = %d %d %d' % col[k]
if 'statusbar' in col:
    rc = rc.replace('FillColor = 48 150 250', 'FillColor = %d %d %d' % col['statusbar'])
    barbg = tuple(int(v * 0.75) for v in panel)
    for n in ('Progress.Bar', 'Progress.BarVert'): rc = sect(rc, n, 'FillColor = 255 255 255', 'FillColor = %d %d %d' % barbg)
    rc = sect(rc, 'Progress', 'BorderColor = 174 174 174', 'BorderColor = %d %d %d' % tuple(int(v * 0.6) for v in panel))
    ms, mst, ls, lst = col['menuseltext'], col['menuseltext'], col['listsel'], col['listseltext']
    for n in ('Menu.BarItem(Hot)', 'Menu.BarItem(Pushed)', 'Menu.PopupItem(Hot)'):
        i = rc.index('"[%s]' % n); j = rc.index('TextColor = ', i); k = rc.index('\\r', j)
        rc = rc[:j] + 'TextColor = %d %d %d' % col['menuseltext'] + rc[k:]
    for n in ('Explorer::ListView.ListItem(Selected)',):
        i = rc.index('"[%s]' % n); j = rc.index('TextColor = ', i); k = rc.index('\\r', j)
        rc = rc[:j] + 'TextColor = %d %d %d' % col['listseltext'] + rc[k:]
    rc = sect(rc, 'Explorer::ListView', 'FillColor = 255 255 255', 'FillColor = %d %d %d' % col['doc'])
rc = rc.replace('FillColor = 244 244 244', 'FillColor = %d %d %d' % panel)
rc = rc.replace('DisplayName = Aero', 'DisplayName = Haiku').replace('ToolTip = Aero Visual Style', 'ToolTip = Haiku Visual Style')
rc = rc.replace('Aero theme definition', 'Haiku theme definition (the Aero one with the controls drawn by Haiku)')
def bitmap(m):
    f = m.group(2)
    return m.group(1) + (f if f[:-4] in names else '../aero.msstyles/' + f) + '"'
rc = re.sub(r'(BITMAP ")(blue_[a-z0-9_]+\.bmp)"', bitmap, rc)
rc = re.sub(r'(@makedep: )(blue_[a-z0-9_]+\.bmp)', lambda m: m.group(1) + (m.group(2) if m.group(2)[:-4] in names else '../aero.msstyles/' + m.group(2)), rc)
open(out + '/haiku.rc', 'w', encoding='latin-1').write(rc)

print('wrote haiku.rc and', len(names), 'bitmaps')
