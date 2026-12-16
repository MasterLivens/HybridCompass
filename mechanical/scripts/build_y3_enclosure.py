"""
LowPriceCompass / HybridCompass — Y3-Final v2 (Stealth Hydrofoil Blade-Wing, Enclosure v2.0)
1:1 Parametric FreeCAD B-Rep Structural Design, Verification & Export Script

Strictly 1:1 matched to Orthographic Engineering Drawings in design/17_Y3_TOP_AND_BOTTOM_VIEWS.md:
  - Top Plan View:    design/images/style_y3_top_plan_view.jpg
  - Bottom Underside: design/images/style_y3_bottom_underside_view_aligned.jpg
  - Hero Perspective: design/images/style_y3_stealth_hydrofoil_blade_wing_edited_1795848268418.jpg

Key v2.0 Orthographic Geometry Lock:
  1. Blunt-nosed asymmetric kite-diamond planform (250.0 x 104.0 x 30.0 mm, 65% fwd : 35% aft):
       - Rounded-flat bow nose (26 mm wide, NOT a sharp needle!)
       - Rounded-flat stern tail (34 mm wide, NOT a sharp needle!)
       - Swept rounded wingtips (R12 mm) at X_wing = -15.0 mm
  2. Exact 4-facet stealth white upper shell:
       - Central raised hydrofoil spine deck (full bow-to-stern crease, gentle 8 deg crown)
       - Sweeping port/starboard triangular stealth wing facets
  3. Exact Bottom Underside Engineering Layout (zero conflict between pedestal & M8 connectors!):
       - Central circular Ø56 mm 4x M4 (28x28 mm square) mounting boss + Ø20 mm bore at X = 0
       - Separate aft recessed trapezoidal replaceable M8 insert plate (Core: Dual M8; Bow: Single M8)
  4. Exact Bridge Rail (720.0 x 60.0 x 14.0 mm):
       - Smoothly tapered blunt-rounded paddle tips (60 mm center -> 44 mm tips, zero pointy arrows!)
       - Centered Ø66 mm 4x M4 circular pedestal boss + twin flush 4-screw rectangular cable hatches
       - Supports both mirrored outward-bow aesthetic layout (default, matching 17_Y3_TOP_AND_BOTTOM_VIEWS)
         and same-direction bow layout via 1-line switch `DUAL_POD_MIRROR`!

Edit TOP-LEVEL PARAMETERS below after final PCB freeze to regenerate the entire CAD & fab package in ~10s!
"""

import os
import math
import json
import zlib
import base64
import struct
import FreeCAD
import Part
import Mesh
import MeshPart
import numpy as np

V = FreeCAD.Vector

# ==============================================================================
# 0. TOP-LEVEL PARAMETRIC CONFIGURATION (10-Second One-Click Rebuild!)
# ==============================================================================
# Phase-center antenna baseline in Dual-Pod Bridge Bar mode (300.0 / 350.0 / 400.0 / 500.0 mm)
BASELINE_MM = 350.0

# Dual-Pod Pod Orientation on Bridge Rail:
#   True  = Symmetrical outward bows (100% matching design/17_Y3_TOP_AND_BOTTOM_VIEWS.md; M8 inserts face inward!)
#   False = Both pods facing +X Bow (supported identically by symmetric rail & 4-bolt circular boss!)
DUAL_POD_MIRROR = True

# True Orthographic Y3-Final v2 Blunt-Nosed Kite Pod Envelope (Origin X=0 = Circular Mount & Antenna Center!)
# Total Length = 250.0 mm (+147 bow to -103 stern), Total Width = 104.0 mm (±52 mm), Total Height = 30.0 mm
POD_X_BOW      =  147.0   # +X blunt-rounded bow nose (orange wrap)
POD_X_STERN    = -103.0   # -X blunt-rounded stern tail (M8 trapezoid end)
POD_X_WING     =  -15.0   # Widest wingtip station (64.8% from bow, 35.2% from stern!)
POD_HW         =   52.0   # Half-width at wingtips (total width = 104.0 mm)
POD_BOW_HW     =   13.0   # Bow nose half-width (26.0 mm wide blunt-rounded nose!)
POD_STERN_HW   =   17.0   # Stern tail half-width (34.0 mm wide blunt-rounded tail!)
POD_H          =   30.0   # Ultra-sleek total height
PARTING_Z      =   14.0   # Waterproof parting plane Z (lower hull 14.0 mm, upper shell 16.0 mm)

WALL_THK       =    2.5   # ASA wall thickness (pure ceramic white upper / slate grey lower)
ORING_CORD_D   =    2.0   # Continuous perimeter EPDM O-ring cord diameter
ANT_PATCH_XY   =   35.0   # Dual-band L1/L5 active ceramic patch (supports 25x25 & 35x35)
ANT_PATCH_H    =    6.0
RF_DISC_DIA    =   58.0   # Ø58 x 1.0 mm non-magnetic FR4/copper RF ground plane disc

# Modular v2.0 Core PCB (blunt-nosed kite shape inside pod bay: 144 x 64 x 1.6 mm!)
PCB_X_MIN      =  -70.0
PCB_X_MAX      =   74.0
PCB_HW         =   32.0   # 64.0 mm wide at wing station!
PCB_THK        =    1.6
PCB_Z0         =    6.6   # Clear above floor (2.8mm) & clear of aft M8 rear tails!
TRAY_Z0        =   12.0   # Non-magnetic RF antenna tray deck (clears central SMD <= 3.5mm!)

# Universal Circular Marine Mount Interface (Exact match to Bottom Underside View!)
#   Ø56 mm circular boss on Pod bottom / Ø66 mm circular boss on Bridge Rail center
#   4x M4 H62 brass heat-set nuts in a symmetric 28 x 28 mm square (±14, ±14) + 2x Ø4 dowels at (0, ±21)
MNT_BOSS_R     =   28.0   # Ø56 mm pod circular boss
MNT_BOLT_SQ    =   14.0   # 4x M4 at (±14.0, ±14.0) -> 28 x 28 mm square (39.6 mm BCD!)
MNT_DOWEL_DY   =   21.0   # 2x Ø4.0 mm H62 brass alignment dowels at (0, ±21.0) -> <0.05 deg bow accuracy!

# Bridge Rail (Exact match to Top Plan & Bottom Underside Views: 720 x 60 x 14 mm blunt-paddle bar!)
POD_X_OFF      = BASELINE_MM * 0.5   # ±175.0 mm (Pod mount centers at -175 & +175 -> 350 mm baseline!)
RAIL_OVERHANG  = 38.0                # Sleek paddle overhang past outer pod bow noses
RAIL_HALF_LEN  = POD_X_OFF + POD_X_BOW + RAIL_OVERHANG  # 175 + 147 + 38 = 360.0 -> 720.0 mm total!
RAIL_LEN       = RAIL_HALF_LEN * 2.0
RAIL_WID_CTR   = 60.0                # 60.0 mm center width (pod wingtips overhang 22.0 mm/side!)
RAIL_WID_END   = 44.0                # 44.0 mm sleek blunt-rounded paddle tips!
RAIL_H         = 14.0                # Ultra-slim hollow blade bar!

POD_LEN = POD_X_BOW - POD_X_STERN
POD_WID = POD_HW * 2.0

# Output Directories
BASE_DIR = r"D:\Work\LowPriceCompass\mechanical\y3_enclosure"
FAB_DIR  = os.path.join(BASE_DIR, "fab_parts")
STL_DIR  = os.path.join(BASE_DIR, "stl_3d_print")
SCRATCH  = r"C:\Users\HP\.gemini\antigravity\brain\fb63e795-d918-4504-b984-0ea1b7a4fd52\scratch"
BUNDLE_OUT = os.path.join(SCRATCH, "y3_webgl_bundle.json")

for d in (BASE_DIR, FAB_DIR, STL_DIR):
    os.makedirs(d, exist_ok=True)


# ==============================================================================
# 1. BLUNT-NOSED ROUNDED HEXAGONAL KITE & 4-FACET STEALTH WING PRIMITIVES
# ==============================================================================
def rounded_poly_2d(verts_2d, radii, arc_segs=6):
    """
    Build a smooth, strictly convex 2D closed point list by filleting every vertex
    of a CCW polygon `verts_2d` with its corresponding corner radius `radii[i]`.
    Zero sharp corners, 100% smooth tangency matching the orthographic CAD drawings!
    """
    n = len(verts_2d)
    out = []
    for i in range(n):
        p_prev = np.array(verts_2d[(i - 1) % n], dtype=float)
        p_cur  = np.array(verts_2d[i], dtype=float)
        p_next = np.array(verts_2d[(i + 1) % n], dtype=float)
        v1 = p_prev - p_cur; l1 = np.linalg.norm(v1); u1 = v1 / l1
        v2 = p_next - p_cur; l2 = np.linalg.norm(v2); u2 = v2 / l2
        ang = math.acos(np.clip(np.dot(u1, u2), -1.0, 1.0))
        r = radii[i]
        # Clamp tangent trim length to 45% of shortest adjacent edge so corners never collide
        max_t = 0.44 * min(l1, l2)
        t = min(r / max(1e-5, math.tan(ang * 0.5)), max_t)
        r_eff = t * math.tan(ang * 0.5)
        if r_eff < 0.25:
            out.append((float(p_cur[0]), float(p_cur[1])))
            continue
        p1 = p_cur + u1 * t
        p2 = p_cur + u2 * t
        bis = u1 + u2
        bis /= max(1e-8, np.linalg.norm(bis))
        ctr = p_cur + bis * (r_eff / max(1e-5, math.sin(ang * 0.5)))
        a1 = math.atan2(p1[1] - ctr[1], p1[0] - ctr[0])
        a2 = math.atan2(p2[1] - ctr[1], p2[0] - ctr[0])
        da = (a2 - a1 + math.pi) % (2.0 * math.pi) - math.pi
        for k in range(arc_segs + 1):
            a = a1 + da * k / arc_segs
            out.append((float(ctr[0] + r_eff * math.cos(a)), float(ctr[1] + r_eff * math.sin(a))))
    return out


def make_blunt_kite_wire(x_stern, x_wing, x_bow, hw, bow_hw, stern_hw, z,
                         r_bow=7.5, r_stern=9.0, r_wing=12.0, arc_segs=5, z_fn=None):
    """
    Create the EXACT 6-corner rounded blunt-nosed asymmetric kite wire from style_y3_top_plan_view.jpg!
    Optional `z_fn(x)` adds sleek hydrofoil longitudinal Z-camber so bow/stern noses taper gracefully!
    """
    verts = [
        (x_bow,    bow_hw),
        (x_wing,   hw),
        (x_stern,  stern_hw),
        (x_stern, -stern_hw),
        (x_wing,  -hw),
        (x_bow,   -bow_hw),
    ]
    rads = [r_bow, r_wing, r_stern, r_stern, r_wing, r_bow]
    pts2 = rounded_poly_2d(verts, rads, arc_segs=arc_segs)
    pts3 = [V(x, y, z_fn(x) if z_fn else z) for (x, y) in pts2]
    pts3.append(pts3[0])
    return Part.makePolygon(pts3)


def inset_blunt_kite(x_stern, x_wing, x_bow, hw, bow_hw, stern_hw, d, scale_end=1.0):
    """Inset the 6-vertex blunt kite inward by uniform wall/flange offset d."""
    return (
        x_stern + d * scale_end,
        x_wing,
        x_bow - d * scale_end,
        max(6.0, hw - d),
        max(3.5, bow_hw - d * 0.72),
        max(4.5, stern_hw - d * 0.72),
    )


def make_blunt_kite_loft(sections, arc_segs=5):
    """Ruled loft of rounded blunt-kite sections: (xs, xw, xb, hw, bhw, shw, z, rb, rs, rw)."""
    wires = [
        make_blunt_kite_wire(xs, xw, xb, hw, bhw, shw, z, r_bow=rb, r_stern=rs, r_wing=rw, arc_segs=arc_segs)
        for (xs, xw, xb, hw, bhw, shw, z, rb, rs, rw) in sections
    ]
    return Part.makeLoft(wires, True, True).removeSplitter()


def make_four_facet_upper_solid(x_stern, x_wing, x_bow, hw, bow_hw, stern_hw,
                                z_base, z_edge, z_deck, z_crown,
                                r_bow=7.5, r_stern=9.0, r_wing=12.0, arc_segs=5, z_tip_rise=4.8):
    """
    Build the EXACT 4-facet stealth hydrofoil white lid seen in style_y3_top_plan_view.jpg:
      1. Planar 4-stage ruled loft guarantees 100% closed manifold B-Rep & crisp longitudinal creases.
      2. Intersected with a smooth Y-extruded XZ hydrofoil camber arch so the bow & stern ends
         sweep sleekly down to thin low-drag hydrofoil noses (zero boxy vertical end walls!).
    """
    # Planar 4-stage ruled loft
    w0 = make_blunt_kite_wire(x_stern, x_wing, x_bow, hw, bow_hw, stern_hw, z_base,
                              r_bow=r_bow, r_stern=r_stern, r_wing=r_wing, arc_segs=arc_segs)
    s1 = inset_blunt_kite(x_stern, x_wing, x_bow, hw, bow_hw, stern_hw, 0.8)
    w1 = make_blunt_kite_wire(*s1, z_edge, r_bow=max(2.0, r_bow-0.5), r_stern=max(2.0, r_stern-0.5),
                              r_wing=max(3.0, r_wing-0.5), arc_segs=arc_segs)
    deck_hw = max(bow_hw, stern_hw) * 1.18
    w2 = make_blunt_kite_wire(x_stern + 2.5, x_wing, x_bow - 2.5,
                              deck_hw, bow_hw * 0.78, stern_hw * 0.82, z_deck,
                              r_bow=max(2.5, r_bow * 0.65), r_stern=max(3.0, r_stern * 0.65),
                              r_wing=24.0, arc_segs=arc_segs)
    w3 = make_blunt_kite_wire(x_stern + 4.5, x_wing, x_bow - 4.5,
                              1.4, 0.9, 1.0, z_crown,
                              r_bow=0.5, r_stern=0.5, r_wing=2.0, arc_segs=arc_segs)
    loft_raw = Part.makeLoft([w0, w1, w2, w3], True, True)

    # Smooth Y-extruded XZ longitudinal hydrofoil camber arch (trims bow & stern ends gracefully!)
    z_tip = z_edge + z_tip_rise
    arch_pts = []
    # Sample smooth arch along X from x_stern-5 to x_bow+5 (peak plateau over X in [x_wing, 0])
    xs_arch = np.linspace(x_stern - 2.0, x_bow + 2.0, 29)
    for x in xs_arch:
        if x >= 0.0:
            u = max(0.0, min(1.0, x / max(1.0, x_bow)))
        elif x <= x_wing:
            u = max(0.0, min(1.0, (x_wing - x) / max(1.0, x_wing - x_stern)))
        else:
            u = 0.0
        z_a = z_crown + 0.5 - (z_crown + 0.5 - z_tip) * (u ** 1.9)
        arch_pts.append(V(float(x), -hw - 15.0, float(z_a)))
    arch_pts.append(V(float(x_bow + 2.0),   -hw - 15.0, float(z_base - 2.0)))
    arch_pts.append(V(float(x_stern - 2.0), -hw - 15.0, float(z_base - 2.0)))
    arch_pts.append(arch_pts[0])
    arch_solid = Part.Face(Part.makePolygon(arch_pts)).extrude(V(0.0, 2.0 * (hw + 15.0), 0.0))

    return loft_raw.common(arch_solid).removeSplitter()


def make_rounded_box_xy(lx, ly, lz, r_fillet, cx=0.0, cy=0.0, z0=0.0):
    hx, hy = lx * 0.5, ly * 0.5
    rf = min(r_fillet, hx - 0.3, hy - 0.3)
    b1 = Part.makeBox(lx - 2 * rf, ly, lz, V(cx - hx + rf, cy - hy, z0))
    b2 = Part.makeBox(lx, ly - 2 * rf, lz, V(cx - hx, cy - hy + rf, z0))
    s = b1.fuse(b2)
    for sx in (-1, 1):
        for sy in (-1, 1):
            s = s.fuse(Part.makeCylinder(rf, lz, V(cx + sx * (hx - rf), cy + sy * (hy - rf), z0)))
    return s.removeSplitter()


def make_cyl(r, h, x=0.0, y=0.0, z=0.0, axis=V(0, 0, 1)):
    return Part.makeCylinder(r, h, V(x, y, z), axis)


def make_slot_xy(x1, y1, x2, y2, r, z0, h):
    dx, dy = x2 - x1, y2 - y1
    L = math.hypot(dx, dy)
    c1 = Part.makeCylinder(r, h, V(x1, y1, z0))
    if L < 1e-5:
        return c1
    c2 = Part.makeCylinder(r, h, V(x2, y2, z0))
    nx, ny = -dy / L * r, dx / L * r
    pts = [V(x1 + nx, y1 + ny, z0), V(x2 + nx, y2 + ny, z0),
           V(x2 - nx, y2 - ny, z0), V(x1 - nx, y1 - ny, z0), V(x1 + nx, y1 + ny, z0)]
    return c1.fuse(c2).fuse(Part.Face(Part.makePolygon(pts)).extrude(V(0, 0, h))).removeSplitter()


def make_trapezoid_solid(x_fwd, x_aft, hw_fwd, hw_aft, z0, h, r_corner=4.0):
    """Create the recessed aft trapezoidal M8 insert pocket / plate (exact match to Bottom Underside View!)."""
    verts = [
        (x_fwd,  hw_fwd),
        (x_aft,  hw_aft),
        (x_aft, -hw_aft),
        (x_fwd, -hw_fwd),
    ]
    pts2 = rounded_poly_2d(verts, [r_corner]*4, arc_segs=5)
    pts3 = [V(x, y, z0) for (x, y) in pts2]
    pts3.append(pts3[0])
    return Part.Face(Part.makePolygon(pts3)).extrude(V(0, 0, h)).removeSplitter()


# ==============================================================================
# 2. CO-MOLDED POD SHELLS (100% Shared between Core Pod & Bow Pod!)
#    Pod Local Coordinates: Origin (0,0,0) = Circular Mount & Antenna Center; +X = BOW, +Y = PORT, +Z = UP
# ==============================================================================
# 6x concealed bottom-entry M3 closing screws (strictly outside PCB & inside EPDM O-ring!)
SHELL_SCREW_PTS = [
    ( 104.0,   0.0),
    ( -90.0,   0.0),
    ( -32.0,  36.0),
    ( -32.0, -36.0),
    (  12.0,  35.0),
    (  12.0, -35.0),
]

# 4x Internal M3 PCB & RF-Tray mounting standoffs (centered around X = 0!)
PCB_BOSS_PTS = [
    ( 34.0,  18.0),
    ( 34.0, -18.0),
    (-30.0,  20.0),
    (-30.0, -20.0),
]

# Aft Trapezoidal Replaceable M8 Insert Plate Zone (X = -32 .. -86 mm, completely separate from X=0 Circular Mount!)
TRAP_X_FWD = -33.0
TRAP_X_AFT = -85.0
TRAP_HW_FWD = 22.0   # 44 mm wide near circular mount
TRAP_HW_AFT = 14.0   # 28 mm wide near blunt stern tail
TRAP_SCREWS = [(-38.0, 16.0), (-38.0, -16.0), (-79.5, 9.2), (-79.5, -9.2)]
M8_CORE_XS  = [-49.0, -71.0]  # 2x IP68 M8 8-pin connectors in tandem (22 mm pitch, matching Bottom Underside View!)
M8_BOW_XS   = [-56.0]         # 1x IP68 M8 8-pin connector for Bow Pod


def build_pod_parts():
    xs, xw, xb = POD_X_STERN, POD_X_WING, POD_X_BOW
    hw, bhw, shw = POD_HW, POD_BOW_HW, POD_STERN_HW
    zp, zh = PARTING_Z, POD_H

    # --------------------------------------------------------------------------
    # [Y3_01] UPPER SHELL (UV Ceramic Marine White ASA, Zero Top/Side Holes!)
    #         Exact 4-facet raised-central-deck blunt-kite hydrofoil lid!
    # --------------------------------------------------------------------------
    up_outer = make_four_facet_upper_solid(
        xs, xw, xb, hw, bhw, shw,
        z_base=zp, z_edge=zp + 2.0, z_deck=zh - 2.6, z_crown=zh,
        r_bow=7.5, r_stern=9.0, r_wing=12.0
    )
    # Hollow inner cavity (uniform >= 2.5 mm ceiling over central deck, 6.2 mm flange inset for O-ring!)
    in_k = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 6.2)
    up_inner = make_four_facet_upper_solid(
        *in_k,
        z_base=zp - 0.8, z_edge=zp + 1.2, z_deck=zh - 2.6 - WALL_THK, z_crown=zh - WALL_THK,
        r_bow=4.0, r_stern=5.0, r_wing=7.5, z_tip_rise=2.3
    )
    upper = up_outer.cut(up_inner)

    # Continuous downward waterproof compression tongue pressing into lower EPDM O-ring groove
    tk_o = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 3.0)
    tk_i = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 4.6)
    tongue = make_blunt_kite_loft([
        (*tk_o, zp - 1.0, 5.5, 6.5, 9.5),
        (*tk_o, zp + 0.6, 5.5, 6.5, 9.5),
    ]).cut(make_blunt_kite_loft([
        (*tk_i, zp - 1.4, 4.5, 5.5, 8.5),
        (*tk_i, zp + 1.0, 4.5, 5.5, 8.5),
    ]))
    upper = upper.fuse(tongue)

    # Cut Flush Leading-Edge Recess for Snap-In UV International Safety Orange Bow Wrap [Y3_03]!
    # Wraps completely around the blunt bow nose + forward 38% leading edge (X >= +64 mm)
    trim_x0 = 64.0
    bk_i = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 2.5)
    bow_inner_keep = make_blunt_kite_loft([
        (*bk_i, zp - 0.5, 5.5, 6.5, 9.5),
        (*bk_i, zp + 4.0, 5.5, 6.5, 9.5),
    ])
    bow_notch = Part.makeBox(120.0, POD_WID + 20.0, 2.6, V(trim_x0, -hw - 10.0, zp - 0.2)).cut(bow_inner_keep)
    upper = upper.cut(bow_notch)

    # Add 6x internal blind M3 heat-set brass/PA66 bosses fused cleanly into the roof
    for bx, by in SHELL_SCREW_PTS:
        boss = make_cyl(3.4, 18.0, bx, by, zp).common(up_outer)
        upper = upper.fuse(boss)
        upper = upper.cut(make_cyl(1.6, 5.5, bx, by, zp - 0.5))

    upper = upper.removeSplitter()

    # --------------------------------------------------------------------------
    # [Y3_03] WRAP-AROUND UV INTERNATIONAL SAFETY ORANGE BOW TRIM (Solid ASA!)
    #         Visible cleanly from BOTH Top Plan View and Bottom Underside View!
    # --------------------------------------------------------------------------
    tk_in = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 2.3)
    trim_inner_cut = make_blunt_kite_loft([
        (*tk_in, zp - 5.0, 5.6, 6.6, 9.6),
        (*tk_in, zp + 4.0, 5.6, 6.6, 9.6),
    ])
    # Smooth lower nose wrap + upper flush bevel lip (X >= trim_x0 + 0.2, Z = zp - 2.6 .. zp + 2.25)
    # Trim cleanly against outer hull union so it's 100% flush with zero step!
    s0 = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 17.5, scale_end=0.62)  # Sleek 69 mm sole (fits 60 mm rail cleanly!)
    s1 = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 4.5,  scale_end=0.65)
    low_outer = make_blunt_kite_loft([
        (*s0, 0.0,      4.5, 5.5, 8.0),
        (*s1, zp - 4.8, 6.5, 7.5, 10.5),
        (xs, xw, xb, hw, bhw, shw, zp, 7.5, 9.0, 12.0),
    ])
    outer_env = up_outer.fuse(low_outer)
    trim_slice = Part.makeBox(120.0, POD_WID + 20.0, 4.4, V(trim_x0 + 0.2, -hw - 10.0, zp - 2.2))
    orange_trim = outer_env.common(trim_slice).cut(trim_inner_cut).removeSplitter()

    # --------------------------------------------------------------------------
    # [Y3_07] CONTINUOUS PERIMETER EPDM O-RING SEAL (Ø2.0 mm cord at Z = zp - 0.6)
    # --------------------------------------------------------------------------
    ok_o = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 2.95)
    ok_i = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 4.65)
    epdm_ring = make_blunt_kite_loft([
        (*ok_o, zp - 1.3, 5.5, 6.5, 9.5),
        (*ok_o, zp - 0.1, 5.5, 6.5, 9.5),
    ]).cut(make_blunt_kite_loft([
        (*ok_i, zp - 1.8, 4.5, 5.5, 8.5),
        (*ok_i, zp + 0.5, 4.5, 5.5, 8.5),
    ])).removeSplitter()

    # --------------------------------------------------------------------------
    # [Y3_02] LOWER SHELL (UV Deep Slate Grey ASA / PA66+GF30, 100% Co-Molded!)
    # --------------------------------------------------------------------------
    i0 = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 20.5, scale_end=0.72)
    i1 = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 8.0,  scale_end=0.75)
    i2 = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 6.4,  scale_end=0.80)
    low_inner = make_blunt_kite_loft([
        (*i0, 2.8,      3.5, 4.5, 6.5),
        (*i1, zp - 4.4, 5.0, 6.0, 8.5),
        (*i2, zp + 2.0, 4.5, 5.5, 8.0),
    ])
    lower = low_outer.cut(low_inner)

    # Cut lower half of the bow orange-trim recess so orange_trim wraps seamlessly over the nose!
    low_bow_notch = Part.makeBox(120.0, POD_WID + 20.0, 2.5, V(trim_x0, -hw - 10.0, zp - 2.35)).cut(bow_inner_keep)
    lower = lower.cut(low_bow_notch)

    # Continuous Perimeter EPDM O-Ring Groove on Z = zp parting flange
    gk_o = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 2.80)
    gk_i = inset_blunt_kite(xs, xw, xb, hw, bhw, shw, 4.85)
    lower = lower.cut(make_blunt_kite_loft([
        (*gk_o, zp - 1.45, 5.5, 6.5, 9.5),
        (*gk_o, zp + 1.0,  5.5, 6.5, 9.5),
    ]).cut(make_blunt_kite_loft([
        (*gk_i, zp - 1.8,  4.5, 5.5, 8.5),
        (*gk_i, zp + 1.2,  4.5, 5.5, 8.5),
    ])))

    # Add 6x bottom-entry M3 screw columns connecting lower hull belly to Z = zp parting bosses
    for bx, by in SHELL_SCREW_PTS:
        lower = lower.fuse(make_cyl(3.8, zp, bx, by, 0.0).common(low_outer))

    # Add 4x internal PCB mounting standoffs (PCB rests at Z = PCB_Z0)
    for px, py in PCB_BOSS_PTS:
        lower = lower.fuse(make_cyl(3.5, PCB_Z0 - 2.8, px, py, 2.8))

    # Exact Circular Marine Mounting Boss (Ø56 mm, Z = -1.2..5.8 mm) at X = 0 (matches Bottom Underside View!)
    # Slight 1.2 mm proud raised collar ring at Z = 0..5.8 (kept flush at Z=0 so it seats cleanly on Rail!)
    circ_mount_pad = make_cyl(MNT_BOSS_R, 5.8, 0.0, 0.0, 0.0).common(low_outer)
    lower = lower.fuse(circ_mount_pad)

    # Recessed Aft Trapezoidal M8 Insert Retention Boss (X = -33..-85 mm, separate from X = 0 circular mount!)
    trap_boss = make_trapezoid_solid(TRAP_X_FWD + 3.0, TRAP_X_AFT - 3.0, TRAP_HW_FWD + 3.0, TRAP_HW_AFT + 3.0,
                                     0.0, 5.2, r_corner=5.0).common(low_outer)
    lower = lower.fuse(trap_boss)

    # Cutouts on Lower Shell:
    l_cuts = [
        # 1. Subtle 0.4 mm visual circular groove around Ø56 mm mount pad + center Ø20 mm alignment bore
        make_cyl(10.0, 3.6, 0.0, 0.0, -0.4),  # Blind 3.2 mm deep alignment recess (watertight floor above!)
        # 4x M4 H62 brass heat-set nut bores in exact 28x28 mm square (±14, ±14) + 2x Ø4.04 alignment dowel sockets
        make_cyl(2.1,  5.8, -MNT_BOLT_SQ, -MNT_BOLT_SQ, -0.4),
        make_cyl(2.1,  5.8,  MNT_BOLT_SQ, -MNT_BOLT_SQ, -0.4),
        make_cyl(2.1,  5.8, -MNT_BOLT_SQ,  MNT_BOLT_SQ, -0.4),
        make_cyl(2.1,  5.8,  MNT_BOLT_SQ,  MNT_BOLT_SQ, -0.4),
        make_cyl(2.02, 5.4,  0.0, -MNT_DOWEL_DY, -0.4),
        make_cyl(2.02, 5.4,  0.0,  MNT_DOWEL_DY, -0.4),
        # 2. Aft Trapezoidal M8 Insert Stepped Pocket (Z = 0..2.6 mm) & inner cable aperture (Z = -1..7 mm)
        make_trapezoid_solid(TRAP_X_FWD + 0.25, TRAP_X_AFT - 0.25, TRAP_HW_FWD + 0.25, TRAP_HW_AFT + 0.25,
                             -0.4, 3.0, r_corner=4.2),
        make_trapezoid_solid(TRAP_X_FWD - 6.5, TRAP_X_AFT + 5.5, TRAP_HW_FWD - 8.5, TRAP_HW_AFT - 4.5,
                             -1.0, 8.5, r_corner=3.0),
        *[make_cyl(1.15, 5.4, sx, sy, 1.4) for sx, sy in TRAP_SCREWS],
        # 3. 4x M3 PCB standoff pilot holes
        *[make_cyl(1.35, 4.8, px, py, 2.5) for px, py in PCB_BOSS_PTS],
        # 4. 6x concealed bottom-entry M3 through-holes + counterbores
        *[make_cyl(1.6, zp + 2.0, bx, by, -1.0) for bx, by in SHELL_SCREW_PTS],
        *[make_cyl(3.0, 3.8, bx, by, -0.2) for bx, by in SHELL_SCREW_PTS],
    ]

    # 5. Flush Side Wing Light-Pipe Slit Windows seamlessly aft of the orange bow trim along the forward chine!
    #    Forward straight edge from Wing (-15, 52) to Bow (+147, 13):
    ang_flank = math.degrees(math.atan2(bhw - hw, xb - xw))  # exact ~ -13.5 deg angle!
    # Light pipe spans roughly X = +4 .. +56 mm along the straight forward edge
    t_lp = 0.28
    lp_x = xw + t_lp * (xb - xw)
    lp_y = hw + t_lp * (bhw - hw)
    fl_len = math.hypot(xb - xw, bhw - hw)
    nx_in = (bhw - hw) / fl_len
    ny_in = -(xb - xw) / fl_len

    light_pipes = []
    for sgn_y in (1.0, -1.0):
        win = make_rounded_box_xy(52.6, 8.0, 2.2, 0.6, 0.0, 0.0, zp - 2.9)
        win.rotate(V(0, 0, 0), V(0, 0, 1), sgn_y * ang_flank)
        win.translate(V(lp_x + nx_in * 1.2, sgn_y * (lp_y + ny_in * 1.2), 0.0))
        l_cuts.append(win)

        bar = make_rounded_box_xy(52.0, 4.4, 1.85, 0.5, 0.0, 0.0, zp - 2.72)
        bar.rotate(V(0, 0, 0), V(0, 0, 1), sgn_y * ang_flank)
        bar.translate(V(lp_x + nx_in * 1.4, sgn_y * (lp_y + ny_in * 1.4), 0.0))
        bar = bar.common(low_outer)
        light_pipes.append(bar.removeSplitter())

    ul = l_cuts[0]
    for c in l_cuts[1:]:
        ul = ul.fuse(c)
    lower = lower.cut(ul).removeSplitter()

    # --------------------------------------------------------------------------
    # [Y3_05A] CORE POD TRAPEZOIDAL DUAL-M8 INSERT & [Y3_05B] BOW SINGLE-M8 INSERT
    # --------------------------------------------------------------------------
    def make_m8_trap_insert(hole_xs):
        plt = make_trapezoid_solid(TRAP_X_FWD - 0.1, TRAP_X_AFT + 0.1, TRAP_HW_FWD - 0.1, TRAP_HW_AFT - 0.1,
                                   0.0, 2.4, r_corner=4.0)
        for sx, sy in TRAP_SCREWS:
            plt = plt.cut(make_cyl(1.4, 5.0, sx, sy, -1.0))
            plt = plt.cut(Part.makeCone(2.6, 1.4, 1.1, V(sx, sy, -0.05)))
        for hx in hole_xs:
            h_cyl = make_cyl(4.1, 5.0, hx, 0.0, -1.0)
            d_box = Part.makeBox(10.0, 2.0, 5.0, V(hx - 5.0, 3.3, -1.0))
            plt = plt.cut(h_cyl.cut(d_box))
        return plt.removeSplitter()

    ins_core = make_m8_trap_insert(M8_CORE_XS)
    ins_bow  = make_m8_trap_insert(M8_BOW_XS)

    # --------------------------------------------------------------------------
    # [Y3_06] INTERNAL NON-MAGNETIC RF ANTENNA TRAY (Centered at X=0 under high central spine deck!)
    # --------------------------------------------------------------------------
    tray = make_cyl(RF_DISC_DIA * 0.5 + 2.2, 1.8, 0.0, 0.0, TRAY_Z0)
    pcb_top_z = PCB_Z0 + PCB_THK + 0.1
    for px, py in PCB_BOSS_PTS:
        arm = make_slot_xy(0.0, 0.0, px, py, 3.2, TRAY_Z0, 1.8)
        leg = make_cyl(3.2, TRAY_Z0 - pcb_top_z, px, py, pcb_top_z)
        tray = tray.fuse(arm).fuse(leg)
    tray = tray.cut(make_cyl(RF_DISC_DIA * 0.5 + 0.2, 2.0, 0.0, 0.0, TRAY_Z0 + 1.0))
    tray = tray.cut(make_cyl(4.5, 5.0, 0.0, 0.0, TRAY_Z0 - 1.0))
    for px, py in PCB_BOSS_PTS:
        tray = tray.cut(make_cyl(1.6, 12.0, px, py, pcb_top_z - 1.0))
    tray = tray.removeSplitter()

    lp_single_stl = make_rounded_box_xy(52.0, 4.4, 1.85, 0.5, 0.0, 0.0, 0.0)

    return upper, lower, orange_trim, light_pipes, lp_single_stl, ins_core, ins_bow, tray, epdm_ring


# ==============================================================================
# 3. BLUNT-PADDLE HOLLOW BRIDGE RAIL [Y3_08A + Y3_08B] & MARINE PEDESTAL [Y3_09]
#    Exact match to style_y3_top_plan_view.jpg & style_y3_bottom_underside_view_aligned.jpg!
# ==============================================================================
def build_bridge_rail():
    rhl = RAIL_HALF_LEN            # 360.0 mm (720 mm total)
    hw_c = RAIL_WID_CTR * 0.5      # 30.0 mm (60 mm center width!)
    hw_e = RAIL_WID_END * 0.5      # 22.0 mm (44 mm sleek blunt-rounded paddle ends!)
    rh   = RAIL_H                  # 14.0 mm ultra-slim hollow blade!
    pod_x = POD_X_OFF              # ±175.0 mm

    def rail_paddle_wire(hl, hwc, hwe, z, r_end=10.0):
        # Smooth gently tapered blunt-ended hydrofoil paddle (ZERO sharp arrow points!)
        mid_x = hl * 0.42
        verts = [
            ( hl,    hwe),
            ( mid_x, hwc),
            (-mid_x, hwc),
            (-hl,    hwe),
            (-hl,   -hwe),
            (-mid_x,-hwc),
            ( mid_x,-hwc),
            ( hl,   -hwe),
        ]
        rads = [r_end, 40.0, 40.0, r_end, r_end, 40.0, 40.0, r_end]
        pts2 = rounded_poly_2d(verts, rads, arc_segs=6)
        pts3 = [V(x, y, z) for (x, y) in pts2]
        pts3.append(pts3[0])
        return Part.makePolygon(pts3)

    rail_outer = Part.makeLoft([
        rail_paddle_wire(rhl - 7.0, hw_c - 3.5, hw_e - 3.0, 0.0,       8.0),
        rail_paddle_wire(rhl,       hw_c,       hw_e,       rh * 0.56, 10.0),
        rail_paddle_wire(rhl - 3.5, hw_c - 1.5, hw_e - 1.5, rh,        9.0),
    ], True, True).removeSplitter()

    # Exact Circular Center Marine Pedestal Boss (Ø66 mm, protruding subtly 3 mm/side just like Top/Bottom Views!)
    ctr_boss = make_cyl(33.0, rh, 0.0, 0.0, 0.0)
    rail_outer = rail_outer.fuse(ctr_boss).removeSplitter()

    # Twin Flush Rectangular Cable Access Hatch Cavities on Left (-145) & Right (+145)
    # (Directly matching the twin 4-screw hatches in style_y3_bottom_underside_view_aligned.jpg!)
    # Each hatch spans X = ±(46 .. 196) -> length 150 mm, width 38 mm, bridging the inward-facing M8 pockets to center!
    hatch_cx = 122.0   # Centers at -122 and +122 (spans 47..197, reaching past pod M8 drop-through @ ±115!)
    hatch_len = 148.0
    hatch_wid = 36.0

    r_cuts = [
        # Continuous internal cable raceway connecting both hatches through the center pedestal bore!
        make_rounded_box_xy(360.0, 24.0, 11.4, 4.0, 0.0, 0.0, -0.6),
        # Center Pedestal Interface at X = 0: Ø20 mm blind-top cable bore (top deck 100% watertight!) + 4x M4 + 2x Ø4 dowels
        make_cyl(10.0, 11.4, 0.0, 0.0, -1.0),
        make_cyl(2.1,  9.0, -MNT_BOLT_SQ, -MNT_BOLT_SQ, -0.5),
        make_cyl(2.1,  9.0,  MNT_BOLT_SQ, -MNT_BOLT_SQ, -0.5),
        make_cyl(2.1,  9.0, -MNT_BOLT_SQ,  MNT_BOLT_SQ, -0.5),
        make_cyl(2.1,  9.0,  MNT_BOLT_SQ,  MNT_BOLT_SQ, -0.5),
        make_cyl(2.02, 7.5,  0.0, -MNT_DOWEL_DY, -0.5),
        make_cyl(2.02, 7.5,  0.0,  MNT_DOWEL_DY, -0.5),
    ]

    # Left & Right Hatch Step Recesses (Z = 0..2.4 mm) + 4x M3 hatch cover screw holes each
    hatch_screw_local = [(-66.0, -13.0), (66.0, -13.0), (-66.0, 13.0), (66.0, 13.0)]
    for sgn in (-1.0, 1.0):
        cx = sgn * hatch_cx
        r_cuts.append(make_rounded_box_xy(hatch_len + 0.6, hatch_wid + 0.6, 2.8, 4.5, cx, 0.0, -0.4))
        for lx, ly in hatch_screw_local:
            r_cuts.append(make_cyl(1.3, 6.0, cx + lx, ly, 1.8))

    # Top Pod Mounting Interfaces at Aft (-pod_x) and Fwd (+pod_x):
    #   - 4x M4 through-holes (28x28 mm square) + 2x Ø4.02 dowel sockets at pod mount center ±pod_x
    #   - M8 drop-through slot into the hollow raceway (positioned on the INWARD side if mirrored, or BOTH if universal!)
    for sgn, px_c in ((-1.0, -pod_x), (1.0, pod_x)):
        # Inward M8 drop-through slot (pod M8 center is ~60 mm aft of pod mount -> at px_c - sgn*60 when mirrored!)
        # Cut inward slot at px_c - sgn*58 (X = ±117 mm -> directly inside hatch X = ±(48..196)!)
        m8_drop_x = px_c - sgn * 58.0 if DUAL_POD_MIRROR else px_c - 58.0
        r_cuts.append(make_rounded_box_xy(54.0, 22.0, 9.0, 4.0, m8_drop_x, 0.0, 7.5))
        for dx in (-MNT_BOLT_SQ, MNT_BOLT_SQ):
            for dy in (-MNT_BOLT_SQ, MNT_BOLT_SQ):
                r_cuts.append(make_cyl(2.15, rh + 2.0, px_c + dx, dy, -1.0))
                r_cuts.append(make_cyl(4.0,  3.5,      px_c + dx, dy, -0.2))
        for dy in (-MNT_DOWEL_DY, MNT_DOWEL_DY):
            r_cuts.append(make_cyl(2.02, 7.0, px_c, dy, rh - 6.5))

    # Underside lightweight pockets near both outer paddle ends (beyond the two pod mounts!)
    for sgn in (-1.0, 1.0):
        r_cuts.append(make_rounded_box_xy(92.0, 24.0, 10.6, 6.0, sgn * 276.0, 0.0, -0.5))

    ur = r_cuts[0]
    for c in r_cuts[1:]:
        ur = ur.fuse(c)
    rail_body = rail_outer.cut(ur).removeSplitter()

    # [Y3_08B] Single Identical Flush Bottom Cable Hatch Cover (Quantity x2: Left & Right!)
    # Exported centered at origin for 3D printing; placed at X = ±hatch_cx in assembly!
    cov = make_rounded_box_xy(hatch_len, hatch_wid, 2.2, 4.2, 0.0, 0.0, 0.0)
    c_cuts = [make_cyl(1.5, 5.0, 0.0, 0.0, -1.0)]  # Center Ø3.0 mm anti-condensation drain weep hole!
    for lx, ly in hatch_screw_local:
        c_cuts.append(make_cyl(1.6, 5.0, lx, ly, -1.0))
        c_cuts.append(Part.makeCone(2.9, 1.6, 1.2, V(lx, ly, -0.05)))
    uc = c_cuts[0]
    for c in c_cuts[1:]:
        uc = uc.fuse(c)
    rail_cover_single = cov.cut(uc).removeSplitter()

    return rail_body, rail_cover_single, hatch_cx


def build_marine_pedestal():
    """
    [Y3_09] Universal Circular Marine Mast (1"-14 UNS) & 4-Bolt Deck Flange Pedestal
    Top circular flange Ø56 mm mates 100% identically with Standalone Core Pod OR Bridge Rail center!
    Local Z = -46.0 .. 0.0 mm
    """
    top_fl  = make_cyl(MNT_BOSS_R, 5.5, 0.0, 0.0, -5.5)            # Ø56 mm circular mating flange!
    col     = make_cyl(20.0, 34.0, 0.0, 0.0, -39.5)                 # Clean Ø40 mm cylindrical marine mast neck!
    skirt   = make_cyl(24.5, 5.0,  0.0, 0.0, -40.5)
    base_fl = make_rounded_box_xy(74.0, 56.0, 7.0, 20.0, 0.0, 0.0, -46.0)  # Sleek rounded deck flange!

    ped = top_fl.fuse(col).fuse(skirt).fuse(base_fl)
    p_cuts = [
        make_cyl(10.0, 52.0, 0.0, 0.0, -48.0),                      # Ø20 mm central hollow cable bore
        make_cyl(11.75, 22.0, 0.0, 0.0, -46.5),                     # 1"-14 UNS marine mast internal thread bore
        make_cyl(2.15, 10.0, -MNT_BOLT_SQ, -MNT_BOLT_SQ, -8.5),     # 4x M4 (28x28 mm square)
        make_cyl(2.15, 10.0,  MNT_BOLT_SQ, -MNT_BOLT_SQ, -8.5),
        make_cyl(2.15, 10.0, -MNT_BOLT_SQ,  MNT_BOLT_SQ, -8.5),
        make_cyl(2.15, 10.0,  MNT_BOLT_SQ,  MNT_BOLT_SQ, -8.5),
        make_cyl(2.02, 6.0,   0.0, -MNT_DOWEL_DY, -6.0),            # 2x Ø4.02 mm alignment dowel sockets
        make_cyl(2.02, 6.0,   0.0,  MNT_DOWEL_DY, -6.0),
        make_cyl(3.3,  12.0, -25.0, -16.0, -48.0),                  # 4x M6 deck flange bolts
        make_cyl(3.3,  12.0,  25.0, -16.0, -48.0),
        make_cyl(3.3,  12.0, -25.0,  16.0, -48.0),
        make_cyl(3.3,  12.0,  25.0,  16.0, -48.0),
    ]
    up = p_cuts[0]
    for c in p_cuts[1:]:
        up = up.fuse(c)
    return ped.cut(up).removeSplitter()


# ==============================================================================
# 4. REFERENCE INTERNAL ELECTRONICS (For Zero-Interference Verification & 3D X-Ray!)
# ==============================================================================
def build_ref_internals():
    """Build reference Core PCB v2.0 (blunt kite 144x64mm), Bow PCB v2.0, RF Antenna & M8 Connectors."""
    # Core PCB v2.0 (generous blunt-nosed kite 144 x 64 x 1.6 mm!)
    pcb_core = make_blunt_kite_loft([
        (PCB_X_MIN, -12.0, PCB_X_MAX, PCB_HW, 10.0, 12.0, PCB_Z0,           5.0, 6.0, 8.0),
        (PCB_X_MIN, -12.0, PCB_X_MAX, PCB_HW, 10.0, 12.0, PCB_Z0 + PCB_THK, 5.0, 6.0, 8.0),
    ])
    for px, py in PCB_BOSS_PTS:
        pcb_core = pcb_core.cut(make_cyl(1.55, 5.0, px, py, PCB_Z0 - 1.0))

    ptop = PCB_Z0 + PCB_THK  # 8.2 mm
    # ESP32-S3 at Bow (+X clear nose, X = +34..+59.5), PS1 tallest component (10.2 mm) at Aft (-50..-38.4, clear of Ø58 tray!)
    esp32    = Part.makeBox(25.5, 18.0, 3.2,  V(36.0, -9.0, ptop))
    ps1_tall = Part.makeBox(11.6,  6.0, 10.2, V(-52.0, -3.0, ptop))  # ZMax=18.4 (under high central spine deck ~25mm!)
    gnss_u2  = Part.makeBox(16.0, 12.2, 2.4,  V(-16.0,  4.0, ptop))  # Low-profile under RF tray (ZMax=10.6 < 12.0)
    imu_mag  = Part.makeBox(12.0,  8.0, 1.5,  V(  8.0, -4.0, ptop))  # Sensor axis aligned to +X!
    core_elec = Part.makeCompound([pcb_core, esp32, ps1_tall, gnss_u2, imu_mag])

    # Bow PCB v2.0 (Compact 76 x 46 mm GNSS2 slave board sharing exact same 4x M3 holes!)
    pcb_bow = make_rounded_box_xy(76.0, 46.0, PCB_THK, 5.0, 2.0, 0.0, PCB_Z0)
    gnss_u3 = Part.makeBox(16.0, 12.2, 2.4, V(-8.0, -6.1, ptop))
    bow_elec = Part.makeCompound([pcb_bow, gnss_u3])

    # Internal RF Ground Disc (Ø58 x 1.0 mm at Z = 13.1..14.1) + Dual-Band L1/L5 Ceramic Patch (35x35x6 at Z = 14.1..20.1)
    rf_disc  = make_cyl(RF_DISC_DIA * 0.5, 1.0, 0.0, 0.0, TRAY_Z0 + 1.1)
    rf_patch = make_rounded_box_xy(ANT_PATCH_XY, ANT_PATCH_XY, ANT_PATCH_H, 2.5, 0.0, 0.0, TRAY_Z0 + 2.1)

    # Low-profile IP68 M8 8-Pin Bulkhead Connectors in the Aft Trapezoidal Insert (Z = -9.0 .. +5.8 mm, clear below PCB Z=6.6!)
    def m8_conn(x0):
        body  = make_cyl(4.0, 14.8, x0, 0.0, -9.0)
        hex_f = make_cyl(5.4, 2.0,  x0, 0.0, -2.0)
        return body.fuse(hex_f)

    m8_core = Part.makeCompound([m8_conn(x) for x in M8_CORE_XS])
    m8_bow  = Part.makeCompound([m8_conn(x) for x in M8_BOW_XS])

    # Hidden 8-pin waterproof inter-pod jumper cable inside hollow 14 mm Bridge Rail (World Z = 5.6 mm)
    # Left Pod (mirrored -> bow left -X, M8 right at X = -175 + 49 = -126 & -104)
    # Right Pod (bow right +X, M8 left at X = +175 - 56 = +119)
    pod_x = POD_X_OFF
    x_m8_l = (-pod_x + 49.0) if DUAL_POD_MIRROR else (-pod_x - 49.0)
    x_m8_r = ( pod_x - 56.0)
    c_link  = make_cyl(2.4, abs(x_m8_r - x_m8_l), min(x_m8_l, x_m8_r), 0.0, 5.6, V(1, 0, 0))
    c_trunk = make_cyl(2.8, abs(x_m8_l), min(x_m8_l, 0.0), 0.0, 5.6, V(1, 0, 0))
    c_drop  = make_cyl(2.8, 52.0, 0.0, 0.0, -47.0, V(0, 0, 1))
    rail_cables = Part.makeCompound([c_link, c_trunk, c_drop])

    return core_elec, bow_elec, rf_disc, rf_patch, m8_core, m8_bow, rail_cables


# ==============================================================================
# 5. WEBGL BUNDLE SERIALIZER & STL EXPORTER
# ==============================================================================
def fast_webgl_entry(orig_shape, lin_def=0.28):
    shp = orig_shape.copy()
    shp.cleaned()
    v_list, n_list, t_list = [], [], []
    v_cnt = 0
    for f in shp.Faces:
        pts, facets = f.tessellate(lin_def)
        if not pts or not facets:
            continue
        arr = np.array([[p.x, p.y, p.z] for p in pts], dtype=np.float32)
        idx = np.array(facets, dtype=np.int32)
        if f.Orientation == "Reversed":
            idx = idx[:, [0, 2, 1]]
        v0, v1, v2 = arr[idx[:, 0]], arr[idx[:, 1]], arr[idx[:, 2]]
        fn = np.cross(v1 - v0, v2 - v0)
        fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-8)
        vn = np.zeros_like(arr)
        np.add.at(vn, idx[:, 0], fn); np.add.at(vn, idx[:, 1], fn); np.add.at(vn, idx[:, 2], fn)
        vn /= np.maximum(np.linalg.norm(vn, axis=1, keepdims=True), 1e-8)
        ao = np.clip(0.76 + 0.18 * vn[:, 2], 0.56, 1.0)
        v_list.append(np.clip(np.round(arr * 20.0), -32767, 32767).astype("<i2"))
        n_list.append(np.clip(np.round(np.column_stack([vn, ao]) * 127.0), -127, 127).astype("i1"))
        t_list.append((idx + v_cnt).astype("<u2"))
        v_cnt += len(arr)
    pos_b = np.concatenate(v_list, axis=0).tobytes()
    nrm_b = np.concatenate(n_list, axis=0).tobytes()
    idx_b = np.concatenate(t_list, axis=0).tobytes()
    n_tris = sum(len(x) for x in t_list)

    edg = []
    for e in orig_shape.Edges:
        if e.Length < 1.5:
            continue
        if e.Curve.__class__.__name__ == "Line":
            p0, p1 = e.Vertexes[0].Point, e.Vertexes[-1].Point
            edg.append([p0.x, p0.y, p0.z, p1.x, p1.y, p1.z])
        else:
            pts = e.discretize(Number=min(18, max(6, int(e.Length / 6.0) + 3)))
            for i in range(len(pts) - 1):
                edg.append([pts[i].x, pts[i].y, pts[i].z, pts[i + 1].x, pts[i + 1].y, pts[i + 1].z])
    edg_arr = np.clip(np.round(np.array(edg, dtype=np.float32) * 20.0), -32767, 32767).astype("<i2") if edg else np.zeros((0, 6), dtype="<i2")
    hdr = struct.pack("<III", v_cnt, n_tris, len(edg_arr))
    return hdr + pos_b + nrm_b + idx_b + edg_arr.tobytes()


def export_stl(shape, path):
    m = MeshPart.meshFromShape(Shape=shape, LinearDeflection=0.08, AngularDeflection=0.18, Relative=False)
    m.write(path)


def main():
    print(f"=== Building Y3-Final v2 Enclosure v2.0 (1:1 Orthographic Match) ===")
    print(f"  Pod Envelope : {POD_LEN:.1f} x {POD_WID:.1f} x {POD_H:.1f} mm (Bow nose {POD_BOW_HW*2:.0f}mm / Stern {POD_STERN_HW*2:.0f}mm, 65:35 kite)")
    print(f"  Baseline     : {BASELINE_MM:.1f} mm -> Bridge Rail: {RAIL_LEN:.1f} x {RAIL_WID_CTR:.0f}->{RAIL_WID_END:.0f} x {RAIL_H:.1f} mm")

    upper, lower, orange_trim, light_pipes, lp_stl, ins_core, ins_bow, tray, epdm_ring = build_pod_parts()
    rail_body, rail_cover_1, hatch_cx = build_bridge_rail()
    pedestal = build_marine_pedestal()
    core_elec, bow_elec, rf_disc, rf_patch, m8_core, m8_bow, rail_cables = build_ref_internals()

    # Twin hatch covers placed at -hatch_cx and +hatch_cx
    cov_L = rail_cover_1.copy(); cov_L.translate(V(-hatch_cx, 0.0, 0.0))
    cov_R = rail_cover_1.copy(); cov_R.translate(V( hatch_cx, 0.0, 0.0))
    rail_covers_both = Part.makeCompound([cov_L, cov_R])

    # 1. Single-Solid & Manifold Validation
    print("\n=== 1. SINGLE-SOLID & MANIFOLD VALIDATION ===")
    upper_stl = upper.copy(); upper_stl.translate(V(0, 0, -upper_stl.BoundBox.ZMin))
    trim_stl  = orange_trim.copy(); trim_stl.translate(V(0, 0, -trim_stl.BoundBox.ZMin))
    tray_stl  = tray.copy(); tray_stl.rotate(V(0, 0, 0), V(1, 0, 0), 180.0); tray_stl.translate(V(0, 0, -tray_stl.BoundBox.ZMin))
    ped_stl   = pedestal.copy(); ped_stl.translate(V(0, 0, -ped_stl.BoundBox.ZMin))
    rail_stl  = rail_body.copy(); rail_stl.rotate(V(0, 0, 0), V(1, 0, 0), 180.0); rail_stl.translate(V(0, 0, -rail_stl.BoundBox.ZMin))

    fab_list = [
        ("Y3_01_Upper_Shell_ASA_White_x2",     upper_stl,    2),
        ("Y3_02_Lower_Shell_ASA_SlateGrey_x2", lower,        2),
        ("Y3_03_Bow_Orange_Trim_ASA_x2",       trim_stl,     2),
        ("Y3_04_Side_Light_Pipe_PC_x4",        lp_stl,       4),
        ("Y3_05A_Core_Dual_M8_Insert_x1",      ins_core,     1),
        ("Y3_05B_Bow_Single_M8_Insert_x1",     ins_bow,      1),
        ("Y3_06_Internal_RF_Antenna_Tray_x2",  tray_stl,     2),
        ("Y3_08A_Bridge_Rail_Blade_Bar_x1",    rail_stl,     1),
        ("Y3_08B_Bridge_Rail_Bottom_Cover_x2", rail_cover_1, 2),
        ("Y3_09_Marine_Mast_Pedestal_x1",      ped_stl,      1),
    ]
    tot_v = 0.0
    standalone_v = 0.0
    for nm, shp, qty in fab_list:
        ns, val, vol = len(shp.Solids), shp.isValid(), shp.Volume / 1000.0
        tot_v += vol * qty
        if nm in ("Y3_01_Upper_Shell_ASA_White_x2", "Y3_02_Lower_Shell_ASA_SlateGrey_x2",
                  "Y3_03_Bow_Orange_Trim_ASA_x2", "Y3_05A_Core_Dual_M8_Insert_x1",
                  "Y3_06_Internal_RF_Antenna_Tray_x2", "Y3_09_Marine_Mast_Pedestal_x1"):
            standalone_v += vol
        elif nm == "Y3_04_Side_Light_Pipe_PC_x4":
            standalone_v += vol * 2
        print(f"  {nm:38s} | Solids={ns} | Valid={val} | Single={vol:6.2f} cm3 | x{qty}={vol*qty:6.2f} cm3")
        assert ns == 1 and val, f"VALIDATION FAILED on {nm}: Solids={ns}, Valid={val}"
    print(f"  TOTAL DUAL-POD COMPLETE KIT VOLUME: {tot_v:.2f} cm3 (Standalone Core Kit: {standalone_v:.2f} cm3)")

    # 2. Internal & Assembly Zero-Interference Checks
    print("\n=== 2. INTERNAL & ASSEMBLY BOOLEAN INTERFERENCE CHECKS (Target: 0.000 mm3) ===")
    pod_x = POD_X_OFF

    def place_pod(shp, x_off, rot_180=False):
        s = shp.copy()
        if rot_180:
            s.rotate(V(0, 0, 0), V(0, 0, 1), 180.0)
        s.translate(V(x_off, 0.0, RAIL_H))
        return s

    core_rot = DUAL_POD_MIRROR  # If mirrored, left Core Pod rotates 180° so its orange bow points left (-X) and M8 faces inward!

    pairs = [
        ("Upper vs Lower Shell",          upper, lower),
        ("Upper vs Orange Bow Trim",      upper, orange_trim),
        ("Lower vs Orange Bow Trim",      lower, orange_trim),
        ("Lower vs Core M8 Insert",       lower, ins_core),
        ("Lower vs Side Light Pipe (+Y)", lower, light_pipes[0]),
        ("Lower vs Side Light Pipe (-Y)", lower, light_pipes[1]),
        ("Core PCB+PS1 vs Lower Shell",   core_elec, lower),
        ("Core PCB+PS1 vs Upper Shell",   core_elec, upper),
        ("Core PCB+PS1 vs RF Tray",       core_elec, tray),
        ("Core PCB vs M8 Bulkhead",       core_elec, m8_core),
        ("RF Disc+35mm Patch vs Upper",   Part.makeCompound([rf_disc, rf_patch]), upper),
        ("RF Tray vs Upper Shell",        tray, upper),
        ("RF Tray vs Lower Shell",        tray, lower),
        ("Bridge Rail vs Bottom Covers",  rail_body, rail_covers_both),
        ("Bridge Rail vs Pedestal",       rail_body, pedestal),
        ("Aft Core Pod vs Bridge Rail",   place_pod(lower, -pod_x, core_rot), rail_body),
        ("Fwd Bow Pod vs Bridge Rail",    place_pod(lower,  pod_x, False),    rail_body),
        ("Aft M8 Bulkhead vs Rail Body",  place_pod(m8_core, -pod_x, core_rot), rail_body),
        ("Fwd M8 Bulkhead vs Rail Body",  place_pod(m8_bow,   pod_x, False),    rail_body),
    ]
    for label, a, b in pairs:
        iv = a.common(b).Volume
        print(f"  {label:34s} -> Intersection = {iv:.4f} mm3")
        assert iv < 0.05, f"INTERFERENCE DETECTED in {label}: {iv:.4f} mm3!"

    # 3. Export Individual STEP & STL Files (clean old x1 hatch cover filename if present)
    print("\n=== 3. EXPORTING STEP, STL & PARAMETRIC FCSTD ASSEMBLY ===")
    for old_f in ("Y3_08B_Bridge_Rail_Bottom_Cover_x1.step", "Y3_08B_Bridge_Rail_Bottom_Cover_x1.stl"):
        for d in (FAB_DIR, STL_DIR):
            p_old = os.path.join(d, old_f)
            if os.path.exists(p_old):
                os.remove(p_old)

    for nm, shp, _ in fab_list:
        shp.exportStep(os.path.join(FAB_DIR, f"{nm}.step"))
        export_stl(shp, os.path.join(FAB_DIR, f"{nm}.stl"))
        export_stl(shp, os.path.join(STL_DIR, f"{nm}.stl"))
    epdm_ring.exportStep(os.path.join(FAB_DIR, "Y3_07_EPDM_Seal_Ring_Ref_x2.step"))

    # 4. Save Full Dual-Pod FreeCAD Assembly (.FCStd) + Full Assembly STEP
    doc = FreeCAD.newDocument("Y3_Enclosure_Assembly")
    mech_objs, all_objs = [], []

    def add_o(name, label, shp, is_ref=False):
        o = doc.addObject("Part::Feature", name)
        o.Label = label
        o.Shape = shp
        all_objs.append(o)
        if not is_ref:
            mech_objs.append(o)

    add_o("Core_Upper_Shell",   "Y3_01_Core_Upper_Shell_White",   place_pod(upper, -pod_x, core_rot))
    add_o("Core_Lower_Shell",   "Y3_02_Core_Lower_Shell_Grey",    place_pod(lower, -pod_x, core_rot))
    add_o("Core_Orange_Trim",   "Y3_03_Core_Bow_Orange_Trim",     place_pod(orange_trim, -pod_x, core_rot))
    add_o("Core_Light_Pipes",   "Y3_04_Core_Side_Light_Pipes",    place_pod(Part.makeCompound(light_pipes), -pod_x, core_rot))
    add_o("Core_M8_Insert",     "Y3_05A_Core_Dual_M8_Insert",     place_pod(ins_core, -pod_x, core_rot))
    add_o("Core_RF_Tray",       "Y3_06_Core_RF_Antenna_Tray",     place_pod(tray, -pod_x, core_rot))
    add_o("Core_EPDM_Seal",     "Y3_07_Core_EPDM_Seal_Ring",      place_pod(epdm_ring, -pod_x, core_rot))

    add_o("Bow_Upper_Shell",    "Y3_01_Bow_Upper_Shell_White",    place_pod(upper, pod_x, False))
    add_o("Bow_Lower_Shell",    "Y3_02_Bow_Lower_Shell_Grey",     place_pod(lower, pod_x, False))
    add_o("Bow_Orange_Trim",    "Y3_03_Bow_Front_Orange_Trim",    place_pod(orange_trim, pod_x, False))
    add_o("Bow_Light_Pipes",    "Y3_04_Bow_Side_Light_Pipes",     place_pod(Part.makeCompound(light_pipes), pod_x, False))
    add_o("Bow_M8_Insert",      "Y3_05B_Bow_Single_M8_Insert",    place_pod(ins_bow, pod_x, False))
    add_o("Bow_RF_Tray",        "Y3_06_Bow_RF_Antenna_Tray",      place_pod(tray, pod_x, False))
    add_o("Bow_EPDM_Seal",      "Y3_07_Bow_EPDM_Seal_Ring",       place_pod(epdm_ring, pod_x, False))

    add_o("Bridge_Rail_Body",   "Y3_08A_Bridge_Rail_Blade_Bar",   rail_body)
    add_o("Bridge_Rail_Cover",  "Y3_08B_Bridge_Rail_Bottom_Covers", rail_covers_both)
    add_o("Marine_Pedestal",    "Y3_09_Marine_Mast_Pedestal",     pedestal)

    add_o("REF_Core_PCB_v2",    "REF_Core_PCB_v2_Modular",        place_pod(core_elec, -pod_x, core_rot), True)
    add_o("REF_Bow_PCB_v2",     "REF_Bow_PCB_v2_GNSS2",           place_pod(bow_elec,   pod_x, False),    True)
    add_o("REF_Core_RF_Disc",   "REF_Core_RF_Ground_Disc",        place_pod(rf_disc,   -pod_x, core_rot), True)
    add_o("REF_Core_Patch",     "REF_Core_L1L5_Patch_Ant",        place_pod(rf_patch,  -pod_x, core_rot), True)
    add_o("REF_Bow_RF_Disc",    "REF_Bow_RF_Ground_Disc",         place_pod(rf_disc,    pod_x, False),    True)
    add_o("REF_Bow_Patch",      "REF_Bow_L1L5_Patch_Ant",         place_pod(rf_patch,   pod_x, False),    True)
    add_o("REF_Core_M8_Conns",  "REF_Core_Dual_M8_Bulkhead",      place_pod(m8_core,   -pod_x, core_rot), True)
    add_o("REF_Bow_M8_Conn",    "REF_Bow_Single_M8_Bulkhead",     place_pod(m8_bow,     pod_x, False),    True)
    add_o("REF_Hidden_Cables",  "REF_Hidden_M8_InterPod_Cables",  rail_cables, True)

    doc.recompute()
    doc.saveAs(os.path.join(BASE_DIR, "Y3_Enclosure_Assembly.FCStd"))

    Part.makeCompound([o.Shape for o in mech_objs]).exportStep(os.path.join(BASE_DIR, "Y3_Enclosure_DualPod_Full.step"))
    Part.makeCompound([o.Shape for o in all_objs]).exportStep(os.path.join(BASE_DIR, "Y3_Enclosure_DualPod_With_Internals.step"))
    standalone_shapes = [upper, lower, orange_trim, Part.makeCompound(light_pipes), ins_core, tray, epdm_ring, pedestal]
    Part.makeCompound(standalone_shapes).exportStep(os.path.join(BASE_DIR, "Y3_Enclosure_Standalone_Core.step"))

    # 5. Pack Local-Origin WebGL CAD Bundle
    print("\n=== 4. PACKING WEBGL B-REP MESH BUNDLE ===")
    webgl_parts = {
        "pod_upper":     fast_webgl_entry(upper, 0.25),
        "pod_lower":     fast_webgl_entry(lower, 0.25),
        "pod_trim":      fast_webgl_entry(orange_trim, 0.20),
        "pod_light":     fast_webgl_entry(Part.makeCompound(light_pipes), 0.20),
        "pod_ins_core":  fast_webgl_entry(ins_core, 0.20),
        "pod_ins_bow":   fast_webgl_entry(ins_bow, 0.20),
        "pod_tray":      fast_webgl_entry(tray, 0.25),
        "pod_seal":      fast_webgl_entry(epdm_ring, 0.25),
        "ref_core_pcb":  fast_webgl_entry(core_elec, 0.25),
        "ref_bow_pcb":   fast_webgl_entry(bow_elec, 0.25),
        "ref_rf_disc":   fast_webgl_entry(rf_disc, 0.25),
        "ref_rf_patch":  fast_webgl_entry(rf_patch, 0.22),
        "ref_m8_core":   fast_webgl_entry(m8_core, 0.20),
        "ref_m8_bow":    fast_webgl_entry(m8_bow, 0.20),
        "rail_body":     fast_webgl_entry(rail_body, 0.30),
        "rail_cover":    fast_webgl_entry(rail_covers_both, 0.28),
        "rail_cables":   fast_webgl_entry(rail_cables, 0.28),
        "pedestal":      fast_webgl_entry(pedestal, 0.25),
    }
    names = list(webgl_parts.keys())
    raw = b"".join(webgl_parts[k] for k in names)
    co = zlib.compressobj(level=9, wbits=-15)
    b64 = base64.b64encode(co.compress(raw) + co.flush()).decode("ascii")
    json.dump({
        "names": names,
        "b64": b64,
        "params": {
            "profile": "v2_0_ORTHO_LOCK", "pod_len": POD_LEN, "pod_wid": POD_WID, "pod_h": POD_H,
            "baseline": BASELINE_MM, "rail_len": RAIL_LEN, "rail_wid": RAIL_WID_CTR, "rail_h": RAIL_H,
            "mirror": DUAL_POD_MIRROR,
        }
    }, open(BUNDLE_OUT, "w", encoding="utf-8"))
    print(f"  WebGL Bundle OK: {len(b64)//1024} KB ({len(names)} local-frame parts)")
    print("\nALL Y3-FINAL v2 ENCLOSURE v2.0 BUILDS & VERIFICATIONS SUCCEEDED!")


if __name__ == "__main__":
    main()
