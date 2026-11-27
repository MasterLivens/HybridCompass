import os, sys, math, json, zlib, base64, struct
from collections import defaultdict

FC_BIN = r"D:\Program Files\FreeCAD 1.1\bin"
if FC_BIN not in sys.path:
    sys.path.insert(0, FC_BIN)

fc_home = r"C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba\scratch\fc_home"
for _k in ("FREECAD_USER_HOME", "FREECAD_USER_DATA", "APPDATA", "LOCALAPPDATA", "USERPROFILE"):
    os.environ[_k] = fc_home

import FreeCAD
import Part
import MeshPart
import numpy as np

V = FreeCAD.Vector
MECH_DIR = r"d:\Work\LowPriceCompass\mechanical"
PARTS_DIR = os.path.join(MECH_DIR, "fab_parts")
OUT_JSON = r"C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba\scratch\webgl_cad_bundle.json"

def load_step(fname):
    s = Part.Shape()
    s.read(os.path.join(PARTS_DIR, fname))
    return s

def drill_holes(shape, hole_xy_list, radius, z0=-5.0, height=40.0):
    if not hole_xy_list:
        return shape
    cutters = [Part.makeCylinder(radius, height, V(x, y, z0)) for (x, y) in hole_xy_list]
    return shape.cut(Part.makeCompound(cutters))

def rounded_plate(x0, y0, z0, lx, ly, lz, r_corner=4.0):
    b = Part.makeBox(lx, ly, lz, V(x0, y0, z0))
    if r_corner <= 0:
        return b
    vert_edges = [
        e for e in b.Edges
        if abs(e.Vertexes[0].Point.x - e.Vertexes[1].Point.x) < 1e-4
        and abs(e.Vertexes[0].Point.y - e.Vertexes[1].Point.y) < 1e-4
    ]
    return b.makeFillet(r_corner, vert_edges)

def mesh_watertight_cad(shape, lin_defl=0.45, ang_defl=0.45):
    """
    1. Meshes the WHOLE B-Rep shape at once via MeshPart so every through-hole rim
       is 100% watertight (zero cracks between planar plate faces and cylindrical hole bores!).
    2. Splits vertices along sharp creases (>38 deg) for razor-sharp flat plate shading
       and smooth cylindrical bore shading.
    3. Detects concave inner hole walls automatically for realistic bore ambient occlusion (ao=0.60).
    """
    m = MeshPart.meshFromShape(Shape=shape, LinearDeflection=lin_defl, AngularDeflection=ang_defl, Relative=False)
    pts = np.array([[p.Vector.x, p.Vector.y, p.Vector.z] for p in m.Points], dtype=np.float32)
    tris = np.array([fc.PointIndices for fc in m.Facets], dtype=np.int32)

    p0, p1, p2 = pts[tris[:, 0]], pts[tris[:, 1]], pts[tris[:, 2]]
    fn = np.cross(p1 - p0, p2 - p0)
    flen = np.linalg.norm(fn, axis=1, keepdims=True)
    valid = flen[:, 0] > 1e-9
    tris = tris[valid]
    fn = fn[valid] / flen[valid]
    ctrs = (pts[tris[:, 0]] + pts[tris[:, 1]] + pts[tris[:, 2]]) / 3.0

    # Edge adjacency on original watertight mesh -> detect sharp crease edges AND concave hole walls!
    edge_to_tris = defaultdict(list)
    for ti, (a, b, c) in enumerate(tris):
        for u, v in ((a, b), (b, c), (c, a)):
            key = (u, v) if u < v else (v, u)
            edge_to_tris[key].append(ti)

    tri_concave_score = np.zeros(len(tris), dtype=np.float32)
    crease_Dot = math.cos(math.radians(38.0))  # ~0.788
    crease_pairs = []

    for (u, v), tlist in edge_to_tris.items():
        if len(tlist) == 1:
            crease_pairs.append((u, v))
        elif len(tlist) >= 2:
            t1, t2 = tlist[0], tlist[1]
            d = float(np.dot(fn[t1], fn[t2]))
            if d < crease_Dot:
                crease_pairs.append((u, v))
            elif d < 0.998:
                # Smoothly curved neighbor (e.g. cylinder)! Check if concave bore or convex boss:
                # Vector from t1 center to t2 center dotted with n1: > 0 means normals point inward (concave hole!)
                c_vec = ctrs[t2] - ctrs[t1]
                cl = float(np.linalg.norm(c_vec))
                if cl > 1e-5:
                    curv = float(np.dot(c_vec / cl, fn[t1]))
                    if curv > 0.04:
                        tri_concave_score[t1] += 1.0
                        tri_concave_score[t2] += 1.0

    # Crease-aware vertex splitting at each original vertex
    vert_groups = defaultdict(list)  # orig_v -> list of [sum_nrm, ao_sum, count, new_vid]
    out_pos = []
    out_nrm_ao = []
    out_tris = np.empty_like(tris, dtype=np.uint32)

    for ti in range(len(tris)):
        tn = fn[ti]
        ao_val = 0.58 if tri_concave_score[ti] >= 1.0 else 1.0
        for corner in range(3):
            ov = int(tris[ti, corner])
            groups = vert_groups[ov]
            matched_gid = -1
            for g in groups:
                gn = g[0] / max(np.linalg.norm(g[0]), 1e-8)
                if float(np.dot(gn, tn)) >= crease_Dot:
                    matched_gid = g[3]
                    g[0] = g[0] + tn
                    g[1] += ao_val
                    g[2] += 1
                    break
            if matched_gid < 0:
                matched_gid = len(out_pos)
                out_pos.append(pts[ov])
                out_nrm_ao.append(None)  # filled after loop
                groups.append([tn.copy(), ao_val, 1, matched_gid])
            out_tris[ti, corner] = matched_gid

    for ov, groups in vert_groups.items():
        for sum_n, sum_ao, cnt, gid in groups:
            nn = sum_n / max(np.linalg.norm(sum_n), 1e-8)
            ao_avg = sum_ao / cnt
            nx, ny, nz = np.clip(np.rint(nn * 127.0), -127, 127).astype(np.int8)
            ao_q = int(round(max(0.0, min(1.0, ao_avg)) * 127.0))
            out_nrm_ao[gid] = (int(nx), int(ny), int(nz), ao_q)

    pos_q = np.rint(np.array(out_pos, dtype=np.float32) * 20.0).astype(np.int16)
    nrm_q = np.array(out_nrm_ao, dtype=np.int8)
    idx_q = out_tris.astype(np.uint16)

    # Compact crease edge segments using original pts quantized to 0.05mm
    if crease_pairs:
        ca = np.array([u for (u, _) in crease_pairs], dtype=np.int32)
        cb = np.array([v for (_, v) in crease_pairs], dtype=np.int32)
        edge_q = np.hstack([np.rint(pts[ca] * 20.0), np.rint(pts[cb] * 20.0)]).astype(np.int16)
    else:
        edge_q = np.zeros((0, 6), dtype=np.int16)

    assert len(pos_q) < 65535, f"Too many vertices: {len(pos_q)}"
    blob = (
        struct.pack("<III", len(pos_q), len(idx_q), len(edge_q))
        + pos_q.tobytes()
        + nrm_q.tobytes()
        + idx_q.tobytes()
        + edge_q.tobytes()
    )
    return blob, len(pos_q), len(idx_q), len(edge_q)

# Load all exact CAD parts from fab_parts/
stator_plate = load_step("08A_Stator_Dial_Acrylic8mm_x1.step")
hub_proto = load_step("08B_Turntable_Bearing_Hub_x1.step"); hub_proto.translate(V(250.0, 0.0, 8.0))
rotor_proto = load_step("09_Turntable_Rotor_Spider_x1.step"); rotor_proto.translate(V(250.0, 0.0, 12.0))

pin_1 = load_step("10_T_Handle_Index_Pin_x2.step"); pin_1.translate(V(250.0, 106.0, 2.0))
pin_2 = load_step("10_T_Handle_Index_Pin_x2.step"); pin_2.translate(V(250.0, -106.0, 2.0))
pins_pair = Part.makeCompound([pin_1, pin_2])

saddle_0 = load_step("11_Saddle_0deg_Level_x1.step"); saddle_0.translate(V(250.0, 0.0, 58.0))
saddle_15 = load_step("12_Saddle_15deg_Tilt_x1.step")
saddle_30 = load_step("13_Saddle_30deg_Tilt_x1.step")
outrigger = load_step("14_Outrigger_Support_Foot_x1.step"); outrigger.translate(V(715.0, 0.0, 0.0))

seg1 = load_step("01_Beam_Main_600mm_Acrylic8mm_x1.step")
seg2 = load_step("02_Beam_Ext_500mm_Acrylic8mm_x1.step")
splice = load_step("03_Splice_Bridge_Acrylic8mm_x1.step")
deck = load_step("04_Central_Deck_Acrylic6mm_x1.step")

sp_list = []
for dx in (-48.0, 48.0):
    for dy in (-28.0, 28.0):
        s = load_step("05_Deck_Spacer_12mm_x4.step")
        s.translate(V(150.0 + dx, dy, 74.0))
        sp_list.append(s)
spacers_4 = Part.makeCompound(sp_list)

sled_ref = load_step("05A_Ref_Alignment_Sled_x1.step"); sled_ref.translate(V(150.0, 0.0, 92.0))
sled_dut = load_step("05B_DUT_Alignment_Sled_x1.step"); sled_dut.translate(V(150.0, 0.0, 92.0))
pod = load_step("06_Antenna_Stage_Pod_x2.step")
disc = load_step("07_RF_Ground_Disc_Al120mm_x2.step")

# Electronic Reference Boards & Square L1/L5 Active Antenna (with REAL mounting through-holes!)
PCB_LX_FWD, PCB_LY_CTR = 19.0, 1.0
pcb_m3 = [
    (150.0 + PCB_LX_FWD - 4.0,  PCB_LY_CTR + 46.0),
    (150.0 + PCB_LX_FWD - 82.0, PCB_LY_CTR + 46.0),
    (150.0 + PCB_LX_FWD - 4.0,  PCB_LY_CTR - 46.0),
    (150.0 + PCB_LX_FWD - 82.0, PCB_LY_CTR -  4.0),
]
pcb_shp = rounded_plate(150.0 - 67.0, -49.0, 99.5, 86.0, 100.0, 1.6, 2.0)
pcb_shp = pcb_shp.cut(Part.makeBox(6.2, 18.8, 4.0, V(150.0 + 19.0 - 6.1, 1.0 - 4.4, 98.0)))
pcb_shp = drill_holes(pcb_shp, pcb_m3, 1.65, z0=97.0, height=6.0)

sen_m25 = [(150.0 + 46.0 + dx, 30.0 + dy) for dx in (-10.16, 10.16) for dy in (-10.16, 10.16)]
sen_shp = rounded_plate(150.0 + 46.0 - 12.7, 30.0 - 12.7, 95.5, 25.4, 25.4, 1.6, 1.2)
sen_shp = drill_holes(sen_shp, sen_m25, 1.35, z0=94.0, height=6.0)

um_m3 = [(150.0 - 61.0, -44.0), (150.0 + 13.0, -44.0), (150.0 - 61.0, 10.0), (150.0 + 13.0, 10.0)]
um_shp = rounded_plate(150.0 - 65.0, -48.0, 95.6, 82.0, 62.0, 1.8, 2.0)
um_shp = um_shp.fuse(Part.makeBox(24.0, 18.0, 3.2, V(150.0 - 36.0, -28.0, 97.4)))
um_shp = drill_holes(um_shp, um_m3, 1.6, z0=94.0, height=8.0)

ahrs_shp = rounded_plate(150.0 + 22.0, -48.0, 95.6, 42.0, 36.0, 12.0, 2.5)

ant_body = rounded_plate(-28.0, -28.0, 7.6, 56.0, 56.0, 11.5, 8.0)
ant_dome = rounded_plate(-22.0, -22.0, 19.1, 44.0, 44.0, 3.5, 9.0)
ant_sma  = Part.makeCylinder(3.1, 14.0, V(-28.0, 0.0, 13.0), V(-1, 0, 0))
ant_shp  = ant_body.fuse(ant_dome).fuse(ant_sma)

pod_screws = []
for deg in (0.0, 90.0, 270.0):
    sc = Part.makeCylinder(1.95, 39.0, V(29.0, 0.0, 14.0), V(1, 0, 0)).fuse(
        Part.makeCylinder(4.6, 4.5, V(68.0, 0.0, 14.0), V(1, 0, 0))
    )
    sc.rotate(V(0, 0, 0), V(0, 0, 1), deg)
    pod_screws.append(sc)
pod_screws_shp = Part.makeCompound(pod_screws)

sp_pair = []
for sx in (131.0, 169.0):
    sb = rounded_plate(sx - 14.0, -7.5, 92.1, 28.0, 15.0, 8.5, 2.0)
    se = rounded_plate(sx - 9.0, -12.5, 92.1, 18.0, 25.0, 2.2, 2.0)
    u = sb.fuse(se)
    u = drill_holes(u, [(sx, -9.0), (sx, 9.0)], 1.6, z0=90.0, height=6.0)
    sp_pair.append(u)
splitters_shp = Part.makeCompound(sp_pair)

cl_screws = []
for cx in (122.0, 178.0):
    cs = Part.makeCylinder(1.95, 36.0, V(cx, 18.0, 100.5), V(0, 1, 0)).fuse(
        Part.makeCylinder(4.8, 5.0, V(cx, 54.0, 100.5), V(0, 1, 0))
    )
    cl_screws.append(cs)
clamp_screws_shp = Part.makeCompound(cl_screws)

dowel_shp = Part.makeCylinder(1.98, 16.0, V(0, 0, -8.0))
magnet_shp = Part.makeCylinder(15.0, 5.0, V(0, 0, 0))

ordered_names = [
    "stator_08A", "hub_08B", "rotor_09", "pins_10",
    "saddle_0", "saddle_15", "saddle_30", "outrigger_14",
    "beam_01", "beam_02", "splice_03", "deck_04", "spacers_05",
    "sled_05A", "sled_05B", "pod_06", "disc_07",
    "pcb_dut", "sen_imu", "um982_ref", "ahrs_box",
    "ant_sq", "pod_screws", "splitters", "clamp_screws",
    "dowel_4x16", "magnet_puck"
]
shapes_map = {
    "stator_08A": stator_plate, "hub_08B": hub_proto, "rotor_09": rotor_proto, "pins_10": pins_pair,
    "saddle_0": saddle_0, "saddle_15": saddle_15, "saddle_30": saddle_30, "outrigger_14": outrigger,
    "beam_01": seg1, "beam_02": seg2, "splice_03": splice, "deck_04": deck, "spacers_05": spacers_4,
    "sled_05A": sled_ref, "sled_05B": sled_dut, "pod_06": pod, "disc_07": disc,
    "pcb_dut": pcb_shp, "sen_imu": sen_shp, "um982_ref": um_shp, "ahrs_box": ahrs_shp,
    "ant_sq": ant_shp, "pod_screws": pod_screws_shp, "splitters": splitters_shp, "clamp_screws": clamp_screws_shp,
    "dowel_4x16": dowel_shp, "magnet_puck": magnet_shp,
}

chunks = []
tot_v, tot_t, tot_e = 0, 0, 0
for nm in ordered_names:
    blob, nv, nt, ne = mesh_watertight_cad(shapes_map[nm], lin_defl=0.45, ang_defl=0.45)
    chunks.append(blob)
    tot_v += nv; tot_t += nt; tot_e += ne
    print(f"  {nm:14s} | verts={nv:5d} | tris={nt:5d} | creases={ne:4d}")

combined_raw = b"".join(chunks)
co = zlib.compressobj(9, zlib.DEFLATED, -15)
comp = co.compress(combined_raw) + co.flush()
b64 = base64.b64encode(comp).decode("ascii")

with open(OUT_JSON, "w", encoding="utf-8") as f:
    json.dump({"names": ordered_names, "b64": b64}, f)

print(f"\nWATERTIGHT CAD BUNDLE READY: {len(ordered_names)} parts | verts={tot_v} | tris={tot_t} | creases={tot_e} | raw={len(combined_raw)/1024:.1f} KB | deflate={len(comp)/1024:.1f} KB | base64={len(b64)/1024:.1f} KB!")
