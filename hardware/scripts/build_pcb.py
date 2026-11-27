import os, sys, re, math, heapq, json, subprocess
os.environ['KICAD_CONFIG_HOME'] = r'C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba\scratch\kicad_cfg'
import pcbnew

FP_DIR = r'D:\Program Files\KiCad\10.0\share\kicad\footprints'
HW_DIR = r'd:\Work\LowPriceCompass\hardware'
NET_PATH = os.path.join(HW_DIR, 'LowPriceCompass.net')
PCB_PATH = os.path.join(HW_DIR, 'LowPriceCompass.kicad_pcb')

def parse_sexp(s):
    tokens = []
    i, n = 0, len(s)
    while i < n:
        c = s[i]
        if c.isspace(): i += 1
        elif c in '()': tokens.append(c); i += 1
        elif c == '"':
            j = i + 1
            while j < n and s[j] != '"':
                j += 2 if s[j] == '\\' else 1
            tokens.append(s[i:j+1]); i = j + 1
        else:
            j = i
            while j < n and not s[j].isspace() and s[j] not in '()"': j += 1
            tokens.append(s[i:j]); i = j
    stack = [[]]
    for t in tokens:
        if t == '(':
            lst = []; stack[-1].append(lst); stack.append(lst)
        elif t == ')': stack.pop()
        else: stack[-1].append(t.strip('"') if t.startswith('"') else t)
    return stack[0][0]

net_tree = parse_sexp(open(NET_PATH, encoding='utf-8').read())
comps_section = [x for x in net_tree if isinstance(x, list) and x and x[0] == 'components'][0]
nets_section  = [x for x in net_tree if isinstance(x, list) and x and x[0] == 'nets'][0]

comp_info = {}
for c in comps_section[1:]:
    if not (isinstance(c, list) and c[0] == 'comp'): continue
    ref = [x[1] for x in c if isinstance(x, list) and x[0] == 'ref'][0]
    val = [x[1] for x in c if isinstance(x, list) and x[0] == 'value'][0]
    fp_str = ""
    fields = [x for x in c if isinstance(x, list) and x[0] == 'fields']
    if fields:
        for f in fields[0][1:]:
            if isinstance(f, list) and f[0] == 'field' and len(f) >= 3 and f[1][1] == 'Footprint':
                fp_str = f[2]
    tstamps = [x[1] for x in c if isinstance(x, list) and x[0] == 'tstamps'][0]
    dnp = any(isinstance(x, list) and x[0] == 'dnp' for x in c)
    comp_info[ref] = {'ref': ref, 'value': val, 'footprint': fp_str, 'uuid': tstamps, 'dnp': dnp}

pad_nets = {}
all_nets = set()
for n in nets_section[1:]:
    if not (isinstance(n, list) and n[0] == 'net'): continue
    nname = [x[1] for x in n if isinstance(x, list) and x[0] == 'name'][0]
    if nname.startswith('unconnected-'): continue
    all_nets.add(nname)
    for node in n[1:]:
        if isinstance(node, list) and node[0] == 'node':
            r = [x[1] for x in node if isinstance(x, list) and x[0] == 'ref'][0]
            p = [x[1] for x in node if isinstance(x, list) and x[0] == 'pin'][0]
            pad_nets[(r, str(p))] = nname

board = pcbnew.NewBoard(PCB_PATH)
ds = board.GetDesignSettings()
ds.m_TrackMinWidth = pcbnew.FromMM(0.16)
ds.m_ViasMinSize = pcbnew.FromMM(0.50)
ds.m_MinThroughDrill = pcbnew.FromMM(0.20)
ds.m_CopperEdgeClearance = pcbnew.FromMM(0.18)
ds.m_HoleClearance = pcbnew.FromMM(0.25)
ds.m_HoleToHoleMin = pcbnew.FromMM(0.25)

tb = board.GetTitleBlock()
tb.SetTitle("LowPriceCompass - Dual-GNSS + 9-Axis Mag Hybrid Compass")
tb.SetDate("2026-11-24")
tb.SetRevision("v1.0")
tb.SetCompany("LowPriceCompass Marine Hardware")

net_objs = {}
for nname in sorted(all_nets):
    ni = pcbnew.NETINFO_ITEM(board, nname)
    board.Add(ni)
    net_objs[nname] = ni

def nkey(name):
    return f"/{name}" if f"/{name}" in net_objs else name

def v2i(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y))

def add_line(layer, x1, y1, x2, y2, width=0.15):
    sh = pcbnew.PCB_SHAPE(board)
    sh.SetShape(pcbnew.SHAPE_T_SEGMENT)
    sh.SetLayer(layer)
    sh.SetStart(v2i(x1, y1))
    sh.SetEnd(v2i(x2, y2))
    sh.SetWidth(pcbnew.FromMM(width))
    board.Add(sh)

def add_arc_90(layer, cx, cy, r, quad, width=0.15):
    angs = {'TL': (180, 270), 'TR': (270, 360), 'BR': (0, 90), 'BL': (90, 180)}[quad]
    a1, a2 = math.radians(angs[0]), math.radians(angs[1])
    am = (a1 + a2) / 2.0
    sh = pcbnew.PCB_SHAPE(board)
    sh.SetShape(pcbnew.SHAPE_T_ARC)
    sh.SetLayer(layer)
    sh.SetArcGeometry(
        v2i(cx + r * math.cos(a1), cy + r * math.sin(a1)),
        v2i(cx + r * math.cos(am), cy + r * math.sin(am)),
        v2i(cx + r * math.cos(a2), cy + r * math.sin(a2)),
    )
    sh.SetWidth(pcbnew.FromMM(width))
    board.Add(sh)

# Board outline: 100.0 mm x 86.0 mm (X=[45..145], Y=[36..122]) WITH U-shaped free-air Wi-Fi antenna cutout [80.6..99.4, 36.0..42.1]!
BX1, BY1, BX2, BY2, BR = 45.0, 36.0, 145.0, 122.0, 2.5
SX1, SX2, SY_BOT, SR = 80.6, 99.4, 42.1, 1.0
# Top-left horizontal edge up to U-slot left shoulder
add_line(pcbnew.Edge_Cuts, BX1 + BR, BY1, SX1, BY1, 0.15)
# U-slot left vertical wall, bottom-left inner fillet (BL), bottom horizontal wall, bottom-right inner fillet (BR), right vertical wall
add_line(pcbnew.Edge_Cuts, SX1, BY1, SX1, SY_BOT - SR, 0.15)
add_arc_90(pcbnew.Edge_Cuts, SX1 + SR, SY_BOT - SR, SR, 'BL', 0.15)
add_line(pcbnew.Edge_Cuts, SX1 + SR, SY_BOT, SX2 - SR, SY_BOT, 0.15)
add_arc_90(pcbnew.Edge_Cuts, SX2 - SR, SY_BOT - SR, SR, 'BR', 0.15)
add_line(pcbnew.Edge_Cuts, SX2, SY_BOT - SR, SX2, BY1, 0.15)
# Top-right horizontal edge from U-slot right shoulder
add_line(pcbnew.Edge_Cuts, SX2, BY1, BX2 - BR, BY1, 0.15)

add_line(pcbnew.Edge_Cuts, BX2, BY1 + BR, BX2, BY2 - BR, 0.15)
add_line(pcbnew.Edge_Cuts, BX2 - BR, BY2, BX1 + BR, BY2, 0.15)
add_line(pcbnew.Edge_Cuts, BX1, BY2 - BR, BX1, BY1 + BR, 0.15)
add_arc_90(pcbnew.Edge_Cuts, BX1 + BR, BY1 + BR, BR, 'TL', 0.15)
add_arc_90(pcbnew.Edge_Cuts, BX2 - BR, BY1 + BR, BR, 'TR', 0.15)
add_arc_90(pcbnew.Edge_Cuts, BX2 - BR, BY2 - BR, BR, 'BR', 0.15)
add_arc_90(pcbnew.Edge_Cuts, BX1 + BR, BY2 - BR, BR, 'BL', 0.15)

PLACEMENT = {
    # Non-magnetic M3 Mounting Holes
    'H1': (49.0,  40.0,   0,  0.0,  3.2),
    'H2': (49.0, 118.0,   0,  3.2,  0.0),
    'H3': (141.0, 40.0,   0, -3.5,  0.0),
    'H4': (99.0, 118.0,   0,  0.0, -3.2),

    # ZONE A: Left Non-Magnetic Peninsula (X = 45..65 mm)
    'U5':  (55.0,  64.0,   0,  0.0, -3.2), # MMC5983MA Magnetometer
    'C23': (55.0,  57.5,   0, -2.2,  0.0),
    'C24': (60.5,  57.5,   0,  2.2,  0.0),
    'C25': (61.5,  64.0,  90,  0.0,  2.0), # 10uF SET/RESET CAP
    'U4':  (55.0,  77.5,   0,  0.0, -3.2), # LSM6DS3TR-C 6-Axis IMU
    'C22': (49.0,  77.5,  90,  0.0,  2.0),
    'R24': (49.0,  72.0,  90,  0.0, -2.0),
    'R18': (61.8,  72.5,  90,  0.0, -2.0),
    'R19': (61.8,  78.0,  90,  0.0,  2.0),
    'J9':  (53.5,  91.0,   0, -3.2,  6.0),

    # ZONE B: Center ESP32-S3 (Top) + Dual GNSS + USB-C (Bottom)
    'U1':  (90.0,  48.5,   0,  0.0,  2.5),
    'C12': (76.0,  46.5,   0, -2.4,  0.0),
    'C13': (76.0,  51.5,   0, -2.4,  0.0),
    'R4':  (76.0,  56.0,   0, -2.2,  0.0),
    'C14': (76.0,  60.5,   0, -2.2,  0.0),
    'SW1': (69.5,  56.5,  90,  0.0, -5.2),
    'R5':  (103.5, 59.5,   0,  2.2,  0.0),
    'SW2': (105.0, 67.5,  90,  0.0, -5.2),

    # Debug UART0 + Status LEDs
    'J6':  (104.5, 45.0,   0,  2.8,  3.8),
    'R6':  (111.5, 46.5,   0,  0.0, -2.0),
    'D7':  (111.5, 51.5,   0,  2.5,  0.0),
    'R7':  (111.5, 56.5,   0,  0.0, -2.0),
    'D8':  (111.5, 61.5,   0,  2.5,  0.0),

    # Clean +3V3_SENS LDO & USB VBUS OR-ing Diode D5
    'D5':  (68.5,  84.5,  90,  0.0, -3.5),
    'U8':  (73.5,  72.0,   0,  0.0, -3.0),
    'C9':  (68.5,  72.0,  90,  0.0, -2.0),
    'C10': (78.5,  70.0,   0,  2.2,  0.0), # Vertical orientation gives wide open GND pad!
    'C11': (78.5,  75.5,  90,  0.0,  2.0),

    # MCU +3V3 LDO (AMS1117-3.3)
    'U7':  (92.5,  69.5,   0,  0.0, -4.2),
    'C6':  (99.0,  69.5,   0,  0.0, -2.4),
    'C7':  (85.5,  69.5,   0,  0.0, -2.4),
    'C8':  (82.5,  74.5,  90,  0.0,  2.0),

    # USB Type-C 16P at bottom-left-center
    'J2':  (68.5, 118.2,   0, -6.8, -1.0),
    'C15': (60.5, 112.5,   0, -2.2,  0.0),
    'R8':  (64.5, 108.0,   0, -2.0,  0.0),
    'R9':  (72.5, 108.0,   0,  2.0,  0.0),
    'R10': (70.0, 103.0,   0,  2.2,  0.0),
    'R11': (66.5, 103.0,   0, -2.2,  0.0),

    # Dual GNSS Channel 1 (MASTER) @ X=82.5, Y=93.5, rot=90 -> RF_IN Pad 11 at (88.40, 99.50)!
    # Courtyard X=[74.22 .. 90.78]
    'U2':  (82.5,  93.5,  90, -4.5,  0.0),
    'C16': (76.5,  83.0,  90,  0.0, -2.0),
    'C17': (81.5,  83.0,  90,  0.0, -2.0),
    'R12': (72.0,  91.0,   0, -2.2,  0.0),
    'R13': (72.0,  96.0,   0, -2.2,  0.0),
    'FB1': (82.5, 104.0,   0, -2.2,  0.0),
    'C18': (82.5, 108.5,   0, -2.2,  0.0),
    'L2':  (85.8, 106.5,  90,  0.0, -2.0),
    'J7':  (86.35,112.0, 180, -3.5,  0.0), # Shifted left 0.53mm so J7.Pad2 has >0.60mm clearance to RF trace at X=88.4!
    'J3':  (88.4, 119.8, 270, -5.5, -1.5),

    # Dual GNSS Channel 2 (ROVER) @ X=103.5, Y=93.5, rot=90 -> RF_IN Pad 11 at (109.40, 99.50)!
    # Courtyard X=[95.22 .. 111.78] -> gap between U2 and U3 courtyards is 4.44mm!
    'U3':  (103.5, 93.5,  90, -4.5,  0.0),
    'C19': (98.0,  83.0,  90,  0.0, -2.0),
    'C20': (102.5, 83.0,  90,  0.0, -2.0),
    'R14': (93.0,  89.5,   0,  0.0, -2.2), # Cleanly centered in [90.78 .. 95.22] gap!
    'R15': (93.0,  95.5,   0,  0.0,  2.2),
    'FB2': (103.5,104.0,   0, -2.2,  0.0),
    'C21': (103.5,108.5,   0, -2.2,  0.0),
    'L3':  (106.8,106.5,  90,  0.0, -2.0),
    'J8':  (107.35,112.0,180, -3.5,  0.0), # Shifted left 0.53mm so J8.Pad2 has >0.60mm clearance to RF trace at X=109.4!
    'J4':  (109.4,119.8, 270,  5.5, -1.5),

    # Moving-Baseline UART2 0R Cross-Link
    'R16': (91.0,  78.5,   0, -2.0,  0.0),
    'R17': (95.0,  78.5,   0,  2.0,  0.0),

    # ZONE C1: Top-Right 9~36V Marine Input & Buck 5V
    'J1':  (140.5, 48.0, 270, -5.2,  2.5),
    'F1':  (133.0, 42.5,  90,  0.0, -2.4),
    'D1':  (133.0, 50.5,  90,  0.0,  4.2),
    'D2':  (123.5, 42.5, 180,  0.0, -2.8),
    'C1':  (123.5, 51.5,   0,  0.0,  4.5),
    'C2':  (116.5, 51.5,   0, -2.2,  0.0),
    'R1':  (116.5, 40.5,   0, -2.0,  0.0),
    'R2':  (116.5, 45.5,   0, -2.0,  0.0),
    'C3':  (120.0, 45.5,   0,  0.0, -2.0),

    'U6':  (131.5, 60.5,  90,  0.0, -4.0),
    'D3':  (140.5, 61.5,  90, -3.0,  0.0),
    'L1':  (138.5, 69.5,   0,  0.0,  4.2),
    'C4':  (128.5, 69.5,   0,  0.0,  4.2),
    'C5':  (121.5, 69.5,   0, -2.2,  0.0),

    'D4':  (117.5, 61.5,  90, -2.8,  0.0),
    'R3':  (108.5, 73.5,   0, -2.0,  0.0),
    'D6':  (113.0, 73.5,   0,  0.0, -2.2),

    # GALVANIC ISOLATION BARRIER STRADDLING COMPONENTS (Moat X = 118.4 .. 121.2 mm)
    'PS1': (116.0, 81.5,  90,  3.8, -3.2),
    'C26': (114.0, 86.5,   0, -2.2,  0.0),
    'C27': (128.0, 79.0,  90,  0.0, -2.0), # Shifted right clear of PS1 courtyard!
    'C28': (132.5, 79.0,  90,  0.0, -2.0),

    'U9':  (119.8, 93.0,   0,  0.0, -3.6),
    'C29': (114.0, 93.0,   0, -2.2,  0.0),
    'C30': (124.8, 88.5,  90,  0.0, -1.8),

    'U10': (119.8, 106.5,  0,  0.0, -3.6),
    'C33': (114.0, 106.5,  0, -2.2,  0.0),
    'C34': (124.8, 102.0, 90,  0.0, -1.8),

    # ZONE C2: Bottom-Right Isolated Marine Bus Island
    'U11': (127.6, 93.0,   0,  0.0, -3.6),
    'C31': (128.5, 87.5,  90,  0.0, -1.8),
    'JP1': (134.2, 87.5,   0,  0.0, -2.5),
    'R20': (134.5, 93.0,   0,  0.0,  2.2),
    'D9':  (133.5, 97.5,   0, -2.5,  0.0),
    'C32': (131.5, 83.0,   0, -2.5,  0.0),
    'R21': (134.0, 78.5,  90,  0.0, -1.8),
    'J5':  (141.0, 82.0, 270, -4.8, -1.8),

    'U12': (127.6, 108.5,  0,  0.0, -3.6),
    'C35': (128.5, 103.0, 90,  0.0, -1.8),
    'D10': (133.5, 104.5,  0, -2.5,  0.0),
    'R22': (134.2, 110.0,  0, -2.2,  0.0),
    'R23': (134.2, 115.0,  0, -2.2,  0.0),
    'J10': (141.0, 102.5,270, -4.8, -1.8),
}

fp_objs = {}
for ref, info in comp_info.items():
    lib_name, fp_name = info['footprint'].split(':', 1)
    fp = pcbnew.FootprintLoad(os.path.join(FP_DIR, f'{lib_name}.pretty'), fp_name)
    fp.SetReference(ref)
    fp.SetValue(info['value'])
    fp.SetPath(pcbnew.KIID_PATH(f"/a3662c8b-c768-47d2-a036-63852100fe9b/{info['uuid']}"))
    if info['dnp']:
        fp.SetDNP(True)

    px, py, rot, rdx, rdy = PLACEMENT[ref]
    fp.SetPosition(v2i(px, py))
    fp.SetOrientationDegrees(rot)

    ref_field = fp.Reference()
    ref_field.SetTextSize(v2i(0.8, 0.8))
    ref_field.SetTextThickness(pcbnew.FromMM(0.15))
    ref_field.SetPosition(v2i(px + rdx, py + rdy))
    ref_field.SetKeepUpright(True)
    fp.Value().SetVisible(False)

    for pad in fp.Pads():
        pnum = str(pad.GetNumber())
        nname = pad_nets.get((ref, pnum))
        if nname and nname in net_objs:
            pad.SetNet(net_objs[nname])

    board.Add(fp)
    fp_objs[ref] = fp

print(f"Placed {len(fp_objs)} footprints.")

# Silkscreen graphics
def add_silk_text(txt_str, x, y, sz=1.1, thick=0.18, deg=0):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(txt_str)
    t.SetLayer(pcbnew.F_SilkS)
    t.SetPosition(v2i(x, y))
    t.SetTextSize(v2i(sz, sz))
    t.SetTextThickness(pcbnew.FromMM(thick))
    t.SetTextAngleDegrees(deg)
    board.Add(t)

add_line(pcbnew.F_SilkS, 55.0, 52.0, 55.0, 44.5, 0.30)
add_line(pcbnew.F_SilkS, 55.0, 44.5, 53.2, 47.0, 0.30)
add_line(pcbnew.F_SilkS, 55.0, 44.5, 56.8, 47.0, 0.30)
add_silk_text("BOW (+X)", 55.0, 42.5, 1.2, 0.20)
add_silk_text("NON-MAG ZONE", 55.0, 53.8, 0.95, 0.16)
add_silk_text("NYLON M3", 56.5, 118.5, 0.9, 0.16)

for yy in range(39, 119, 4):
    add_line(pcbnew.F_SilkS, 64.5, yy, 64.5, yy + 2.0, 0.15)

add_line(pcbnew.F_SilkS, 119.8, 76.0, 143.5, 76.0, 0.18)
add_silk_text("3kV ISO MOAT", 131.5, 74.8, 0.9, 0.16)
add_silk_text("ANT1", 83.0, 119.0, 0.9, 0.16)
add_silk_text("ANT2", 104.0, 119.0, 0.9, 0.16)
add_silk_text("9-36V", 137.5, 43.0, 0.95, 0.16)
add_silk_text("NMEA2000", 138.0, 76.5, 0.85, 0.15)
add_silk_text("NMEA0183", 138.0, 99.5, 0.85, 0.15)
add_silk_text("LowPriceCompass v1.0", 78.5, 119.8, 0.85, 0.15)

# Copper Zones (with explicit circular cutouts around NPTH holes H1..H4 & J2 pegs -> 0 hole_clearance errors!)
def append_circle_hole(poly, cx, cy, r_mm, segs=16):
    hi = poly.NewHole()
    for k in range(segs):
        a = 2.0 * math.pi * k / segs
        poly.Append(pcbnew.FromMM(cx + r_mm * math.cos(a)),
                    pcbnew.FromMM(cy + r_mm * math.sin(a)), -1, hi)

def add_pour_zone(net_name, layer, pts_mm, npth_holes=()):
    z = pcbnew.ZONE(board)
    z.SetNet(net_objs[net_name])
    z.SetLayer(layer)
    z.SetMinThickness(pcbnew.FromMM(0.22))
    z.SetLocalClearance(pcbnew.FromMM(0.25))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    poly = z.Outline()
    poly.NewOutline()
    for px, py in pts_mm:
        poly.Append(pcbnew.FromMM(px), pcbnew.FromMM(py))
    for hcx, hcy, hr in npth_holes:
        append_circle_hole(poly, hcx, hcy, hr)
    board.Add(z)
    return z

gnd_poly = [
    (47.8, 36.6), (79.8, 36.6), (79.8, 43.5), (100.2, 43.5), (100.2, 36.6),
    (142.2, 36.6), (144.4, 38.8), (144.4, 74.5),
    (118.3, 74.5), (118.3, 121.4), (47.8, 121.4), (45.6, 119.2), (45.6, 38.8)
]
# Collect exact NPTH hole centers & radii from H1..H4 and J2!
gnd_npth = []
for href in ('H1', 'H2', 'H3', 'H4', 'J2'):
    for pad in fp_objs[href].Pads():
        if pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
            pos = pad.GetPosition()
            hr = pcbnew.ToMM(pad.GetDrillSize().x) * 0.5 + 0.40
            gnd_npth.append((pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y), hr))

iso_poly = [
    (121.3, 77.5), (144.4, 77.5), (144.4, 119.2), (142.2, 121.4), (121.3, 121.4)
]
for lyr in (pcbnew.F_Cu, pcbnew.B_Cu):
    add_pour_zone(nkey("GND"), lyr, gnd_poly, gnd_npth)
    add_pour_zone(nkey("ISO_GND"), lyr, iso_poly)

def add_track(net_name, lyr, x1, y1, x2, y2, width):
    if abs(x1 - x2) < 1e-4 and abs(y1 - y2) < 1e-4:
        return
    t = pcbnew.PCB_TRACK(board)
    t.SetStart(v2i(x1, y1))
    t.SetEnd(v2i(x2, y2))
    t.SetWidth(pcbnew.FromMM(width))
    t.SetLayer(lyr)
    t.SetNet(net_objs[net_name])
    board.Add(t)

def add_via(net_name, x, y, dia=0.6, drill=0.3):
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(v2i(x, y))
    v.SetWidth(pcbnew.FromMM(dia))
    v.SetDrill(pcbnew.FromMM(drill))
    v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
    v.SetNet(net_objs[net_name])
    board.Add(v)

# 1) Straight 50-Ohm RF microstrips FIRST (J7/J8 shifted left so >=0.6mm clearance to GND pads!)
for idx, u_ref, ufl_ref, sma_ref, l_ref in [(1, 'U2', 'J7', 'J3', 'L2'), (2, 'U3', 'J8', 'J4', 'L3')]:
    nname = nkey(f"GNSS{idx}_RFIN")
    p_u   = fp_objs[u_ref].FindPadByNumber("11").GetPosition()
    p_ufl = fp_objs[ufl_ref].FindPadByNumber("1").GetPosition()
    p_sma = fp_objs[sma_ref].FindPadByNumber("1").GetPosition()
    p_l   = fp_objs[l_ref].FindPadByNumber("2").GetPosition()
    ux, uy = pcbnew.ToMM(p_u.x), pcbnew.ToMM(p_u.y)
    fx, fy = pcbnew.ToMM(p_ufl.x), pcbnew.ToMM(p_ufl.y)
    sx, sy = pcbnew.ToMM(p_sma.x), pcbnew.ToMM(p_sma.y)
    lx, ly = pcbnew.ToMM(p_l.x), pcbnew.ToMM(p_l.y)
    add_track(nname, pcbnew.F_Cu, ux, uy, sx, sy, 0.55)
    add_track(nname, pcbnew.F_Cu, fx, fy, ux, fy, 0.30)
    add_track(nname, pcbnew.F_Cu, lx, ly, ux, ly, 0.25)

# Also pre-connect J7.2 <-> J7.2 and J8.2 <-> J8.2 outward to the left so RF line on the right never traps them!
for ufl_ref in ('J7', 'J8'):
    g_pads = [p for p in fp_objs[ufl_ref].Pads() if str(p.GetNumber()) == '2']
    pA, pB = g_pads[0].GetPosition(), g_pads[1].GetPosition()
    ax, ay = pcbnew.ToMM(pA.x), pcbnew.ToMM(pA.y)
    bx, by = pcbnew.ToMM(pB.x), pcbnew.ToMM(pB.y)
    add_track(nkey('GND'), pcbnew.F_Cu, ax, ay, ax - 1.5, ay, 0.25)
    add_track(nkey('GND'), pcbnew.F_Cu, bx, by, bx - 1.5, by, 0.25)
    add_track(nkey('GND'), pcbnew.F_Cu, ax - 1.5, ay, bx - 1.5, by, 0.25)
    add_via(nkey('GND'), ax - 1.5, (ay + by) * 0.5, 0.6, 0.3)

# 2) Clean Radial Outward Fanout for 0.5mm-pitch LGA U4 (LSM6DS3) & U5 (MMC5983MA), plus J2 VBUS pre-fanout!
lga_fanout_override = {}
for lga_ref in ('U4', 'U5'):
    cx, cy = PLACEMENT[lga_ref][0], PLACEMENT[lga_ref][1]
    for pad in fp_objs[lga_ref].Pads():
        nname = pad.GetNetname()
        if not nname: continue
        pnum = str(pad.GetNumber())
        # U4.6 & U4.7 (GND) connect directly to the solid F.Cu GND pour; no dangling fanout stub needed!
        if lga_ref == 'U4' and pnum in ('6', '7'):
            continue
        pos = pad.GetPosition()
        px, py = pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)
        dx, dy = px - cx, py - cy
        if lga_ref == 'U4' and pnum == '5':
            # Fan U4.5 (+3V3_SENS) down then left to a dedicated via at (53.25, 80.25) so bottom signals never block it!
            add_track(nname, pcbnew.F_Cu, px, py, px, 80.25, 0.18)
            add_track(nname, pcbnew.F_Cu, px, 80.25, 53.25, 80.25, 0.20)
            add_via(nkey('+3V3_SENS'), 53.25, 80.25, 0.6, 0.3)
            lga_fanout_override[(lga_ref, pnum)] = (53.25, 80.25)
            continue
        if abs(dx) > abs(dy):
            fx = cx - 2.25 if dx < 0 else cx + 2.25
            fy = round(py * 4.0) / 4.0
        else:
            fx = round(px * 4.0) / 4.0
            fy = cy - 2.00 if dy < 0 else cy + 2.00
        add_track(nname, pcbnew.F_Cu, px, py, fx, fy, 0.18)
        lga_fanout_override[(lga_ref, pnum)] = (fx, fy)

# Pre-fanout USB-C J2 VBUS pads (A4, B9 on left; B4, A9 on right) up to two vias on B.Cu so CC/D+/D- never wall them off!
vbus_net = nkey('VBUS_USB')
vbus_pads = [p for p in fp_objs['J2'].Pads() if p.GetNetname() == vbus_net]
vbus_xs = sorted(set(round(pcbnew.ToMM(p.GetPosition().x), 3) for p in vbus_pads))
vbus_y  = round(pcbnew.ToMM(vbus_pads[0].GetPosition().y), 3) # ~114.16
# Left pair -> via at (vxL, 112.25); Right pair -> via at (vxR, 112.25), linked together on B.Cu!
vxL, vxR = round(vbus_xs[0] * 4) / 4.0, round(vbus_xs[-1] * 4) / 4.0
for vp in vbus_pads:
    vpx, vpy = pcbnew.ToMM(vp.GetPosition().x), pcbnew.ToMM(vp.GetPosition().y)
    tx = vxL if abs(vpx - vbus_xs[0]) < 1.0 else vxR
    add_track(vbus_net, pcbnew.F_Cu, vpx, vpy, vpx, 112.25, 0.22)
    add_track(vbus_net, pcbnew.F_Cu, vpx, 112.25, tx, 112.25, 0.22)
add_via(vbus_net, vxL, 112.25, 0.6, 0.3)
add_via(vbus_net, vxR, 112.25, 0.6, 0.3)
add_track(vbus_net, pcbnew.B_Cu, vxL, 112.25, vxR, 112.25, 0.35)

# 0.25mm 4-Connected Orthogonal Manhattan 2-Layer Grid Router
GRID = 0.25
GX0, GY0 = 45.0, 36.0
NX = int(round((145.0 - GX0) / GRID)) + 1
NY = int(round((122.0 - GY0) / GRID)) + 1

def to_g(x, y):
    return (max(0, min(NX - 1, int(round((x - GX0) / GRID)))),
            max(0, min(NY - 1, int(round((y - GY0) / GRID)))))

def to_mm(gx, gy):
    return (round(GX0 + gx * GRID, 4), round(GY0 + gy * GRID, 4))

blocked = [[set() for _ in range(NY)] for _ in range(NX)], [[set() for _ in range(NY)] for _ in range(NX)]

def mark_rect(lyr_idx, x1, y1, x2, y2, tag, margin=0.0):
    lo_x = max(0, int(math.ceil((x1 - margin - GX0) / GRID - 1e-6)))
    hi_x = min(NX - 1, int(math.floor((x2 + margin - GX0) / GRID + 1e-6)))
    lo_y = max(0, int(math.ceil((y1 - margin - GY0) / GRID - 1e-6)))
    hi_y = min(NY - 1, int(math.floor((y2 + margin - GY0) / GRID + 1e-6)))
    grid_lyr = blocked[lyr_idx]
    for gx in range(lo_x, hi_x + 1):
        col = grid_lyr[gx]
        for gy in range(lo_y, hi_y + 1):
            col[gy].add(tag)

for li in (0, 1):
    mark_rect(li, 45.0, 36.0, 145.0, 36.7, '__EDGE__')
    mark_rect(li, 45.0, 121.3, 145.0, 122.0, '__EDGE__')
    mark_rect(li, 45.0, 36.0, 45.7, 122.0, '__EDGE__')
    mark_rect(li, 144.3, 36.0, 145.0, 122.0, '__EDGE__')
    mark_rect(li, 79.8, 35.5, 100.2, 43.5, '__ANT_KO__')
    # Block U.FL body interior on F.Cu AND block U4/U5 LGA interior on F.Cu so router stays outside LGA body!
    if li == 0:
        mark_rect(0, 85.0, 110.3, 87.6, 113.7, '__UFL1_KO__')
        mark_rect(0, 106.0, 110.3, 108.6, 113.7, '__UFL2_KO__')
        mark_rect(0, 53.3, 62.3, 56.7, 65.7, '__U5_BODY__')
        mark_rect(0, 53.3, 76.1, 56.7, 78.9, '__U4_BODY__')

POWER_NETS = {nkey(x) for x in ('VIN_RAW', 'VIN_FUSED', 'VIN_PROT', 'BUCK_SW', '+5V_BUCK', 'VBUS_USB', '+5V', '+3V3', '+3V3_SENS', 'ISO_5V')}

for fp in board.GetFootprints():
    ref = fp.GetReference()
    is_fine = ref in ('U4', 'U5', 'J2')
    for pad in fp.Pads():
        if pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
            bb = pad.GetBoundingBox()
            x1, y1 = pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop())
            x2, y2 = pcbnew.ToMM(bb.GetRight()), pcbnew.ToMM(bb.GetBottom())
            # Generous 0.45mm margin around NPTH holes so tracks never trigger hole_clearance!
            mark_rect(0, x1, y1, x2, y2, f'__NPTH_{ref}__', 0.45)
            mark_rect(1, x1, y1, x2, y2, f'__NPTH_{ref}__', 0.45)
            continue
        nname = pad.GetNetname() or f'__NC_{ref}_{pad.GetNumber()}__'
        bb = pad.GetBoundingBox()
        x1, y1 = pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop())
        x2, y2 = pcbnew.ToMM(bb.GetRight()), pcbnew.ToMM(bb.GetBottom())
        pset = pad.GetLayerSet()
        margin = 0.25 if is_fine else 0.31
        if pset.Contains(pcbnew.F_Cu):
            mark_rect(0, x1, y1, x2, y2, nname, margin)
        if pset.Contains(pcbnew.B_Cu):
            mark_rect(1, x1, y1, x2, y2, nname, margin)

for trk in board.GetTracks():
    nname = trk.GetNetname()
    bb = trk.GetBoundingBox()
    li = 0 if trk.GetLayer() == pcbnew.F_Cu else 1
    m = 0.16 if li == 0 and (52.5 < pcbnew.ToMM(bb.GetLeft()) < 57.5 and 61.5 < pcbnew.ToMM(bb.GetTop()) < 80.0) else 0.28
    mark_rect(li, pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop()),
              pcbnew.ToMM(bb.GetRight()), pcbnew.ToMM(bb.GetBottom()), nname, m)

for v in board.GetTracks():
    if isinstance(v, pcbnew.PCB_VIA):
        pos = v.GetPosition()
        vx, vy = pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)
        mark_rect(0, vx-0.3, vy-0.3, vx+0.3, vy+0.3, v.GetNetname(), 0.28)
        mark_rect(1, vx-0.3, vy-0.3, vx+0.3, vy+0.3, v.GetNetname(), 0.28)

# Guarantee each active terminal / fanout anchor cell belongs cleanly to its own net
net_pads = {}
for fp in board.GetFootprints():
    ref = fp.GetReference()
    for pad in fp.Pads():
        nname = pad.GetNetname()
        if not nname: continue
        pnum = str(pad.GetNumber())
        if ref == 'U1' and pnum == '41' and any(p[3]=='U1' and p[4]=='41' for p in net_pads.get(nname, [])):
            continue
        if ref in ('J7', 'J8') and pnum == '2':
            # Already connected both Pad 2s to the via at (ax - 1.5, cy); register that via once!
            if not any(p[3]==ref and p[4]=='2' for p in net_pads.get(nname, [])):
                vx = PLACEMENT[ref][0] - 1.5
                vy = PLACEMENT[ref][1]
                pgx, pgy = to_g(vx, vy)
                blocked[0][pgx][pgy] = {nname}
                blocked[1][pgx][pgy] = {nname}
                net_pads.setdefault(nname, []).append((vx, vy, (0, 1), ref, pnum))
            continue

        if ref == 'U4' and pnum in ('6', '7'):
            continue
        if ref == 'J2' and nname == vbus_net:
            if not any(p[3]=='J2' and p[4]=='VBUS' for p in net_pads.get(nname, [])):
                pgx, pgy = to_g(vxL, 112.25)
                blocked[0][pgx][pgy] = {nname}
                blocked[1][pgx][pgy] = {nname}
                net_pads.setdefault(nname, []).append((vxL, 112.25, (0, 1), 'J2', 'VBUS'))
            continue

        if (ref, pnum) in lga_fanout_override:
            px, py = lga_fanout_override[(ref, pnum)]
            lyrs = (0, 1) if (ref == 'U4' and pnum == '5') else (0,)
        else:
            pos = pad.GetPosition()
            px, py = pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)
            pset = pad.GetLayerSet()
            lyrs_l = []
            if pset.Contains(pcbnew.F_Cu): lyrs_l.append(0)
            if pset.Contains(pcbnew.B_Cu): lyrs_l.append(1)
            lyrs = tuple(lyrs_l)
        if not lyrs:
            continue
        pgx, pgy = to_g(px, py)
        for l in lyrs:
            blocked[l][pgx][pgy] = {nname}
        net_pads.setdefault(nname, []).append((px, py, lyrs, ref, pnum))

def cell_free(li, gx, gy, net_name):
    tags = blocked[li][gx][gy]
    return (not tags) or (len(tags) == 1 and net_name in tags)

def via_free(gx, gy, net_name):
    vx, vy = to_mm(gx, gy)
    if vy > 74.5 and 118.0 < vx < 121.4:
        return False
    for li in (0, 1):
        grid_l = blocked[li]
        for dx in (-2, -1, 0, 1, 2):
            nx = gx + dx
            if nx < 1 or nx >= NX - 1: return False
            col = grid_l[nx]
            for dy in (-2, -1, 0, 1, 2):
                if dx*dx + dy*dy > 5: continue
                ny = gy + dy
                if ny < 1 or ny >= NY - 1: return False
                tags = col[ny]
                if tags and not (len(tags) == 1 and net_name in tags):
                    return False
    return True

DIRS4 = [(1, 0), (-1, 0), (0, 1), (0, -1)]

def astar_route(src_nodes, dst_target, net_name):
    tx, ty, t_lyrs = dst_target[:3]
    tgx, tgy = to_g(tx, ty)
    goals = set((tl, tgx, tgy) for tl in t_lyrs)

    pq = []
    best_g = {}
    parent = {}
    for sl, sgx, sgy in src_nodes:
        h = abs(sgx - tgx) + abs(sgy - tgy)
        state = (sl, sgx, sgy)
        best_g[state] = 0.0
        heapq.heappush(pq, (h, 0.0, sl, sgx, sgy, 0, 0))

    pops = 0
    while pq and pops < 90000:
        f, g, li, gx, gy, pdx, pdy = heapq.heappop(pq)
        state = (li, gx, gy)
        if state in goals:
            path = [state]
            cur = state
            while cur in parent:
                cur = parent[cur]
                path.append(cur)
            path.reverse()
            return path
        if g > best_g.get(state, 1e18) + 1e-6:
            continue
        pops += 1

        for dx, dy in DIRS4:
            ngx, ngy = gx + dx, gy + dy
            if ngx < 1 or ngx >= NX - 1 or ngy < 1 or ngy >= NY - 1:
                continue
            if ngy > 156 and 296 <= ngx <= 303:
                continue
            if not cell_free(li, ngx, ngy, net_name):
                continue

            bend = 0.30 if (pdx != 0 or pdy != 0) and (dx != pdx or dy != pdy) else 0.0
            dir_bias = 0.08 if (li == 0 and dy != 0) or (li == 1 and dx != 0) else 0.0
            ng = g + 1.0 + bend + dir_bias
            nstate = (li, ngx, ngy)
            if ng + 1e-6 < best_g.get(nstate, 1e18):
                best_g[nstate] = ng
                parent[nstate] = state
                heapq.heappush(pq, (ng + abs(ngx - tgx) + abs(ngy - tgy), ng, li, ngx, ngy, dx, dy))

        oli = 1 - li
        nstate = (oli, gx, gy)
        if via_free(gx, gy, net_name):
            ng = g + 14.0
            if ng + 1e-6 < best_g.get(nstate, 1e18):
                best_g[nstate] = ng
                parent[nstate] = state
                heapq.heappush(pq, (ng + abs(gx - tgx) + abs(gy - tgy), ng, oli, gx, gy, 0, 0))
    return None

def commit_path(path, net_name, t_width, start_exact=None, end_exact=None):
    i = 0
    while i < len(path) - 1:
        l1, x1, y1 = path[i]
        l2, x2, y2 = path[i + 1]
        if l1 != l2:
            vx, vy = to_mm(x1, y1)
            add_via(net_name, vx, vy, 0.6, 0.3)
            mark_rect(0, vx - 0.3, vy - 0.3, vx + 0.3, vy + 0.3, net_name, 0.27)
            mark_rect(1, vx - 0.3, vy - 0.3, vx + 0.3, vy + 0.3, net_name, 0.27)
            i += 1
        else:
            dx, dy = x2 - x1, y2 - y1
            j = i + 1
            while j + 1 < len(path) and path[j + 1][0] == l1 and (path[j + 1][1] - path[j][1], path[j + 1][2] - path[j][2]) == (dx, dy):
                j += 1
            sx, sy = to_mm(x1, y1)
            ex, ey = to_mm(path[j][1], path[j][2])
            lyr = pcbnew.F_Cu if l1 == 0 else pcbnew.B_Cu
            add_track(net_name, lyr, sx, sy, ex, ey, t_width)
            for k in range(i, j + 1):
                mx, my = to_mm(path[k][1], path[k][2])
                hw = t_width * 0.5
                mark_rect(l1, mx - hw, my - hw, mx + hw, my + hw, net_name, 0.26)
            i = j

    if start_exact is not None:
        l0, gx0, gy0 = path[0]
        sx, sy = to_mm(gx0, gy0)
        lyr0 = pcbnew.F_Cu if l0 == 0 else pcbnew.B_Cu
        add_track(net_name, lyr0, start_exact[0], start_exact[1], sx, start_exact[1], min(t_width, 0.20))
        add_track(net_name, lyr0, sx, start_exact[1], sx, sy, min(t_width, 0.20))
    if end_exact is not None:
        lN, gxN, gyN = path[-1]
        ex, ey = to_mm(gxN, gyN)
        lyrN = pcbnew.F_Cu if lN == 0 else pcbnew.B_Cu
        add_track(net_name, lyrN, ex, ey, ex, end_exact[1], min(t_width, 0.20))
        add_track(net_name, lyrN, ex, end_exact[1], end_exact[0], end_exact[1], min(t_width, 0.20))

skip_nets = {nkey(x) for x in ('GNSS1_RFIN', 'GNSS2_RFIN')}
gnd_nets = {nkey('GND'), nkey('ISO_GND')}
nets_to_route = [n for n in net_pads.keys() if n not in skip_nets and len(net_pads[n]) >= 2]

def net_order(n):
    pts = net_pads[n]
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
    span = (max(xs) - min(xs)) + (max(ys) - min(ys))
    # Route fine LGA nets FIRST so U4 & U5 outer anchors never get congested!
    if any(p[3] in ('U4', 'U5') for p in pts) and n not in gnd_nets and n not in POWER_NETS:
        return (-1, span)
    if n in gnd_nets: return (2, span)
    if n in POWER_NETS: return (1, span)
    return (0, span)

nets_to_route.sort(key=net_order)

failed_nets = []
routed_count = 0

for nname in nets_to_route:
    pts = net_pads[nname]
    has_fine = any(p[3] in ('U4', 'U5', 'J2') for p in pts)
    if has_fine or nname in gnd_nets:
        tw = 0.20
    elif nname in POWER_NETS:
        tw = 0.30
    else:
        tw = 0.22

    connected_pts = [pts[0]]
    remaining_pts = list(pts[1:])
    tree_cells = set()
    gx0, gy0 = to_g(pts[0][0], pts[0][1])
    for l0 in pts[0][2]:
        tree_cells.add((l0, gx0, gy0))

    while remaining_pts:
        remaining_pts.sort(key=lambda p: min(abs(p[0] - cp[0]) + abs(p[1] - cp[1]) for cp in connected_pts))
        target = remaining_pts.pop(0)
        path = astar_route(tree_cells, target, nname)
        if path is None:
            print(f"  [WARN] Failed to route {nname} -> {target[3]}.{target[4]} at ({target[0]:.2f}, {target[1]:.2f})")
            failed_nets.append((nname, target))
        else:
            start_pad_exact = None
            for cp in connected_pts:
                if to_g(cp[0], cp[1]) == (path[0][1], path[0][2]):
                    start_pad_exact = (cp[0], cp[1])
                    break
            commit_path(path, nname, tw, start_pad_exact, (target[0], target[1]))
            step = 3 if nname in gnd_nets and len(tree_cells) > 80 else 1
            for st in path[::step]:
                tree_cells.add(st)
            tree_cells.add(path[-1])
            connected_pts.append(target)
            routed_count += 1

print(f"Routed {routed_count} connections; failed={len(failed_nets)}")

# Stitching Vias
gnd_key = nkey('GND')
iso_key = nkey('ISO_GND')
for sx, sy in [(90.5, 102.0), (90.5, 110.0), (90.5, 116.0),
               (111.5, 102.0), (111.5, 110.0), (111.5, 116.0),
               (64.5, 48.0), (64.5, 68.0), (64.5, 88.0), (82.0, 64.0),
               (114.5, 52.0), (114.5, 99.0), (126.0, 47.0)]:
    gx, gy = to_g(sx, sy)
    if via_free(gx, gy, gnd_key):
        add_via(gnd_key, sx, sy, 0.6, 0.3)

for sx, sy in [(123.0, 84.0), (123.0, 99.0), (123.0, 115.0), (138.0, 99.0)]:
    gx, gy = to_g(sx, sy)
    if via_free(gx, gy, iso_key):
        add_via(iso_key, sx, sy, 0.6, 0.3)

print("Filling copper zones...")
filler = pcbnew.ZONE_FILLER(board)
filler.Fill(board.Zones())

pcbnew.SaveBoard(PCB_PATH, board)
print("Saved PCB:", PCB_PATH)
