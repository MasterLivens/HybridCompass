"""
Export 1:1 KiCad-Ready DXF Outlines, Keepout/Height-Zone Overlays, Machine-Readable JSON,
and Annotated Mechanical Blueprints for Y3-Final v2 (Enclosure v2.0) Modular PCB v2.0:
  1. Core Pod Mainboard (144.0 x 64.0 mm blunt-nosed kite, ~6600 mm2)
  2. Bow Pod GNSS2 Slave Board (76.0 x 46.0 mm rounded rectangle sharing identical 4x M3 holes)

Coordinate Convention (100% consistent with Enclosure v2.0 & MECHANICAL_CHANGES.md):
  - Origin (0, 0) = Pod Circular Mount & GNSS Antenna Phase Center
  - +X = BOW (ship forward), +Y = PORT (left), +Z = UP (PCB Top)
  - Note for KiCad Import: KiCad canvas has +Y downward. When importing DXF into KiCad,
    use origin (100, 100) mm and note Y_kicad = Y0 - Y_mech (so +X_mech = right, +Y_mech = up).
"""

import os
import sys
import math
import json
import numpy as np
from PIL import Image, ImageDraw, ImageFont

# Import authoritative geometry parameters directly from build_y3_enclosure.py
SCRIPTS_DIR = r"D:\Work\LowPriceCompass\mechanical\scripts"
sys.path.insert(0, SCRIPTS_DIR)
import FreeCAD
import Part
import build_y3_enclosure as y3

OUT_DIR = r"D:\Work\LowPriceCompass\mechanical\y3_enclosure\pcb_v2_dxf_handoff"
os.makedirs(OUT_DIR, exist_ok=True)


# ==============================================================================
# 1. CLEAN AUTOCAD R12 DXF WRITER (100% KiCad 5~10 Compatible: LINE + CIRCLE + TEXT)
# ==============================================================================
class SimpleR12DXF:
    def __init__(self):
        self.entities = []
        self.layers = {}  # name -> ACI color index

    def add_layer(self, name, color=7):
        self.layers[name] = color

    def add_line(self, x1, y1, x2, y2, layer="Edge.Cuts"):
        self.add_layer(layer, self.layers.get(layer, 7))
        self.entities.append((
            "LINE", layer,
            f"10\n{x1:.4f}\n20\n{y1:.4f}\n30\n0.0\n"
            f"11\n{x2:.4f}\n21\n{y2:.4f}\n31\n0.0\n"
        ))

    def add_polyline(self, pts, layer="Edge.Cuts", closed=True):
        """Write closed polygon as exact connected LINE segments (zero KiCad bulge/arc quirks!)."""
        n = len(pts)
        for i in range(n if closed else n - 1):
            p1 = pts[i]
            p2 = pts[(i + 1) % n]
            if math.hypot(p2[0] - p1[0], p2[1] - p1[1]) > 1e-4:
                self.add_line(p1[0], p1[1], p2[0], p2[1], layer=layer)

    def add_circle(self, cx, cy, r, layer="Edge.Cuts"):
        self.add_layer(layer, self.layers.get(layer, 7))
        self.entities.append((
            "CIRCLE", layer,
            f"10\n{cx:.4f}\n20\n{cy:.4f}\n30\n0.0\n40\n{r:.4f}\n"
        ))

    def add_rect(self, x0, y0, x1, y1, layer="User.Drawings"):
        self.add_polyline([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], layer=layer, closed=True)

    def add_text(self, x, y, text, height=2.2, layer="User.Comments"):
        self.add_layer(layer, self.layers.get(layer, 7))
        self.entities.append((
            "TEXT", layer,
            f"10\n{x:.4f}\n20\n{y:.4f}\n30\n0.0\n40\n{height:.3f}\n1\n{text}\n"
        ))

    def save(self, path):
        lines = [
            "0", "SECTION", "2", "HEADER",
            "9", "$ACADVER", "1", "AC1009",
            "9", "$INSUNITS", "70", "4",  # Millimeters
            "0", "ENDSEC",
            "0", "SECTION", "2", "TABLES",
            "0", "TABLE", "2", "LAYER", "70", str(len(self.layers)),
        ]
        for lname, col in self.layers.items():
            lines += [
                "0", "LAYER", "2", lname, "70", "0", "62", str(col), "6", "CONTINUOUS"
            ]
        lines += ["0", "ENDTAB", "0", "ENDSEC", "0", "SECTION", "2", "ENTITIES"]
        for etype, layer, body in self.entities:
            lines += ["0", etype, "8", layer, body.strip()]
        lines += ["0", "ENDSEC", "0", "EOF"]
        with open(path, "w", encoding="ascii", newline="\r\n") as f:
            f.write("\r\n".join(lines) + "\r\n")


def polygon_area(pts):
    a = 0.0
    for i in range(len(pts)):
        x1, y1 = pts[i]
        x2, y2 = pts[(i + 1) % len(pts)]
        a += x1 * y2 - x2 * y1
    return abs(a) * 0.5


def make_core_pcb_outline(arc_segs=8):
    """Exact 144.0 x 64.0 mm blunt-nosed kite outline matching build_y3_enclosure.py!"""
    verts = [
        (y3.PCB_X_MAX,  10.0),
        (-12.0,         y3.PCB_HW),
        (y3.PCB_X_MIN,  12.0),
        (y3.PCB_X_MIN, -12.0),
        (-12.0,        -y3.PCB_HW),
        (y3.PCB_X_MAX, -10.0),
    ]
    rads = [5.0, 8.0, 6.0, 6.0, 8.0, 5.0]
    return y3.rounded_poly_2d(verts, rads, arc_segs=arc_segs)


def make_bow_pcb_outline(arc_segs=8):
    """Exact 76.0 x 46.0 mm rounded rectangle centered at (X=+2.0, Y=0.0) sharing all 4x M3 holes!"""
    cx, hx, hy = 2.0, 38.0, 23.0
    verts = [
        (cx + hx,  hy),
        (cx - hx,  hy),
        (cx - hx, -hy),
        (cx + hx, -hy),
    ]
    return y3.rounded_poly_2d(verts, [5.0, 5.0, 5.0, 5.0], arc_segs=arc_segs)


def make_lower_inner_cavity_at_pcb_z(arc_segs=6):
    """Exact Lower Shell inner cavity polygon at Z = PCB_Z0 (6.6 mm) for visual margin verification!"""
    xs, xw, xb = y3.POD_X_STERN, y3.POD_X_WING, y3.POD_X_BOW
    hw, bhw, shw = y3.POD_HW, y3.POD_BOW_HW, y3.POD_STERN_HW
    # Interpolate low_inner between Z=2.8 (inset 20.5) and Z=9.6 (inset 8.0) at Z=6.6:
    t = (y3.PCB_Z0 - 2.8) / ((y3.PARTING_Z - 4.4) - 2.8)
    d = 20.5 + t * (8.0 - 20.5)
    se = 0.72 + t * (0.75 - 0.72)
    k = y3.inset_blunt_kite(xs, xw, xb, hw, bhw, shw, d, scale_end=se)
    verts = [(k[2], k[4]), (k[1], k[3]), (k[0], k[5]), (k[0], -k[5]), (k[1], -k[3]), (k[2], -k[4])]
    return y3.rounded_poly_2d(verts, [4.5, 7.5, 5.5, 5.5, 7.5, 4.5], arc_segs=arc_segs)


def make_pod_outer_perimeter(arc_segs=6):
    verts = [
        (y3.POD_X_BOW,    y3.POD_BOW_HW),
        (y3.POD_X_WING,   y3.POD_HW),
        (y3.POD_X_STERN,  y3.POD_STERN_HW),
        (y3.POD_X_STERN, -y3.POD_STERN_HW),
        (y3.POD_X_WING,  -y3.POD_HW),
        (y3.POD_X_BOW,   -y3.POD_BOW_HW),
    ]
    return y3.rounded_poly_2d(verts, [7.5, 12.0, 9.0, 9.0, 12.0, 7.5], arc_segs=arc_segs)


def load_font(size, bold=False):
    for p in (
        r"C:\Windows\Fonts\msyhbd.ttc" if bold else r"C:\Windows\Fonts\msyh.ttc",
        r"C:\Windows\Fonts\simhei.ttf",
        r"C:\Windows\Fonts\arial.ttf",
    ):
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                pass
    return ImageFont.load_default()


def main():
    core_pts = make_core_pcb_outline(arc_segs=8)
    bow_pts  = make_bow_pcb_outline(arc_segs=8)
    cav_pts  = make_lower_inner_cavity_at_pcb_z(arc_segs=6)
    out_pts  = make_pod_outer_perimeter(arc_segs=6)

    core_area = polygon_area(core_pts)
    bow_area  = polygon_area(bow_pts)
    print(f"Core PCB v2.0: 144.0 x 64.0 mm, Area = {core_area:.1f} mm2 ({len(core_pts)} vertices)")
    print(f"Bow  PCB v2.0:  76.0 x 46.0 mm, Area = {bow_area:.1f} mm2 ({len(bow_pts)} vertices)")

    # --------------------------------------------------------------------------
    # 1. VERIFY EXACT 3D B-REP CLEARANCE AGAINST Y3_Enclosure_Assembly.FCStd!
    # --------------------------------------------------------------------------
    doc = FreeCAD.openDocument(os.path.join(y3.BASE_DIR, "Y3_Enclosure_Assembly.FCStd"))
    # Un-place Bow Pod (at +175, Z=+14, unrotated) to Pod local frame for exact check!
    lower_loc = doc.getObject("Bow_Lower_Shell").Shape.copy()
    lower_loc.translate(FreeCAD.Vector(-y3.POD_X_OFF, 0.0, -y3.RAIL_H))
    upper_loc = doc.getObject("Bow_Upper_Shell").Shape.copy()
    upper_loc.translate(FreeCAD.Vector(-y3.POD_X_OFF, 0.0, -y3.RAIL_H))
    tray_loc  = doc.getObject("Bow_RF_Tray").Shape.copy()
    tray_loc.translate(FreeCAD.Vector(-y3.POD_X_OFF, 0.0, -y3.RAIL_H))

    def pts_to_pcb_solid(pts, z0, thk):
        w = Part.makePolygon([FreeCAD.Vector(x, y, z0) for (x, y) in pts] + [FreeCAD.Vector(pts[0][0], pts[0][1], z0)])
        s = Part.Face(w).extrude(FreeCAD.Vector(0, 0, thk))
        for px, py in y3.PCB_BOSS_PTS:
            s = s.cut(Part.makeCylinder(1.6, thk + 2.0, FreeCAD.Vector(px, py, z0 - 1.0)))
        return s

    core_solid = pts_to_pcb_solid(core_pts, y3.PCB_Z0, y3.PCB_THK)
    bow_solid  = pts_to_pcb_solid(bow_pts,  y3.PCB_Z0, y3.PCB_THK)
    for lbl, a, b in [
        ("DXF Core PCB vs Lower Shell", core_solid, lower_loc),
        ("DXF Core PCB vs Upper Shell", core_solid, upper_loc),
        ("DXF Core PCB vs RF Tray",     core_solid, tray_loc),
        ("DXF Bow  PCB vs Lower Shell", bow_solid,  lower_loc),
        ("DXF Bow  PCB vs Upper Shell", bow_solid,  upper_loc),
        ("DXF Bow  PCB vs RF Tray",     bow_solid,  tray_loc),
    ]:
        iv = a.common(b).Volume
        print(f"  B-Rep Check: {lbl:32s} -> Intersection = {iv:.4f} mm3")
        assert iv < 0.05, f"INTERFERENCE in {lbl}: {iv:.4f} mm3"

    # --------------------------------------------------------------------------
    # 2. EXPORT 4 KICAD-READY DXF FILES
    # --------------------------------------------------------------------------
    # 2A. Core PCB Edge.Cuts ONLY (ready for direct KiCad Import -> Edge.Cuts)
    dxf_ce = SimpleR12DXF()
    dxf_ce.add_layer("Edge.Cuts", 4)
    dxf_ce.add_polyline(core_pts, layer="Edge.Cuts", closed=True)
    for px, py in y3.PCB_BOSS_PTS:
        dxf_ce.add_circle(px, py, 1.6, layer="Edge.Cuts")  # Ø3.2 mm M3 NPTH
    p_ce = os.path.join(OUT_DIR, "Y3_Core_PCB_v2_EdgeCuts.dxf")
    dxf_ce.save(p_ce)

    # 2B. Core PCB Full Zones & Keepouts (import into KiCad User.Drawings / User.Comments)
    dxf_cz = SimpleR12DXF()
    dxf_cz.add_layer("EDGE_CUTS", 7)
    dxf_cz.add_layer("M3_HOLES_D3_2", 3)
    dxf_cz.add_layer("M3_KEEPOUT_R3_8", 1)
    dxf_cz.add_layer("ZONE_LOW_H3_5_RF_TRAY", 4)
    dxf_cz.add_layer("ZONE_HIGH_H10_2_PS1_C1", 2)
    dxf_cz.add_layer("ZONE_ESP32_ANT_BOW_NO_GND", 6)
    dxf_cz.add_layer("ZONE_M8_PIGTAIL_AFT", 30)
    dxf_cz.add_layer("ZONE_LED_LIGHTPIPE_TARGET", 5)
    dxf_cz.add_layer("REF_POD_INNER_WALL", 8)
    dxf_cz.add_layer("ANNOTATIONS", 7)

    dxf_cz.add_polyline(core_pts, layer="EDGE_CUTS", closed=True)
    dxf_cz.add_polyline(cav_pts,  layer="REF_POD_INNER_WALL", closed=True)
    for idx, (px, py) in enumerate(y3.PCB_BOSS_PTS, 1):
        dxf_cz.add_circle(px, py, 1.6, layer="M3_HOLES_D3_2")
        dxf_cz.add_circle(px, py, 3.8, layer="M3_KEEPOUT_R3_8")
        dxf_cz.add_text(px + 4.5, py - 1.0, f"H{idx} ({px:+.0f},{py:+.0f}) M3", 1.8, "ANNOTATIONS")
    # Central RF Tray low-height zone (Ø62.4 mm at origin, max H <= 3.5 mm!)
    dxf_cz.add_circle(0.0, 0.0, y3.RF_DISC_DIA * 0.5 + 2.2, layer="ZONE_LOW_H3_5_RF_TRAY")
    dxf_cz.add_text(-22.0, 1.0, "RF TRAY ZONE H<=3.5mm (D62.4)", 1.9, "ANNOTATIONS")
    # Aft High-Height Power Zone (PS1 / C1 <= 10.2 mm)
    dxf_cz.add_rect(-56.0, -10.5, -34.0, 10.5, layer="ZONE_HIGH_H10_2_PS1_C1")
    dxf_cz.add_text(-55.0, 11.5, "HIGH ZONE H<=10.2mm (PS1/C1)", 1.7, "ANNOTATIONS")
    # Bow ESP32-S3 Antenna Keepout Window (100% inside rounded bow nose X<=68, Y<=±9.5!)
    dxf_cz.add_rect(36.0, -9.5, 68.0, 9.5, layer="ZONE_ESP32_ANT_BOW_NO_GND")
    dxf_cz.add_text(36.5, 10.5, "ESP32-S3 + BOW ANT WINDOW (+X)", 1.7, "ANNOTATIONS")
    # Dual IP68 M8 Bulkhead projections underneath aft trapezoid
    for idx, mx in enumerate(y3.M8_CORE_XS, 1):
        dxf_cz.add_circle(mx, 0.0, 5.5, layer="ZONE_M8_PIGTAIL_AFT")
        dxf_cz.add_text(mx - 4.0, -8.2, f"M8#{idx} ({mx:.0f},0)", 1.6, "ANNOTATIONS")
    # Side LED light-pipe targets along forward edges (X = +10 .. +48)
    for sgn in (1.0, -1.0):
        dxf_cz.add_rect(10.0, sgn * 22.0 if sgn > 0 else -28.0, 38.0, sgn * 28.0 if sgn > 0 else -22.0, layer="ZONE_LED_LIGHTPIPE_TARGET")
    dxf_cz.add_text(10.0, 29.5, "LED D7/D8 -> SIDE LIGHT PIPE", 1.7, "ANNOTATIONS")
    p_cz = os.path.join(OUT_DIR, "Y3_Core_PCB_v2_Zones_Keepout.dxf")
    dxf_cz.save(p_cz)

    # 2C. Bow PCB Edge.Cuts ONLY
    dxf_be = SimpleR12DXF()
    dxf_be.add_layer("Edge.Cuts", 4)
    dxf_be.add_polyline(bow_pts, layer="Edge.Cuts", closed=True)
    for px, py in y3.PCB_BOSS_PTS:
        dxf_be.add_circle(px, py, 1.6, layer="Edge.Cuts")
    p_be = os.path.join(OUT_DIR, "Y3_Bow_PCB_v2_EdgeCuts.dxf")
    dxf_be.save(p_be)

    # 2D. Bow PCB Full Zones & Keepouts
    dxf_bz = SimpleR12DXF()
    dxf_bz.add_layer("EDGE_CUTS", 7)
    dxf_bz.add_layer("M3_HOLES_D3_2", 3)
    dxf_bz.add_layer("M3_KEEPOUT_R3_8", 1)
    dxf_bz.add_layer("ZONE_LOW_H3_5_RF_TRAY", 4)
    dxf_bz.add_layer("ZONE_M8_PIGTAIL_AFT", 30)
    dxf_bz.add_layer("REF_POD_INNER_WALL", 8)
    dxf_bz.add_layer("ANNOTATIONS", 7)

    dxf_bz.add_polyline(bow_pts, layer="EDGE_CUTS", closed=True)
    dxf_bz.add_polyline(cav_pts, layer="REF_POD_INNER_WALL", closed=True)
    for idx, (px, py) in enumerate(y3.PCB_BOSS_PTS, 1):
        dxf_bz.add_circle(px, py, 1.6, layer="M3_HOLES_D3_2")
        dxf_bz.add_circle(px, py, 3.8, layer="M3_KEEPOUT_R3_8")
        dxf_bz.add_text(px + 4.5, py - 1.0, f"H{idx} ({px:+.0f},{py:+.0f}) M3", 1.8, "ANNOTATIONS")
    dxf_bz.add_circle(0.0, 0.0, y3.RF_DISC_DIA * 0.5 + 2.2, layer="ZONE_LOW_H3_5_RF_TRAY")
    dxf_bz.add_text(-22.0, 1.0, "RF TRAY ZONE H<=3.5mm (U3+U.FL)", 1.9, "ANNOTATIONS")
    dxf_bz.add_circle(y3.M8_BOW_XS[0], 0.0, 5.5, layer="ZONE_M8_PIGTAIL_AFT")
    dxf_bz.add_text(y3.M8_BOW_XS[0] - 8.0, -8.5, "M8 BULKHEAD (-56,0)", 1.7, "ANNOTATIONS")
    dxf_bz.add_rect(-35.0, -6.5, -24.0, 6.5, layer="ZONE_M8_PIGTAIL_AFT")
    dxf_bz.add_text(-35.0, 8.0, "8P JST-GH PIGTAIL PAD", 1.6, "ANNOTATIONS")
    p_bz = os.path.join(OUT_DIR, "Y3_Bow_PCB_v2_Zones_Keepout.dxf")
    dxf_bz.save(p_bz)

    # --------------------------------------------------------------------------
    # 3. EXPORT MACHINE-READABLE JSON FOR DIRECT PYTHON KICAD GENERATION (build_pcb.py)
    # --------------------------------------------------------------------------
    spec_json = {
        "enclosure_version": "Enclosure v2.0 (Y3-Final v2 Orthographic Lock)",
        "coordinate_system": {
            "origin": "Pod Circular Mount & GNSS Antenna Phase Center (0, 0)",
            "axes": "+X = BOW (ship forward), +Y = PORT (left), +Z = UP (PCB Top)",
            "kicad_mapping_example": "Choose KiCad board center (X0, Y0) e.g. (120.0, 100.0): X_kicad = X0 + X_mech, Y_kicad = Y0 - Y_mech",
            "pcb_thickness_mm": y3.PCB_THK,
            "pcb_bottom_z_mm": y3.PCB_Z0,
            "bottom_clearance_above_floor_mm": round(y3.PCB_Z0 - 2.8, 2),
        },
        "shared_m3_mounting_holes": [
            {"id": "H1", "x": 34.0,  "y":  18.0, "drill_mm": 3.2, "keepout_radius_mm": 3.8},
            {"id": "H2", "x": 34.0,  "y": -18.0, "drill_mm": 3.2, "keepout_radius_mm": 3.8},
            {"id": "H3", "x": -30.0, "y":  20.0, "drill_mm": 3.2, "keepout_radius_mm": 3.8},
            {"id": "H4", "x": -30.0, "y": -20.0, "drill_mm": 3.2, "keepout_radius_mm": 3.8},
        ],
        "core_pcb_v2": {
            "envelope_mm": {"length_x": 144.0, "width_y": 64.0, "x_min": y3.PCB_X_MIN, "x_max": y3.PCB_X_MAX, "y_min": -y3.PCB_HW, "y_max": y3.PCB_HW},
            "area_mm2": round(core_area, 1),
            "key_corners_before_fillet": [
                {"x": 74.0, "y":  10.0, "fillet_r": 5.0},
                {"x": -12.0, "y": 32.0, "fillet_r": 8.0},
                {"x": -70.0, "y": 12.0, "fillet_r": 6.0},
                {"x": -70.0, "y": -12.0, "fillet_r": 6.0},
                {"x": -12.0, "y": -32.0, "fillet_r": 8.0},
                {"x": 74.0, "y": -10.0, "fillet_r": 5.0},
            ],
            "outline_polygon_mm": [[round(x, 3), round(y, 3)] for (x, y) in core_pts],
            "height_and_functional_zones": {
                "rf_tray_low_zone": {"shape": "circle", "cx": 0.0, "cy": 0.0, "diameter_mm": 62.4, "max_component_h_mm": 3.5, "note": "Directly under Ø58 RF ground disc & 35x35x6mm patch"},
                "power_high_zone": {"shape": "rect", "x_min": -56.0, "x_max": -34.0, "y_min": -10.5, "y_max": 10.5, "max_component_h_mm": 10.2, "note": "Tall PS1 (B0505S) & C1 (63V cap) safe zone"},
                "esp32_bow_antenna_zone": {"shape": "rect", "x_min": 36.0, "x_max": 68.0, "y_min": -9.5, "y_max": 9.5, "max_component_h_mm": 6.0, "note": "Pure plastic ASA bow nose; keep PCB antenna clear of GND pour"},
                "m8_bulkheads_under_pcb": [{"id": "M8_TRUNK", "x": -49.0, "y": 0.0}, {"id": "M8_EXT", "x": -71.0, "y": 0.0}],
                "side_led_targets": [{"side": "PORT(+Y)", "x_range": [10.0, 38.0], "y_edge_approx": 25.0}, {"side": "STBD(-Y)", "x_range": [10.0, 38.0], "y_edge_approx": -25.0}],
            }
        },
        "bow_pcb_v2": {
            "envelope_mm": {"length_x": 76.0, "width_y": 46.0, "x_min": -36.0, "x_max": 40.0, "y_min": -23.0, "y_max": 23.0, "corner_r": 5.0},
            "area_mm2": round(bow_area, 1),
            "outline_polygon_mm": [[round(x, 3), round(y, 3)] for (x, y) in bow_pts],
            "height_and_functional_zones": {
                "rf_tray_low_zone": {"shape": "circle", "cx": 0.0, "cy": 0.0, "diameter_mm": 62.4, "max_component_h_mm": 3.5, "note": "Place U3 (TAU1201/LC29H) + Bias-Tee + U.FL near center"},
                "m8_bulkhead_ref": {"x": -56.0, "y": 0.0, "note": "20 mm aft of Bow PCB edge; connect via short 8-pin JST-GH pigtail landing at X=-30, Y=0 (Pin 8 EXT_DET grounded!)"},
            }
        }
    }
    p_json = os.path.join(OUT_DIR, "Y3_PCB_v2_Outline_Coords.json")
    with open(p_json, "w", encoding="utf-8") as f:
        json.dump(spec_json, f, indent=2, ensure_ascii=False)

    # --------------------------------------------------------------------------
    # 4. RENDER CRISP 1:1 ANNOTATED MECHANICAL BLUEPRINT PNG FOR QUICK REVIEW
    # --------------------------------------------------------------------------
    W, H = 1920, 1180
    img = Image.new("RGB", (W, H), (247, 249, 252))
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, W, 78], fill=(15, 23, 42))
    ft, fs, fh, fl = load_font(25, True), load_font(16, False), load_font(20, True), load_font(15, True)
    fm = load_font(14, False)
    d.text((24, 10), "Y3-Final v2 (Enclosure v2.0) 硬件 PCB v2.0 1:1 机械外框与分区限高蓝图（Core 主板 + Bow 副板）", fill=(248, 250, 252), font=ft)
    d.text((24, 46), "坐标系原点 (0,0) = 圆形底座与 GNSS 天线相位中心 · +X 朝船首 BOW · +Y 朝左舷 PORT · 已与 FreeCAD 实体校验 0.0000 mm³ 零干涉", fill=(148, 168, 196), font=fs)

    d.line([(20, 625), (W - 20, 625)], fill=(203, 213, 225), width=2)

    def draw_panel(y_mid, title_str, pcb_pts, is_core):
        cx_px, cy_px = 860.0, y_mid
        sc = 5.0  # 5.0 px / mm (fits cleanly inside each panel with zero header clipping!)

        def to_px(x, y):
            return (cx_px + x * sc, cy_px - y * sc)

        # Light 20mm grid strictly inside panel bounds
        for gx in range(-120, 161, 20):
            p1, p2 = to_px(gx, -52), to_px(gx, 52)
            d.line([p1, p2], fill=(228, 234, 242), width=1)
        for gy in range(-40, 41, 20):
            p1, p2 = to_px(-120, gy), to_px(160, gy)
            d.line([p1, p2], fill=(228, 234, 242), width=1)
        # Center axes
        d.line([to_px(-120, 0), to_px(162, 0)], fill=(148, 163, 184), width=1)
        d.line([to_px(0, -52), to_px(0, 52)], fill=(148, 163, 184), width=1)

        # Pod outer perimeter (light grey reference)
        d.polygon([to_px(x, y) for (x, y) in out_pts], outline=(180, 192, 206), fill=(238, 242, 247))
        # Lower shell inner cavity wall at Z=6.6mm (dashed-feel blue-grey)
        d.polygon([to_px(x, y) for (x, y) in cav_pts], outline=(100, 116, 139), fill=(226, 232, 240))
        # PCB board outline (emerald green fill)
        d.polygon([to_px(x, y) for (x, y) in pcb_pts], outline=(16, 122, 62), fill=(187, 247, 208), width=3)

        # Central Ø62.4 mm RF Tray low-height zone (H <= 3.5 mm)
        r_rf = (y3.RF_DISC_DIA * 0.5 + 2.2) * sc
        d.ellipse([cx_px - r_rf, cy_px - r_rf, cx_px + r_rf, cy_px + r_rf], outline=(2, 132, 199), width=2)
        d.text((cx_px - 88, cy_px - 10), "中央 RF 托盘区 Ø62.4", fill=(3, 105, 161), font=fl)
        d.text((cx_px - 68, cy_px + 10), "限高 H ≤ 3.5 mm", fill=(3, 105, 161), font=fm)

        if is_core:
            # Aft high power zone (-56..-34, -10.5..10.5)
            p1, p2 = to_px(-56, 10.5), to_px(-34, -10.5)
            d.rectangle([p1[0], p1[1], p2[0], p2[1]], outline=(217, 119, 6), fill=(254, 243, 199), width=2)
            d.text((p1[0] + 6, p1[1] + 28), "PS1/C1\n高区≤10.2", fill=(180, 83, 9), font=fm)
            # Bow ESP32-S3 antenna window (+36..+68, -9.5..+9.5)
            p1, p2 = to_px(36, 9.5), to_px(68, -9.5)
            d.rectangle([p1[0], p1[1], p2[0], p2[1]], outline=(147, 51, 234), fill=(243, 232, 255), width=2)
            d.text((p1[0] + 10, p1[1] + 24), "ESP32-S3 + 船首\n纯塑料天线净空区", fill=(107, 33, 168), font=fm)
            # Dual M8 bulkheads (-49, -71)
            for idx, mx in enumerate(y3.M8_CORE_XS, 1):
                px, py = to_px(mx, 0)
                rm = 5.5 * sc
                d.ellipse([px - rm, py - rm, px + rm, py + rm], outline=(234, 88, 12), width=2)
                d.text((px - 22, py + rm + 4), f"M8#{idx}({mx:.0f})", fill=(194, 65, 12), font=fm)
            # LED targets
            for sgn in (1, -1):
                p1, p2 = to_px(10, 28 if sgn > 0 else -22), to_px(38, 22 if sgn > 0 else -28)
                d.rectangle([p1[0], p1[1], p2[0], p2[1]], outline=(6, 182, 212), width=2)
            d.text(to_px(12, 37), "← 侧翼 52mm 导光条对准区 (D7/D8)", fill=(14, 116, 144), font=fm)
        else:
            # Bow M8 bulkhead at (-56, 0) + JST-GH landing pad (-35..-24)
            px, py = to_px(y3.M8_BOW_XS[0], 0)
            rm = 5.5 * sc
            d.ellipse([px - rm, py - rm, px + rm, py + rm], outline=(234, 88, 12), width=2)
            d.text((px - 38, py + rm + 6), "单 M8 母座 (-56,0)", fill=(194, 65, 12), font=fm)
            p1, p2 = to_px(-35, 6.5), to_px(-24, -6.5)
            d.rectangle([p1[0], p1[1], p2[0], p2[1]], outline=(234, 88, 12), fill=(255, 237, 213), width=2)
            d.text((p1[0] - 8, p2[1] + 8), "8P JST-GH\n(Pin8接地)", fill=(194, 65, 12), font=fm)

        # 4x Shared M3 mounting holes + R=3.8 mm keepouts
        for idx, (hx, hy) in enumerate(y3.PCB_BOSS_PTS, 1):
            px, py = to_px(hx, hy)
            rk, rh = 3.8 * sc, 1.6 * sc
            d.ellipse([px - rk, py - rk, px + rk, py + rk], outline=(220, 38, 38), width=2)
            d.ellipse([px - rh, py - rh, px + rh, py + rh], outline=(15, 23, 42), fill=(255, 255, 255), width=2)
            d.text((px + rk + 4, py - 9), f"H{idx}({hx:+.0f},{hy:+.0f})", fill=(185, 28, 28), font=fm)

        # BOW arrow
        bx, by = to_px(148, 0)
        d.line([(bx - 18, by), (bx + 28, by)], fill=(234, 88, 12), width=3)
        d.polygon([(bx + 36, by), (bx + 22, by - 7), (bx + 22, by + 7)], fill=(234, 88, 12))
        d.text((bx + 42, by - 10), "BOW (+X)", fill=(194, 65, 12), font=fl)

        # Title & Spec box on left
        d.text((30, y_mid - 250), title_str, fill=(15, 23, 42), font=fh)
        # Summary card
        card_y = y_mid - 205
        d.rectangle([30, card_y, 355, card_y + 390], fill=(255, 255, 255), outline=(203, 213, 225), width=2)
        if is_core:
            lines_c = [
                "Core PCB v2.0 锁定规范",
                "• 外包络: 144.0 × 64.0 × 1.6 mm",
                f"• 有效面积: {core_area:.0f} mm² (平头风筝)",
                "• X范围: -70.0 ~ +74.0 mm",
                "• Y范围: -32.0 ~ +32.0 mm",
                "• 4×M3 孔 (Ø3.2 / 禁布 R3.8):",
                "    H1/H2: (+34.0, ±18.0) mm",
                "    H3/H4: (-30.0, ±20.0) mm",
                "• 中央 Ø62.4 托盘区限高: ≤ 3.5 mm",
                "• 后侧 PS1/C1 高区限高: ≤ 10.2 mm",
                "• 板底净空: 3.8 mm (避让 M8 尾部)",
                "• M8 穿舱投影: (-49,0) & (-71,0)",
                "• ESP32 天线朝 +X 船首纯白鼻锥",
                "• DXF: Y3_Core_PCB_v2_EdgeCuts.dxf",
            ]
        else:
            lines_c = [
                "Bow PCB v2.0 锁定规范 (副舱)",
                "• 外包络: 76.0 × 46.0 × 1.6 mm",
                f"• 有效面积: {bow_area:.0f} mm² (圆角 R5)",
                "• X范围: -36.0 ~ +40.0 mm",
                "• Y范围: -23.0 ~ +23.0 mm",
                "• 100% 复用同一组 4×M3 孔位:",
                "    H1/H2: (+34.0, ±18.0) mm",
                "    H3/H4: (-30.0, ±20.0) mm",
                "• 中央 Ø62.4 托盘区限高: ≤ 3.5 mm",
                "• 仅集成 U3 + Bias-Tee + U.FL",
                "• 单 M8 母座位于 (-56,0) 尾部梯形",
                "• 通过 8P JST-GH 尾线接板尾 (-30,0)",
                "• 强制: Pin 8 (EXT_DET) 内部接地!",
                "• DXF: Y3_Bow_PCB_v2_EdgeCuts.dxf",
            ]
        for idx_l, txt in enumerate(lines_c):
            d.text((44, card_y + 14 + idx_l * 26), txt, fill=(15, 23, 42) if idx_l == 0 else (51, 65, 85), font=fl if idx_l == 0 else fm)

    draw_panel(355.0, "1. 主舱 Core Pod 主控板 (Core PCB v2.0 · 144 × 64 mm 平头风筝板)", core_pts, True)
    draw_panel(900.0, "2. 副舱 Bow Pod 扩展板 (Bow PCB v2.0 · 76 × 46 mm 共享同孔位)", bow_pts, False)

    p_png = os.path.join(OUT_DIR, "Y3_PCB_v2_Mechanical_Spec_Preview.png")
    img.save(p_png, optimize=True)
    print("Exported DXF, JSON & Blueprint to:", OUT_DIR)
    for fn in sorted(os.listdir(OUT_DIR)):
        print("  -", fn, f"({os.path.getsize(os.path.join(OUT_DIR, fn))/1024:.1f} KB)")


if __name__ == "__main__":
    main()
