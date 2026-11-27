import os, sys, math

FC_BIN = r"D:\Program Files\FreeCAD 1.1\bin"
if FC_BIN not in sys.path:
    sys.path.insert(0, FC_BIN)

fc_home = r"C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba\scratch\fc_home"
os.makedirs(fc_home, exist_ok=True)
for _k in ("FREECAD_USER_HOME", "FREECAD_USER_DATA", "APPDATA", "LOCALAPPDATA", "USERPROFILE"):
    os.environ[_k] = fc_home

import FreeCAD
import Part
import Mesh

MECH_DIR   = r"d:\Work\LowPriceCompass\mechanical"
PARTS_DIR  = os.path.join(MECH_DIR, "fab_parts")          # All 3D/flat STEP+STL parts
PRINT_DIR  = os.path.join(MECH_DIR, "stl_3d_print_only")  # ONLY the shelled 3D-printed parts for JLC 3DP!
DXF_DIR    = os.path.join(MECH_DIR, "dxf_2d")             # All 2D laser-cut Acrylic / Al flat plates!
for _d in (PARTS_DIR, PRINT_DIR, DXF_DIR):
    os.makedirs(_d, exist_ok=True)
    for _f in os.listdir(_d):
        os.remove(os.path.join(_d, _f))

V = FreeCAD.Vector

def drill_holes(shape, hole_xy_list, radius, z0=-5.0, height=120.0):
    if not hole_xy_list:
        return shape
    cutters = [Part.makeCylinder(radius, height, V(x, y, z0)) for (x, y) in hole_xy_list]
    return shape.cut(Part.makeCompound(cutters))

def make_slot_cutter(x1, y1, x2, y2, radius, z0=-5.0, height=120.0):
    dx, dy = x2 - x1, y2 - y1
    L = math.hypot(dx, dy)
    c1 = Part.makeCylinder(radius, height, V(x1, y1, z0))
    if L < 1e-4:
        return c1
    c2 = Part.makeCylinder(radius, height, V(x2, y2, z0))
    ang = math.degrees(math.atan2(dy, dx))
    box = Part.makeBox(L, 2.0 * radius, height, V(0, -radius, z0))
    box.rotate(V(0, 0, 0), V(0, 0, 1), ang)
    box.translate(V(x1, y1, 0))
    return c1.fuse(box).fuse(c2)

def rounded_plate(x0, y0, z0, lx, ly, lz, r_corner=6.0):
    b = Part.makeBox(lx, ly, lz, V(x0, y0, z0))
    if r_corner <= 0:
        return b
    vert_edges = [
        e for e in b.Edges
        if abs(e.Vertexes[0].Point.x - e.Vertexes[1].Point.x) < 1e-4
        and abs(e.Vertexes[0].Point.y - e.Vertexes[1].Point.y) < 1e-4
    ]
    return b.makeFillet(r_corner, vert_edges)

def export_top_face_dxf(shape, dxf_path):
    top_z = shape.BoundBox.ZMax
    top_faces = [f for f in shape.Faces if abs(f.CenterOfMass.z - top_z) < 0.05 and abs(f.normalAt(0, 0).z) > 0.99]
    lines = ["0\nSECTION\n2\nENTITIES\n"]
    for f in top_faces:
        for e in f.Edges:
            c = e.Curve
            cname = type(c).__name__
            if cname == "Line" or (
                hasattr(e, "Vertexes")
                and len(e.Vertexes) == 2
                and abs(e.Length - e.Vertexes[0].Point.distanceToPoint(e.Vertexes[1].Point)) < 1e-4
            ):
                p1, p2 = e.Vertexes[0].Point, e.Vertexes[1].Point
                lines.append(f"0\nLINE\n8\nCUT\n10\n{p1.x:.4f}\n20\n{p1.y:.4f}\n11\n{p2.x:.4f}\n21\n{p2.y:.4f}\n")
            elif "Circle" in cname and abs(e.Length - 2 * math.pi * c.Radius) < 1e-3:
                ctr = c.Center
                lines.append(f"0\nCIRCLE\n8\nDRILL\n10\n{ctr.x:.4f}\n20\n{ctr.y:.4f}\n40\n{c.Radius:.4f}\n")
            else:
                pts = e.discretize(Deflection=0.05)
                for i in range(len(pts) - 1):
                    p1, p2 = pts[i], pts[i + 1]
                    lines.append(f"0\nLINE\n8\nCUT\n10\n{p1.x:.4f}\n20\n{p1.y:.4f}\n11\n{p2.x:.4f}\n21\n{p2.y:.4f}\n")
    lines.append("0\nENDSEC\n0\nEOF\n")
    with open(dxf_path, "w", encoding="utf-8") as fp:
        fp.writelines(lines)

print("Building FreeCAD 1.1 v3.0 Lightweight Shelled 3DP + Cast Acrylic Hybrid Jig...")
doc = FreeCAD.newDocument("Compass_Test_Jig_v3_Lightweight")

# ==============================================================================
# GLOBAL METROLOGY COORDINATES (v3.0 Hybrid Acrylic + Shelled 3D Print)
# Z = 0.0 .. 8.0 mm  : 08A Laser-Cut 8mm Cast Acrylic Stator Base (Ø250mm, 72x 5° holes)
# Z = 8.0 .. 28.0 mm : 08B 3D-Printed Shelled Center Journal Boss + Spoked Thrust Ring
# Z = 12.0 .. 58.0 mm: 09  3D-Printed Trussed Rotor Spider + U-Channel Pointer Arms
# Z = 58.0 .. 66.0 mm: 11  3D-Printed Hollowed 0° Level Saddle
# Z = 66.0 .. 74.0 mm: 01/02 Laser-Cut 8mm Cast Acrylic Main (600mm) & Ext (500mm) Beams
# Z = 86.0 .. 92.0 mm: 04  Laser-Cut 6mm Cast Acrylic 3-Station Master Deck
# ==============================================================================
BEAM_W  = 90.0
BEAM_T  = 8.0
BEAM_Z  = 66.0
PIVOT_X = 250.0
DECK_X  = 150.0
R_IDX   = 106.0

# ------------------------------------------------------------------------------
# PART 08A (ACRYLIC 8mm DXF): Stationary Ø250mm 72-Hole Stator Base Plate (Z = 0..8mm)
# Eliminates ¥400 of solid SLA resin! Laser-cuts flat with perimeter degree V-notches!
# ------------------------------------------------------------------------------
stator_plate = Part.makeCylinder(125.0, 8.0, V(PIVOT_X, 0.0, 0.0)).fuse(
    rounded_plate(PIVOT_X - 114.0, -114.0, 0.0, 228.0, 228.0, 8.0, 16.0)
)
idx_holes_72 = [
    (PIVOT_X + R_IDX * math.cos(math.radians(k * 5.0)), R_IDX * math.sin(math.radians(k * 5.0)))
    for k in range(72)
]
ear_clamp_holes  = [(PIVOT_X + dx, dy) for dx in (-98.0, 98.0) for dy in (-98.0, 98.0)]
hub_mount_m4     = [(PIVOT_X + dx, dy) for dx in (-26.0, 26.0) for dy in (-26.0, 26.0)]
hub_mount_dw     = [(PIVOT_X - 36.0, 0.0), (PIVOT_X + 36.0, 0.0)]
stator_plate = drill_holes(stator_plate, idx_holes_72, 2.02, z0=-2.0, height=15.0)
stator_plate = drill_holes(stator_plate, ear_clamp_holes, 3.3, z0=-2.0, height=15.0)
stator_plate = drill_holes(stator_plate, hub_mount_m4, 2.1, z0=-2.0, height=15.0)
stator_plate = drill_holes(stator_plate, hub_mount_dw, 2.0, z0=-2.0, height=15.0)
stator_plate = drill_holes(stator_plate, [(PIVOT_X, 0.0)], 4.15, z0=-2.0, height=15.0)

# Perimeter laser-cut V-notches every 15° around R=125mm rim (zero extra cost in laser cutting!)
notch_cutters = []
for deg in range(0, 360, 15):
    depth = 4.2 if (deg % 90 == 0) else (2.8 if (deg % 30 == 0) else 1.8)
    v_pts = [V(125.5, -depth * 0.75, -1.0), V(125.0 - depth, 0.0, -1.0), V(125.5, depth * 0.75, -1.0), V(125.5, -depth * 0.75, -1.0)]
    vn = Part.Face(Part.makePolygon(v_pts)).extrude(V(0, 0, 10.0))
    vn.rotate(V(0, 0, 0), V(0, 0, 1), float(deg))
    vn.translate(V(PIVOT_X, 0.0, 0.0))
    notch_cutters.append(vn)
stator_plate = stator_plate.cut(Part.makeCompound(notch_cutters))

# ------------------------------------------------------------------------------
# PART 08B (3D PRINT SHELLED): Spoked Center Journal Boss & Ø124mm Thrust Ring (Z = 8..28mm)
# Bolts onto Plate 08A via 4x M4 screws! Volume ONLY ~22 cm³ (~¥11 instead of ¥400!)
# ------------------------------------------------------------------------------
def make_bearing_hub():
    # Hollow Ø44mm journal boss (wall 4mm, Z=0..20mm local -> Z=8..28mm world)
    boss = Part.makeCylinder(22.0, 20.0, V(0, 0, 0)).cut(Part.makeCylinder(18.0, 18.0, V(0, 0, 3.5)))
    boss = boss.cut(Part.makeCylinder(4.15, 25.0, V(0, 0, -2.0)))
    # Outer Ø124mm smooth thrust ring (R=54..62mm, height 4.0mm)
    t_ring = Part.makeCylinder(62.0, 4.0, V(0, 0, 0)).cut(Part.makeCylinder(54.0, 8.0, V(0, 0, -1.0)))
    hub = boss.fuse(t_ring)
    # 4 diagonal 12mm-wide mounting spokes carrying (±26, ±26) countersunk M4 holes + 2 slim spokes
    for deg in (45.0, 135.0, 225.0, 315.0):
        sp = Part.makeBox(42.0, 12.0, 3.5, V(18.0, -6.0, 0.0))
        sp.rotate(V(0, 0, 0), V(0, 0, 1), deg)
        hub = hub.fuse(sp)
    for deg in (0.0, 180.0):
        sp2 = Part.makeBox(40.0, 10.0, 3.5, V(18.0, -5.0, 0.0))
        sp2.rotate(V(0, 0, 0), V(0, 0, 1), deg)
        hub = hub.fuse(sp2)
    m4_local = [(dx, dy) for dx in (-26.0, 26.0) for dy in (-26.0, 26.0)]
    hub = drill_holes(hub, m4_local, 2.1, z0=-2.0, height=10.0)
    hub = drill_holes(hub, [(-36.0, 0.0), (36.0, 0.0)], 2.0, z0=-2.0, height=10.0)
    assert len(hub.Solids) == 1
    return hub

hub_proto = make_bearing_hub()
hub_assy  = hub_proto.copy(); hub_assy.translate(V(PIVOT_X, 0.0, 8.0))

# ------------------------------------------------------------------------------
# PART 09 (3D PRINT TRUSSED): Lightweight Spoked Rotor + U-Channel Pointer Arms + Windowed Riser
# Sits at Z = 12.0 .. 58.0 mm! Volume reduced from 436 cm³ -> ~60 cm³ (~¥30)!
# ------------------------------------------------------------------------------
def make_lightweight_rotor():
    # Local Z=0 corresponds to world Z=12.0 mm; top saddle face at local Z=46.0 (world Z=58.0 mm)
    sleeve = Part.makeCylinder(26.0, 17.0, V(0, 0, 0)).cut(Part.makeCylinder(22.15, 17.2, V(0, 0, -0.5)))
    cap    = Part.makeCylinder(26.0, 3.5, V(0, 0, 16.5)).cut(Part.makeCylinder(4.15, 8.0, V(0, 0, 15.0)))
    runner = Part.makeCylinder(62.5, 3.5, V(0, 0, 0)).cut(Part.makeCylinder(53.5, 6.0, V(0, 0, -1.0)))
    rot    = sleeve.fuse(cap).fuse(runner)
    # 6 radial spokes at 0°, 180° and 45°, 135°, 225°, 315° (directly supporting the 4 corner legs at (±30, ±30)!)
    for deg in (0.0, 45.0, 135.0, 180.0, 225.0, 315.0):
        w_sp = 8.0 if (deg % 90 != 0) else 5.0
        rb = Part.makeBox(34.0, w_sp, 7.5, V(23.5, -w_sp/2.0, 0.0))
        rb.rotate(V(0, 0, 0), V(0, 0, 1), deg)
        rot = rot.fuse(rb)
    # Dual ±Y U-channel truss pointer arms (width 18mm, 3.2mm web + two 3.2mm side flanges)
    arm_web = rounded_plate(-9.0, -115.0, 3.0, 18.0, 230.0, 3.2, 3.0)
    fl_l    = Part.makeBox(3.2, 196.0, 9.0, V(-9.0, -98.0, 3.0))
    fl_r    = Part.makeBox(3.2, 196.0, 9.0, V( 5.8, -98.0, 3.0))
    arms    = arm_web.fuse(fl_l).fuse(fl_r)
    for sgn in (1.0, -1.0):
        pts = [V(-7.5, sgn*114.0, 3.0), V(7.5, sgn*114.0, 3.0), V(0.0, sgn*124.5, 3.0), V(-7.5, sgn*114.0, 3.0)]
        arms = arms.fuse(Part.Face(Part.makePolygon(pts)).extrude(V(0, 0, 4.5)))
        arms = arms.fuse(Part.makeCylinder(6.8, 16.0, V(0.0, sgn * R_IDX, 2.0)))
    arms = arms.cut(Part.makeCylinder(22.15, 20.0, V(0, 0, -1.0)))
    rot  = rot.fuse(arms)
    rot  = drill_holes(rot, [(0.0, R_IDX), (0.0, -R_IDX)], 2.03, z0=0.0, height=25.0)

    # Windowed Box-Truss Riser Tower (local Z=6.0 .. 46.0 -> world Z=18.0 .. 58.0)
    tower_outer = rounded_plate(-36.0, -36.0, 16.5, 72.0, 72.0, 29.5, 5.0)
    # Hollow interior leaving 3.8mm walls + 4.5mm top flange
    tower_inner = rounded_plate(-32.2, -32.2, 15.0, 64.4, 64.4, 26.5, 3.0)
    tower = tower_outer.cut(tower_inner)
    # Cut central 38x38mm weight window in top flange + 4 arched side windows
    tower = tower.cut(rounded_plate(-19.0, -19.0, 39.0, 38.0, 38.0, 10.0, 5.0))
    tower = tower.cut(Part.makeCylinder(11.0, 80.0, V(-40.0, 0.0, 29.0), V(1, 0, 0)))
    tower = tower.cut(Part.makeCylinder(11.0, 80.0, V(0.0, -40.0, 29.0), V(0, 1, 0)))
    # Leg extensions from Z=3.0..17.0 joining tower corners to thrust ring & sleeve
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            leg = Part.makeBox(12.0, 12.0, 15.0, V(sx*30.0 - 6.0, sy*30.0 - 6.0, 2.5))
            tower = tower.fuse(leg)
    # Solid bosses at (±30, ±30) M4 and (±30, 0)/(0, ±30) Ø4mm dowels on top flange
    for (bx, by) in [(dx, dy) for dx in (-30.0, 30.0) for dy in (-30.0, 30.0)] + [(-30,0),(30,0),(0,-30),(0,30)]:
        tower = tower.fuse(Part.makeCylinder(5.5, 6.5, V(bx, by, 39.5)))
    rot = rot.fuse(tower)
    rot = drill_holes(rot, [(dx, dy) for dx in (-30.0, 30.0) for dy in (-30.0, 30.0)], 2.1, z0=36.0, height=15.0)
    rot = drill_holes(rot, [(-30.0, 0.0), (30.0, 0.0), (0.0, -30.0), (0.0, 30.0)], 2.0, z0=36.0, height=15.0)
    assert len(rot.Solids) == 1
    return rot

rotor_proto = make_lightweight_rotor()
rotor_assy  = rotor_proto.copy(); rotor_assy.translate(V(PIVOT_X, 0.0, 12.0))

# ------------------------------------------------------------------------------
# PART 10 (3D PRINT x2): Vertical T-Handle Azimuth Locking Pins
# ------------------------------------------------------------------------------
def make_index_pin(px, py, z_off=0.0):
    shaft  = Part.makeCylinder(1.98, 40.0, V(px, py, 2.0 + z_off))
    collar = Part.makeCylinder(4.2, 5.0, V(px, py, 37.0 + z_off))
    t_bar  = rounded_plate(px - 15.0, py - 4.5, 42.0 + z_off, 30.0, 9.0, 7.5, 3.0)
    p = shaft.fuse(collar).fuse(t_bar)
    assert len(p.Solids) == 1
    return p

pin_proto     = make_index_pin(0.0, 0.0, -2.0)
idx_pins_assy = Part.makeCompound([make_index_pin(PIVOT_X, R_IDX), make_index_pin(PIVOT_X, -R_IDX)])

# ------------------------------------------------------------------------------
# PART 11, 12, 13 (3D PRINT HOLLOWED TRUSS SADDLES): 0° Level, 15° Tilt, 30° Tilt
# Open-tunnel A-frame gusset construction cuts resin volume by ~80%!
# ------------------------------------------------------------------------------
saddle_m4_xy = [(PIVOT_X + dx, dy) for dx in (-30.0, 30.0) for dy in (-30.0, 30.0)]

def make_saddle_0_proto():
    b = rounded_plate(-38.0, -49.5, 0.0, 76.0, 99.0, 8.0, 5.0)
    lip_p = Part.makeBox(76.0, 4.3, 4.5, V(-38.0,  45.2, 8.0))
    lip_s = Part.makeBox(76.0, 4.3, 4.5, V(-38.0, -49.5, 8.0))
    b = b.fuse(lip_p).fuse(lip_s)
    # Lightening windows leaving strong cross & perimeter ribs around (±30, ±30) & (±30, 0)
    b = b.cut(rounded_plate(-22.0, -22.0, -1.0, 44.0, 44.0, 12.0, 4.0))
    for sy in (-36.0, 26.0):
        b = b.cut(rounded_plate(-20.0, sy, -1.0, 40.0, 10.0, 12.0, 3.0))
    b = drill_holes(b, [(dx, dy) for dx in (-30.0, 30.0) for dy in (-30.0, 30.0)], 2.1, z0=-2.0, height=15.0)
    b = drill_holes(b, [(-30.0, 0.0), (30.0, 0.0), (0.0, -30.0), (0.0, 30.0)], 2.0, z0=-2.0, height=15.0)
    assert len(b.Solids) == 1
    return b

saddle_0_proto = make_saddle_0_proto()
saddle_0       = saddle_0_proto.copy(); saddle_0.translate(V(PIVOT_X, 0.0, 58.0))

def make_hollow_tilt_saddle(angle_deg):
    rad    = math.radians(angle_deg)
    w_span = 98.0
    h_low  = 11.0
    h_high = h_low + w_span * math.tan(rad)
    pts    = [V(-38.0, -w_span/2, 0.0), V(-38.0, w_span/2, 0.0), V(-38.0, w_span/2, h_high), V(-38.0, -w_span/2, h_low), V(-38.0, -w_span/2, 0.0)]
    solid  = Part.Face(Part.makePolygon(pts)).extrude(V(76.0, 0.0, 0.0))
    # Cut 90.4mm tilted beam channel on top
    ch = Part.makeBox(80.0, 90.4, 12.0, V(-40.0, -45.2, 0.0))
    ch.rotate(V(0, 0, 0), V(1, 0, 0), angle_deg)
    ch.translate(V(0.0, 0.0, 0.5 * (h_low + h_high) - 2.5))
    solid = solid.cut(ch)
    # Hollow out TWO huge through-tunnels along X, leaving 4.0mm outer gussets (x=±34..±38) + 4.0mm center rib (x=-2..+2),
    # 4.2mm bottom plate, and 4.5mm tilted roof!
    roof_cut = Part.makeBox(80.0, w_span + 10.0, 80.0, V(-40.0, -w_span/2 - 5.0, -80.0))
    roof_cut.rotate(V(0, 0, 0), V(1, 0, 0), angle_deg)
    roof_cut.translate(V(0.0, 0.0, 0.5 * (h_low + h_high) - 7.0))
    for tx0 in (-34.0, 2.0):
        blk = Part.makeBox(32.0, w_span - 8.0, h_high + 10.0, V(tx0, -(w_span - 8.0)/2, 3.8))
        tunnel = blk.common(roof_cut)
        solid = solid.cut(tunnel)
    # Also cut front/back Y-windows so side walls become sleek A-frame trusses!
    y_blk = Part.makeBox(52.0, w_span + 10.0, h_high + 10.0, V(-26.0, -w_span/2 - 5.0, 8.0)).common(roof_cut)
    solid = solid.cut(y_blk)
    # Cut central window in bottom plate too!
    solid = solid.cut(rounded_plate(-20.0, -20.0, -1.0, 40.0, 40.0, 6.0, 4.0))
    # Drill bottom (±30, ±30) M4 & (±30,0)/(0,±30) Ø4 dowels matching Rotor [09]
    bot_m4 = [(dx, dy) for dx in (-30.0, 30.0) for dy in (-30.0, 30.0)]
    bot_dw = [(-30.0, 0.0), (30.0, 0.0), (0.0, -30.0), (0.0, 30.0)]
    solid = drill_holes(solid, bot_m4, 2.1, z0=-2.0, height=10.0)
    solid = drill_holes(solid, bot_dw, 2.0, z0=-2.0, height=10.0)
    # Also drill tilted roof M4 (±30, ±30) + Ø4 dowels (±30,0)/(0,±30) + central lightening window matching Main Beam [01]!
    top_cutters = [rounded_plate(-18.0, -18.0, -8.0, 36.0, 36.0, 16.0, 4.0)]
    for (hx, hy) in bot_m4:
        top_cutters.append(Part.makeCylinder(2.1, 18.0, V(hx, hy, -9.0)))
    for (hx, hy) in bot_dw:
        top_cutters.append(Part.makeCylinder(2.0, 18.0, V(hx, hy, -9.0)))
    top_comp = Part.makeCompound(top_cutters)
    top_comp.rotate(V(0, 0, 0), V(1, 0, 0), angle_deg)
    top_comp.translate(V(0.0, 0.0, 0.5 * (h_low + h_high) - 2.5))
    solid = solid.cut(top_comp)
    assert len(solid.Solids) == 1
    return solid

saddle_15_proto = make_hollow_tilt_saddle(15.0)
saddle_30_proto = make_hollow_tilt_saddle(30.0)
saddle_15 = saddle_15_proto.copy(); saddle_15.translate(V(430.0, -185.0, 0.0))
saddle_30 = saddle_30_proto.copy(); saddle_30.translate(V(545.0, -185.0, 0.0))

# ------------------------------------------------------------------------------
# PART 01, 02, 03 (ACRYLIC 8mm DXF): Main 600mm Beam, 500mm Ext Beam, Splice Bridge
# ------------------------------------------------------------------------------
seg1 = rounded_plate(-50.0, -BEAM_W / 2.0, BEAM_Z, 600.0, BEAM_W, BEAM_T, 6.0)
seg1 = seg1.cut(make_slot_cutter(368.0, 0.0, 442.0, 0.0, 12.0, z0=BEAM_Z - 5.0, height=20.0))

ant_m4, ant_dw = [], []
for cx in (0.0, 300.0, 500.0):
    for dx in (-35.0, 35.0):
        ant_dw.append((cx + dx, 0.0))
        for dy in (-32.0, 32.0):
            ant_m4.append((cx + dx, dy))

deck_mount_m4  = [(DECK_X + dx, dy) for dx in (-48.0, 48.0) for dy in (-28.0, 28.0)]
deck_mount_dw  = [(DECK_X - 48.0, 0.0), (DECK_X + 48.0, 0.0)]
splice_seg1_m4 = [(520.0, -22.0), (520.0, 22.0), (538.0, -22.0), (538.0, 22.0)]
splice_seg1_dw = [(529.0, -22.0), (529.0, 22.0)]

seg1 = drill_holes(seg1, ant_m4 + saddle_m4_xy + deck_mount_m4 + splice_seg1_m4, 2.1, z0=BEAM_Z - 5.0, height=20.0)
seg1 = drill_holes(seg1, ant_dw + [(PIVOT_X - 30.0, 0.0), (PIVOT_X + 30.0, 0.0), (PIVOT_X, -30.0), (PIVOT_X, 30.0)] + deck_mount_dw + splice_seg1_dw, 2.0, z0=BEAM_Z - 5.0, height=20.0)

seg2 = rounded_plate(550.0, -BEAM_W / 2.0, BEAM_Z, 500.0, BEAM_W, BEAM_T, 6.0)
for sx1, sx2 in [(610.0, 665.0), (855.0, 935.0)]:
    seg2 = seg2.cut(make_slot_cutter(sx1, 0.0, sx2, 0.0, 12.0, z0=BEAM_Z - 5.0, height=20.0))

ext_m4, ext_dw = [], []
for cx in (800.0, 1000.0):
    for dx in (-35.0, 35.0):
        ext_dw.append((cx + dx, 0.0))
        for dy in (-32.0, 32.0):
            ext_m4.append((cx + dx, dy))

outrigger_m4   = [(715.0, -28.0), (715.0, 28.0)]
splice_seg2_m4 = [(562.0, -22.0), (562.0, 22.0), (580.0, -22.0), (580.0, 22.0)]
splice_seg2_dw = [(571.0, -22.0), (571.0, 22.0)]

seg2 = drill_holes(seg2, ext_m4 + outrigger_m4 + splice_seg2_m4, 2.1, z0=BEAM_Z - 5.0, height=20.0)
seg2 = drill_holes(seg2, ext_dw + splice_seg2_dw, 2.0, z0=BEAM_Z - 5.0, height=20.0)

splice_bridge = rounded_plate(510.0, -40.0, BEAM_Z - BEAM_T, 80.0, 80.0, BEAM_T, 5.0)
splice_bridge = drill_holes(splice_bridge, splice_seg1_m4 + splice_seg2_m4, 2.1, z0=BEAM_Z - 12.0, height=16.0)
splice_bridge = drill_holes(splice_bridge, splice_seg1_dw + splice_seg2_dw, 2.0, z0=BEAM_Z - 12.0, height=16.0)

# ------------------------------------------------------------------------------
# PART 14 (3D PRINT HOLLOWED ARCH): Equal-Height Sliding Outrigger Foot (Z = 0..66mm)
# Volume cut from 200 cm³ -> ~27 cm³ (~¥13.50 instead of ¥99!)
# ------------------------------------------------------------------------------
def make_hollow_outrigger():
    ski  = rounded_plate(-18.0, -60.0, 0.0, 36.0, 120.0, 4.5, 8.0)
    ski  = ski.cut(rounded_plate(-10.0, -42.0, -1.0, 20.0, 84.0, 8.0, 4.0))
    top  = rounded_plate(-18.0, -42.0, 61.5, 36.0, 84.0, 4.5, 5.0)
    # Twin 4.2mm A-frame side legs + 3.5mm central stiffening web
    leg_l = Part.makeBox(36.0, 4.5, 60.0, V(-18.0, -36.0, 3.0))
    leg_r = Part.makeBox(36.0, 4.5, 60.0, V(-18.0,  31.5, 3.0))
    web   = Part.makeBox(4.0, 68.0, 60.0, V(-2.0,  -34.0, 3.0))
    # Cut large arch window through X in the side legs & central lightening hole in web
    leg_l = leg_l.cut(rounded_plate(-12.0, -40.0, 10.0, 24.0, 12.0, 46.0, 5.0))
    leg_r = leg_r.cut(rounded_plate(-12.0,  28.0, 10.0, 24.0, 12.0, 46.0, 5.0))
    web   = web.cut(Part.makeCylinder(18.0, 10.0, V(-5.0, 0.0, 33.0), V(1, 0, 0)))
    ft    = ski.fuse(top).fuse(leg_l).fuse(leg_r).fuse(web)
    ft    = drill_holes(ft, [(0.0, -28.0), (0.0, 28.0)], 2.1, z0=55.0, height=15.0)
    assert len(ft.Solids) == 1
    return ft

outrigger_proto = make_hollow_outrigger()
outrigger       = outrigger_proto.copy(); outrigger.translate(V(715.0, 0.0, 0.0))

# ------------------------------------------------------------------------------
# PART 04 (ACRYLIC 6mm DXF): 3-Station Kinematic Master Comparison Deck (Z = 86..92mm)
# ------------------------------------------------------------------------------
DECK_Z, DECK_T = BEAM_Z + BEAM_T + 12.0, 6.0  # Z = 86.0 .. 92.0 mm
deck = rounded_plate(DECK_X - 76.0, -126.0, DECK_Z, 152.0, 252.0, DECK_T, 8.0)

sled_dowels_deck, sled_m4_deck = [], []
for yc in (70.0, 0.0, -70.0):
    sled_dowels_deck += [(DECK_X - 50.0, yc), (DECK_X + 50.0, yc)]
    sled_m4_deck     += [
        (DECK_X - 50.0, yc - 20.0), (DECK_X + 50.0, yc - 20.0),
        (DECK_X - 50.0, yc + 20.0), (DECK_X + 50.0, yc + 20.0),
    ]
splitter_m3 = [(131.0, -9.0), (131.0, 9.0), (169.0, -9.0), (169.0, 9.0)]
# Weight-saving windows in outer wings between dowel lines
for wy in (62.0, -98.0):
    deck = deck.cut(rounded_plate(DECK_X - 36.0, wy, DECK_Z - 2.0, 72.0, 36.0, 12.0, 6.0))

deck = drill_holes(deck, deck_mount_m4 + sled_m4_deck, 2.1, z0=DECK_Z - 3.0, height=14.0)
deck = drill_holes(deck, deck_mount_dw + sled_dowels_deck, 2.0, z0=DECK_Z - 3.0, height=14.0)
deck = drill_holes(deck, splitter_m3, 1.6, z0=DECK_Z - 3.0, height=14.0)

spacer_proto = Part.makeCylinder(5.5, 12.0, V(0, 0, 0)).cut(Part.makeCylinder(2.1, 16.0, V(0, 0, -2.0)))
spacers = Part.makeCompound([
    Part.makeCylinder(5.5, 12.0, V(hx, hy, BEAM_Z + BEAM_T)).cut(
        Part.makeCylinder(2.1, 16.0, V(hx, hy, BEAM_Z + BEAM_T - 2.0))
    )
    for (hx, hy) in deck_mount_m4
])

# ------------------------------------------------------------------------------
# PART 05A & 05B (3D PRINT HONEYCOMB-WINDOWED SLEDS): Reference & DUT Carrier Sleds
# 3.2mm truss-windowed floor cuts volume by >55% while preserving 0.00° datum stiffness!
# ------------------------------------------------------------------------------
SLED_Z = DECK_Z + DECK_T  # Z = 92.0 mm

def make_lightweight_sled_blank(cut_windows=True):
    b = rounded_plate(-74.0, -53.0, 0.0, 148.0, 106.0, 3.4, 6.0)
    if cut_windows:
        for wx in (-38.0, 6.0):
            for wy in (-38.0, 8.0):
                b = b.cut(rounded_plate(wx, wy, -1.0, 32.0, 28.0, 8.0, 4.0))
    # Reinforce bosses around (±50, 0) Ø4 dowels and (±50, ±20) M4 lock holes
    for (bx, by) in [(-50,0),(50,0),(-50,-20),(50,-20),(-50,20),(50,20)]:
        b = b.fuse(Part.makeCylinder(6.0, 3.4, V(bx, by, 0.0)))
    b = drill_holes(b, [(-50.0, 0.0), (50.0, 0.0)], 2.02, z0=-2.0, height=12.0)
    b = drill_holes(b, [(-50.0, -20.0), (50.0, -20.0), (-50.0, 20.0), (50.0, 20.0)], 2.1, z0=-2.0, height=12.0)
    return b

sled_ref_proto = make_lightweight_sled_blank(cut_windows=True)
fence_x    = Part.makeBox(140.0, 4.5, 9.5, V(-70.0, -53.0, 3.0))
fence_y    = Part.makeBox(4.5, 68.0, 9.5, V(-70.0, -53.0, 3.0))
clamp_wall = Part.makeBox(96.0, 7.5, 10.0, V(-48.0, 45.5, 3.0))
# Lighten middle of clamp wall between the two M4 thumbscrew bosses at x = ±28
clamp_wall = clamp_wall.cut(rounded_plate(-18.0, 43.0, 5.5, 36.0, 12.0, 9.0, 2.5))
sled_ref_proto = sled_ref_proto.fuse(fence_x).fuse(fence_y).fuse(clamp_wall)
um_m3_ref = [(-61.0, -44.0), (13.0, -44.0), (-61.0, 10.0), (13.0, 10.0)]
for (ux, uy) in um_m3_ref:
    sled_ref_proto = sled_ref_proto.fuse(Part.makeCylinder(4.5, 3.4, V(ux, uy, 0.0)))
sled_ref_proto = drill_holes(sled_ref_proto, um_m3_ref, 1.6, z0=-2.0, height=10.0)
for cx_screw in (-28.0, 28.0):
    sled_ref_proto = sled_ref_proto.cut(Part.makeCylinder(2.0, 18.0, V(cx_screw, 40.0, 8.5), V(0, 1, 0)))
assert len(sled_ref_proto.Solids) == 1
sled_ref = sled_ref_proto.copy(); sled_ref.translate(V(DECK_X, -70.0, SLED_Z))

sled_dut_proto = make_lightweight_sled_blank(cut_windows=False)
# Custom lightening windows avoiding PCB M3 holes & SEN-19895 pocket
for (wx, wy, wlx, wly) in [(-54.0, -38.0, 58.0, 26.0), (-54.0, 6.0, 58.0, 30.0), (26.0, -40.0, 38.0, 34.0)]:
    sled_dut_proto = sled_dut_proto.cut(rounded_plate(wx, wy, -1.0, wlx, wly, 8.0, 4.0))
dut_lip_x = Part.makeBox(92.0, 3.8, 5.5, V(-71.0, -53.0, 3.0))
dut_lip_y = Part.makeBox(3.8, 60.0, 5.5, V(-71.0, -53.0, 3.0))
sled_dut_proto = sled_dut_proto.fuse(dut_lip_x).fuse(dut_lip_y)

SEN_LX, SEN_LY = 46.0, 30.0
# Raised 1.8mm pocket rim around SEN-19895 (25.8 x 25.8mm inside) so floor stays full thickness!
sen_rim = rounded_plate(SEN_LX - 15.5, SEN_LY - 15.5, 3.0, 31.0, 31.0, 2.2, 2.5).cut(
    Part.makeBox(25.8, 25.8, 5.0, V(SEN_LX - 12.9, SEN_LY - 12.9, 3.4))
)
sled_dut_proto = sled_dut_proto.fuse(sen_rim)
sen_m25 = [(SEN_LX + dx, SEN_LY + dy) for dx in (-10.16, 10.16) for dy in (-10.16, 10.16)]

PCB_LX_FWD, PCB_LY_CTR = 19.0, 1.0
pcb_m3 = [
    (PCB_LX_FWD - 4.0,  PCB_LY_CTR + 46.0),
    (PCB_LX_FWD - 82.0, PCB_LY_CTR + 46.0),
    (PCB_LX_FWD - 4.0,  PCB_LY_CTR - 46.0),
    (PCB_LX_FWD - 82.0, PCB_LY_CTR -  4.0),
]
for (px, py) in pcb_m3:
    sled_dut_proto = sled_dut_proto.fuse(Part.makeCylinder(4.8, 3.4, V(px, py, 0.0)))
sled_dut_proto = drill_holes(sled_dut_proto, pcb_m3, 1.65, z0=-2.0, height=12.0)
sled_dut_proto = drill_holes(sled_dut_proto, sen_m25, 1.40, z0=-2.0, height=12.0)
assert len(sled_dut_proto.Solids) == 1
sled_dut = sled_dut_proto.copy(); sled_dut.translate(V(DECK_X, 70.0, SLED_Z))

# ------------------------------------------------------------------------------
# PART 06 & 07: Ribbed Thin-Floor Ø121mm Open-Center Antenna Pod (x2) + Ø120mm Ground Disc
# - Zero center protrusion! Ø120x2mm disc sits 100% flat at local Z = 5.5..7.5mm!
# - Underneath Z=0..3.0mm is ribbed/hollowed -> cuts pod resin volume from 115 cm³ to ~44 cm³!
# ------------------------------------------------------------------------------
def make_lightweight_antenna_pod():
    # Outer ribbed base ring + X-ribs (Z=0..3.5mm) + 2.5mm continuous pocket floor (Z=3.0..5.5mm)
    dish_floor = Part.makeCylinder(66.5, 2.5, V(0, 0, 3.0))
    outer_skirt = Part.makeCylinder(66.5, 5.5, V(0, 0, 0.0)).cut(Part.makeCylinder(60.5, 7.0, V(0, 0, -1.0)))
    pod = dish_floor.fuse(outer_skirt)
    # Underside stiffening ribs & mounting bosses at Z=0..3.5mm (replaces heavy solid 6mm bottom block!)
    rib_x = Part.makeBox(126.0, 8.0, 3.5, V(-63.0, -4.0, 0.0))
    rib_y = Part.makeBox(8.0, 126.0, 3.5, V(-4.0, -63.0, 0.0))
    pod   = pod.fuse(rib_x).fuse(rib_y)
    pod_m4 = [(dx, dy) for dx in (-35.0, 35.0) for dy in (-32.0, 32.0)]
    for (mx, my) in pod_m4 + [(-35.0, 0.0), (35.0, 0.0)]:
        pod = pod.fuse(Part.makeCylinder(8.0, 5.5, V(mx, my, 0.0)))
        # Diagonal rib to center
        ang = math.degrees(math.atan2(my, mx))
        r_len = math.hypot(mx, my)
        dr = Part.makeBox(r_len, 5.0, 3.5, V(0.0, -2.5, 0.0))
        dr.rotate(V(0, 0, 0), V(0, 0, 1), ang)
        pod = pod.fuse(dr)

    # Perimeter rim ring (Z=5.0..9.0mm) + 5 discrete centering jaw towers (Z=5.0..19.5mm) outside Ø121.0mm pocket!
    rim_low = Part.makeCylinder(66.5, 4.0, V(0, 0, 5.0)).cut(Part.makeCylinder(60.5, 6.0, V(0, 0, 4.5)))
    pod = pod.fuse(rim_low)
    for jaw_deg in (0.0, 90.0, 155.0, 205.0, 270.0):
        jb = Part.makeBox(8.0, 20.0, 14.5, V(59.5, -10.0, 5.0))
        jb.rotate(V(0, 0, 0), V(0, 0, 1), jaw_deg)
        # Trim strictly outside R=60.5 and inside R=66.5
        jb = jb.common(Part.makeCylinder(66.5, 25.0, V(0, 0, 0.0))).cut(Part.makeCylinder(60.5, 25.0, V(0, 0, 0.0)))
        pod = pod.fuse(jb)
        rad = math.radians(jaw_deg)
        pod = pod.cut(Part.makeCylinder(2.05, 20.0, V(55.0*math.cos(rad), 55.0*math.sin(rad), 14.0), V(math.cos(rad), math.sin(rad), 0)))

    # Cut -X aft coax cable exit slot down to Z=5.5mm pocket floor
    pod = pod.cut(Part.makeBox(30.0, 14.0, 18.0, V(-72.0, -7.0, 5.5)))
    # Drill M4 + countersink (flush below Z=5.5mm floor!) + Ø4mm dowels
    pod = drill_holes(pod, pod_m4, 2.1, z0=-2.0, height=15.0)
    pod = drill_holes(pod, pod_m4, 4.2, z0=2.2, height=5.0)
    pod = drill_holes(pod, [(-35.0, 0.0), (35.0, 0.0)], 2.0, z0=-2.0, height=15.0)
    assert len(pod.Solids) == 1, f"Expected 1 solid in antenna pod, got {len(pod.Solids)}"
    return pod

pod_proto = make_lightweight_antenna_pod()
pod_ant1  = pod_proto.copy(); pod_ant1.translate(V(0.0, 0.0, BEAM_Z + BEAM_T))
pod_ant2  = pod_proto.copy(); pod_ant2.translate(V(500.0, 0.0, BEAM_Z + BEAM_T))

al_disc_proto = Part.makeCylinder(60.0, 2.0, V(0.0, 0.0, 0.0)).cut(Part.makeBox(20.0, 14.0, 4.0, V(-62.0, -7.0, -1.0)))
al_disc1 = al_disc_proto.copy(); al_disc1.translate(V(0.0, 0.0, BEAM_Z + BEAM_T + 5.5))
al_disc2 = al_disc_proto.copy(); al_disc2.translate(V(500.0, 0.0, BEAM_Z + BEAM_T + 5.5))
assert pod_ant1.common(al_disc1).Volume < 1e-6, "Interference between Antenna Pod and Ground Disc!"

# ------------------------------------------------------------------------------
# VISUAL REFERENCE ELECTRONIC MODULES & SQUARE L1/L5 ANTENNAS
# ------------------------------------------------------------------------------
ref_pcb = Part.makeBox(86.0, 100.0, 1.6, V(DECK_X - 67.0, 70.0 - 49.0, SLED_Z + 7.5))
ref_pcb = ref_pcb.cut(Part.makeBox(6.2, 18.8, 4.0, V(DECK_X + 19.0 - 6.1, 70.0 + 1.0 - 4.4, SLED_Z + 6.5)))
ref_sen = Part.makeBox(25.4, 25.4, 1.6, V(DECK_X + SEN_LX - 12.7, 70.0 + SEN_LY - 12.7, SLED_Z + 3.5))
ref_um982 = Part.makeBox(82.0, 62.0, 1.8, V(DECK_X - 65.0, -70.0 - 48.0, SLED_Z + 3.6)).fuse(
    Part.makeBox(21.0, 16.0, 3.2, V(DECK_X - 35.0, -70.0 - 30.0, SLED_Z + 5.4))
)
ref_ahrs_box = rounded_plate(DECK_X + 22.0, -70.0 - 48.0, SLED_Z + 3.6, 42.0, 36.0, 12.0, 2.5)
clamp_pushers = Part.makeCompound([
    Part.makeCylinder(2.0, 34.0, V(DECK_X + cx, -70.0 + 18.0, SLED_Z + 8.5), V(0, 1, 0)).fuse(
        Part.makeCylinder(5.0, 5.0, V(DECK_X + cx, -70.0 + 52.0, SLED_Z + 8.5), V(0, 1, 0))
    )
    for cx in (-28.0, 28.0)
])
ref_splitters = Part.makeCompound([
    rounded_plate(DECK_X - 34.0, -13.0, DECK_Z + DECK_T + 1.0, 30.0, 26.0, 9.0, 2.0),
    rounded_plate(DECK_X +  4.0, -13.0, DECK_Z + DECK_T + 1.0, 30.0, 26.0, 9.0, 2.0),
])

# ==============================================================================
# EXPORT ALL PARTS + COMPUTE EXACT RESIN VOLUME FOR JLC 3D PRINTING!
# ==============================================================================
# Only these 11 unique 3D parts go to JLC 3D Printing (all flat plates go to Acrylic Laser Cutting!)
print_3d_exports = [
    ("05_Deck_Spacer_12mm_x4",          spacer_proto,     4),
    ("05A_Ref_Alignment_Sled_x1",       sled_ref_proto,   1),
    ("05B_DUT_Alignment_Sled_x1",       sled_dut_proto,   1),
    ("06_Antenna_Stage_Pod_x2",         pod_proto,        2),
    ("08B_Turntable_Bearing_Hub_x1",    hub_proto,        1),
    ("09_Turntable_Rotor_Spider_x1",    rotor_proto,      1),
    ("10_T_Handle_Index_Pin_x2",        pin_proto,        2),
    ("11_Saddle_0deg_Level_x1",         saddle_0_proto,   1),
    ("12_Saddle_15deg_Tilt_x1",         saddle_15_proto,  1),
    ("13_Saddle_30deg_Tilt_x1",         saddle_30_proto,  1),
    ("14_Outrigger_Support_Foot_x1",    outrigger_proto,  1),
]

total_resin_cm3 = 0.0
print("\n--- 3D-PRINTED SHELLED PARTS VOLUME SUMMARY ---")
for stem, shp, qty in print_3d_exports:
    assert shp.isValid() and len(shp.Solids) == 1, f"Invalid or multi-solid 3D part: {stem} (solids={len(shp.Solids)})"
    vol_cm3 = shp.Volume / 1000.0
    total_resin_cm3 += vol_cm3 * qty
    shp.exportStep(os.path.join(PARTS_DIR, f"{stem}.step"))
    verts, tris = shp.tessellate(0.10)
    mesh_obj = Mesh.Mesh((verts, tris))
    mesh_obj.write(os.path.join(PARTS_DIR, f"{stem}.stl"))
    mesh_obj.write(os.path.join(PRINT_DIR, f"{stem}.stl"))
    print(f"  [3DP] {stem:32s} | {vol_cm3:6.2f} cm³ x {qty} = {vol_cm3*qty:6.2f} cm³")
print(f"TOTAL 3D-PRINT RESIN VOLUME (ALL 17 PCS) = {total_resin_cm3:.2f} cm³ (Est. @¥0.49/cm³ = ¥{total_resin_cm3*0.49:.1f})!\n")

# Export Flat Acrylic / Al Plates (STEP + DXF)
flat_exports = [
    ("01_Beam_Main_600mm_Acrylic8mm_x1",       seg1,          "Plate1_Beam_Main_600x90x8mm.dxf"),
    ("02_Beam_Ext_500mm_Acrylic8mm_x1",        seg2,          "Plate2_Beam_Ext_500x90x8mm.dxf"),
    ("03_Splice_Bridge_Acrylic8mm_x1",         splice_bridge, "Plate3_Splice_Bridge_80x80x8mm.dxf"),
    ("04_Central_Deck_Acrylic6mm_x1",          deck,          "Plate4_Comparison_Deck_152x252x6mm.dxf"),
    ("08A_Stator_Dial_Acrylic8mm_x1",          stator_plate,  "Plate5_Stator_Dial_250x250x8mm.dxf"),
    ("07_RF_Ground_Disc_Al120mm_x2",           al_disc_proto, "Plate6_RF_Ground_Disc_Dia120x2mm_Al.dxf"),
]
for stem, shp, dxf_name in flat_exports:
    assert shp.isValid(), f"Invalid flat plate: {stem}"
    shp.exportStep(os.path.join(PARTS_DIR, f"{stem}.step"))
    export_top_face_dxf(shp, os.path.join(DXF_DIR, dxf_name))
    print(f"  [DXF] {dxf_name}")

assy_spec = [
    ("Beam_Main_600mm_Acrylic",    seg1),
    ("Beam_Ext_500mm_Acrylic",     seg2),
    ("Splice_Bridge_Acrylic",      splice_bridge),
    ("Central_Deck_Acrylic",       deck),
    ("Deck_Nylon_Spacers_x4",      spacers),
    ("Ref_Alignment_Sled_A",       sled_ref),
    ("DUT_Coplanar_Sled_B",        sled_dut),
    ("Antenna_Pod_Aft_Master",     pod_ant1),
    ("Antenna_Pod_Fwd_Rover",      pod_ant2),
    ("RF_Ground_Disc_Aft",         al_disc1),
    ("RF_Ground_Disc_Fwd",         al_disc2),
    ("Turntable_Stator_Acrylic",   stator_plate),
    ("Turntable_Bearing_Hub",      hub_assy),
    ("Turntable_Rotor_Spider",     rotor_assy),
    ("Index_Lock_Pins_x2",         idx_pins_assy),
    ("Saddle_0deg_Level",          saddle_0),
    ("Saddle_15deg_Tilt",          saddle_15),
    ("Saddle_30deg_Tilt",          saddle_30),
    ("Outrigger_Support_Foot",     outrigger),
    ("REF_LowPriceCompass_PCB",    ref_pcb),
    ("REF_SEN19895_9DoF_IMU",      ref_sen),
    ("REF_UM982_Golden_Board",     ref_um982),
    ("REF_Commercial_Compass_Box", ref_ahrs_box),
    ("REF_Nylon_Clamp_Screws",     clamp_pushers),
    ("REF_Dual_RF_Splitters",      ref_splitters),
]

doc_objs, fab_objs = [], []
for name, shp in assy_spec:
    obj = doc.addObject("Part::Feature", name)
    obj.Shape = shp
    doc_objs.append(obj)
    if not name.startswith("REF_"):
        fab_objs.append(obj)

doc.recompute()
doc.saveAs(os.path.join(MECH_DIR, "Compass_Test_Jig_Assembly.FCStd"))
Part.export(fab_objs, os.path.join(MECH_DIR, "Compass_Test_Jig_Full_Assembly.step"))
Part.export(doc_objs, os.path.join(MECH_DIR, "Compass_Test_Jig_With_Ref_Boards.step"))
print("V3 LIGHTWEIGHT ASSEMBLY SAVED & VERIFIED!")
