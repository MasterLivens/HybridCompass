import os, sys, math, shutil, zipfile

FC_BIN = r"D:\Program Files\FreeCAD 1.1\bin"
if FC_BIN not in sys.path:
    sys.path.insert(0, FC_BIN)

fc_home = r"C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba\scratch\fc_home"
for _k in ("FREECAD_USER_HOME", "FREECAD_USER_DATA", "APPDATA", "LOCALAPPDATA", "USERPROFILE"):
    os.environ[_k] = fc_home

import FreeCAD
import numpy as np
from PIL import Image, ImageDraw, ImageFont

MECH_DIR = r"d:\Work\LowPriceCompass\mechanical"
ARTIFACT_DIR = r"C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba"
FCSTD = os.path.join(MECH_DIR, "Compass_Test_Jig_Assembly.FCStd")

doc = FreeCAD.openDocument(FCSTD)

COLORS = {
    "Beam_Main_600mm_Acrylic":    (125, 206, 238),   # Cast Acrylic Ice-Cyan 8mm
    "Beam_Ext_500mm_Acrylic":     (145, 216, 244),   # Cast Acrylic Ext 8mm
    "Splice_Bridge_Acrylic":      (98, 184, 224),    # Cast Acrylic Splice Bridge 8mm
    "Central_Deck_Acrylic":       (172, 226, 246),   # Cast Acrylic Master Deck 6mm
    "Deck_Nylon_Spacers_x4":      (245, 245, 240),   # PA66 White Nylon
    "Ref_Alignment_Sled_A":       (82, 142, 218),    # Shelled Reference Sled (SkyBlue)
    "DUT_Coplanar_Sled_B":        (118, 198, 152),   # Shelled DUT Sled (Mint-Sage)
    "Antenna_Pod_Aft_Master":     (238, 128, 36),    # Shelled Open-Center Ø121mm Antenna Pod
    "Antenna_Pod_Fwd_Rover":      (238, 128, 36),
    "RF_Ground_Disc_Aft":         (196, 204, 214),   # Flush Ø120x2mm 6061 Aluminum Disc
    "RF_Ground_Disc_Fwd":         (196, 204, 214),
    "Turntable_Stator_Acrylic":   (112, 196, 232),   # Cast Acrylic 8mm 72-Hole Stator Dial
    "Turntable_Bearing_Hub":      (226, 168, 42),    # 3DP Spoked Center Journal & Thrust Ring
    "Turntable_Rotor_Spider":     (242, 188, 52),    # 3DP Trussed Rotor & Pointer Arms
    "Index_Lock_Pins_x2":         (222, 46, 42),     # Crimson T-Handle Index Locking Pins
    "Saddle_0deg_Level":          (126, 148, 164),   # Hollowed 0° Level Saddle
    "Saddle_15deg_Tilt":          (245, 196, 45),    # Hollowed A-Frame 15° Tilt Saddle
    "Saddle_30deg_Tilt":          (228, 86, 68),     # Hollowed A-Frame 30° Tilt Saddle
    "Outrigger_Support_Foot":     (102, 122, 142),   # Arched 70mm Outrigger Support Foot
    "REF_LowPriceCompass_PCB":    (24, 98, 46),      # Dark Green Custom PCB
    "REF_SEN19895_9DoF_IMU":      (198, 38, 38),     # SparkFun Red 9DoF Coplanar IMU+Mag
    "REF_UM982_Golden_Board":     (25, 82, 168),     # Royal Blue UM982 Golden Reference Board
    "REF_Commercial_Compass_Box": (55, 62, 72),      # Commercial Reference Compass/AHRS
    "REF_Nylon_Clamp_Screws":     (248, 248, 240),   # White PA66 Clamping Thumbscrews
    "REF_Dual_RF_Splitters":      (205, 168, 62),    # Brass/Gold SMA 2-Way RF Splitters
}

print("Tessellating v3.0 B-Rep solids & extracting topological B-Rep edges...")
meshes = []
for obj in doc.Objects:
    if not hasattr(obj, "Shape"):
        continue
    col = COLORS.get(obj.Name, (180, 180, 180))
    verts, tris = obj.Shape.tessellate(0.28)
    if not tris:
        continue
    v_arr = np.array([[v.x, v.y, v.z] for v in verts], dtype=np.float32)
    t_arr = np.array(tris, dtype=np.int32)
    edge_polylines = []
    for e in obj.Shape.Edges:
        pts = e.discretize(Deflection=0.30)
        if len(pts) >= 2:
            edge_polylines.append(np.array([[p.x, p.y, p.z] for p in pts], dtype=np.float32))
    meshes.append((obj.Name, col, v_arr, t_arr, edge_polylines))

def render_zbuf_view(
    out_png,
    azim_deg,
    elev_deg,
    width=1850,
    height=1140,
    focus_box=None,
    exclude_names=(),
    title="",
    subtitle="",
    annotations=(),
):
    az = math.radians(azim_deg)
    el = math.radians(elev_deg)
    fwd   = np.array([-math.cos(el) * math.cos(az), -math.cos(el) * math.sin(az), -math.sin(el)], dtype=np.float32)
    right = np.array([-math.sin(az), math.cos(az), 0.0], dtype=np.float32)
    up    = np.cross(right, fwd).astype(np.float32)

    light1 = np.array([0.38, -0.48, 0.79], dtype=np.float32); light1 /= np.linalg.norm(light1)
    light2 = np.array([-0.55, 0.52, 0.65], dtype=np.float32); light2 /= np.linalg.norm(light2)

    active_meshes = [m for m in meshes if m[0] not in exclude_names]
    if focus_box is not None:
        xmin, xmax, ymin, ymax, zmin, zmax = focus_box
        corners = np.array(
            [[x, y, z] for x in (xmin, xmax) for y in (ymin, ymax) for z in (zmin, zmax)],
            dtype=np.float32,
        )
    else:
        corners = np.vstack([m[2] for m in active_meshes])

    cx_3d = corners.mean(axis=0)
    proj_c = np.column_stack(((corners - cx_3d) @ right, (corners - cx_3d) @ up))
    span_x = float(proj_c[:, 0].max() - proj_c[:, 0].min())
    span_y = float(proj_c[:, 1].max() - proj_c[:, 1].min())
    scale  = min((width * 0.80) / max(span_x, 1.0), (height * 0.74) / max(span_y, 1.0))
    mid_u  = 0.5 * float(proj_c[:, 0].min() + proj_c[:, 0].max())
    mid_v  = 0.5 * float(proj_c[:, 1].min() + proj_c[:, 1].max())

    def project_pts(pts3d):
        rel = pts3d - cx_3d
        u = (rel @ right - mid_u) * scale + width * 0.50
        v = height * 0.54 - (rel @ up - mid_v) * scale
        d = rel @ fwd
        return u, v, d

    fbuf = np.full((height, width, 3), (246, 248, 252), dtype=np.uint8)
    zbuf = np.full((height, width), np.inf, dtype=np.float32)
    XX = np.arange(width, dtype=np.float32)[None, :]
    YY = np.arange(height, dtype=np.float32)[:, None]

    for name, base_col, v_arr, t_arr, _ in active_meshes:
        u, v, d = project_pts(v_arr)
        p0, p1, p2 = v_arr[t_arr[:, 0]], v_arr[t_arr[:, 1]], v_arr[t_arr[:, 2]]
        nrm = np.cross(p1 - p0, p2 - p0)
        nlen = np.linalg.norm(nrm, axis=1, keepdims=True)
        valid = nlen[:, 0] > 1e-8
        nrm = np.divide(nrm, np.maximum(nlen, 1e-8))
        flip = (nrm @ fwd) > 0
        nrm[flip] *= -1.0

        diff1 = np.clip(nrm @ light1, 0.0, 1.0)
        diff2 = np.clip(nrm @ light2, 0.0, 1.0)
        shade = 0.38 + 0.48 * diff1 + 0.20 * diff2
        bc = np.array(base_col, dtype=np.float32)
        rgb_arr = np.clip(np.outer(shade, bc), 0, 255).astype(np.uint8)

        i0s, i1s, i2s = t_arr[:, 0], t_arr[:, 1], t_arr[:, 2]
        u0s, u1s, u2s = u[i0s], u[i1s], u[i2s]
        v0s, v1s, v2s = v[i0s], v[i1s], v[i2s]
        d0s, d1s, d2s = d[i0s], d[i1s], d[i2s]

        for idx in np.where(valid)[0]:
            u0, u1, u2 = float(u0s[idx]), float(u1s[idx]), float(u2s[idx])
            v0, v1, v2 = float(v0s[idx]), float(v1s[idx]), float(v2s[idx])
            x0 = max(0, int(math.floor(min(u0, u1, u2))))
            x1 = min(width - 1, int(math.ceil(max(u0, u1, u2))))
            y0 = max(0, int(math.floor(min(v0, v1, v2))))
            y1 = min(height - 1, int(math.ceil(max(v0, v1, v2))))
            if x0 > x1 or y0 > y1:
                continue
            area = (u1 - u0) * (v2 - v0) - (v1 - v0) * (u2 - u0)
            if abs(area) < 0.15:
                continue
            inv_a = 1.0 / area
            px = XX[:, x0 : x1 + 1]
            py = YY[y0 : y1 + 1, :]
            w0 = ((u1 - px) * (v2 - py) - (v1 - py) * (u2 - px)) * inv_a
            w1 = ((u2 - px) * (v0 - py) - (v2 - py) * (u0 - px)) * inv_a
            w2 = 1.0 - w0 - w1
            inside = (w0 >= -1e-4) & (w1 >= -1e-4) & (w2 >= -1e-4)
            if not inside.any():
                continue
            z_pix = w0 * float(d0s[idx]) + w1 * float(d1s[idx]) + w2 * float(d2s[idx])
            zb_sub = zbuf[y0 : y1 + 1, x0 : x1 + 1]
            hit = inside & (z_pix < zb_sub)
            if hit.any():
                zb_sub[hit] = z_pix[hit]
                fbuf[y0 : y1 + 1, x0 : x1 + 1][hit] = rgb_arr[idx]

    depth_tol = max(1.1, 2.2 / max(scale, 0.5))
    edge_col = np.array([34, 42, 52], dtype=np.uint8)
    for _, _, _, _, edge_polylines in active_meshes:
        for poly in edge_polylines:
            eu, ev, ed = project_pts(poly)
            for k in range(len(poly) - 1):
                u_a, v_a, d_a = float(eu[k]), float(ev[k]), float(ed[k])
                u_b, v_b, d_b = float(eu[k + 1]), float(ev[k + 1]), float(ed[k + 1])
                n_steps = max(2, int(math.ceil(math.hypot(u_b - u_a, v_b - v_a) * 1.4)))
                if n_steps > 4000:
                    continue
                t = np.linspace(0.0, 1.0, n_steps, dtype=np.float32)
                ix = np.rint(u_a + (u_b - u_a) * t).astype(np.int32)
                iy = np.rint(v_a + (v_b - v_a) * t).astype(np.int32)
                id_z = d_a + (d_b - d_a) * t
                in_b = (ix >= 0) & (ix < width) & (iy >= 0) & (iy < height)
                if not in_b.any():
                    continue
                ix, iy, id_z = ix[in_b], iy[in_b], id_z[in_b]
                vis = id_z <= (zbuf[iy, ix] + depth_tol)
                if vis.any():
                    vx, vy = ix[vis], iy[vis]
                    fbuf[vy, vx] = (fbuf[vy, vx].astype(np.uint16) * 25 + edge_col.astype(np.uint16) * 75) // 100

    img = Image.fromarray(fbuf)
    draw = ImageDraw.Draw(img)
    draw.rectangle([(0, 0), (width, 68)], fill=(24, 34, 48))
    try:
        f_title = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 22)
        f_sub   = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 15)
        f_lbl   = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 15)
    except Exception:
        f_title = f_sub = f_lbl = ImageFont.load_default()

    draw.text((24, 10), title, fill=(255, 255, 255), font=f_title)
    if subtitle:
        draw.text((26, 41), subtitle, fill=(176, 198, 224), font=f_sub)

    for (ax, ay, az_pt, label_txt, off_dx, off_dy) in annotations:
        pu, pv, _ = project_pts(np.array([[ax, ay, az_pt]], dtype=np.float32))
        px, py = float(pu[0]), float(pv[0])
        lx, ly = px + off_dx, py + off_dy
        draw.line([(px, py), (lx, ly)], fill=(215, 35, 35), width=2)
        draw.ellipse([(px - 4.5, py - 4.5), (px + 4.5, py + 4.5)], fill=(215, 35, 35), outline=(255, 255, 255))
        bbox = draw.textbbox((lx, ly), label_txt, font=f_lbl)
        pad_x, pad_y = 7, 4
        draw.rectangle(
            [(bbox[0] - pad_x, bbox[1] - pad_y), (bbox[2] + pad_x, bbox[3] + pad_y)],
            fill=(255, 255, 255),
            outline=(215, 35, 35),
            width=2,
        )
        draw.text((lx, ly), label_txt, fill=(18, 24, 34), font=f_lbl)

    img.save(out_png)
    print("Saved Z-buffered v3.0 CAD view:", out_png)

# VIEW 1: Full Assembly
render_zbuf_view(
    os.path.join(MECH_DIR, "Jig_Render_1_Full_Assembly_Iso.png"),
    azim_deg=-58, elev_deg=28,
    title="1. 全无磁测试夹具 v3.0 总装图 (冰蓝浇筑亚克力激光切割平板 + 抽壳减重 3D 打印立体件)",
    subtitle="升级 Ø121mm 敞口平底四爪天线座 (零干涉嵌入 Ø120mm 反射盘)；11款3D打印件总体积由 3,418cm³ 暴降至 612cm³ (-82.1%)",
    annotations=[
        (0, 0, 86, "ANT1 Ø121敞口四爪天线座 + 齐平Ø120铝盘", -165, -110),
        (150, 70, 108, "B板: 抽壳网格被测PCB + SEN-19895共面载板", -115, -135),
        (150, -70, 108, "A板: 抽壳网格参照靠山载板 (UM982/商用罗经)", -295, 45),
        (250, -106, 52, "红色T型分度插销 + 镂空桁架转子臂", -290, 95),
        (250, -90, 8, "08A: 8mm亚克力激光切割72孔分度底盘", -255, 130),
        (500, 0, 86, "ANT2 0.50m 黄金档位敞口天线座", -20, -115),
        (430, -185, 28, "A字双隧道镂空 15°/30° 姿态鞍座", -95, 75),
        (715, -45, 35, "拱形减重 70mm 长基线滑脚支座", 20, 75),
        (1000, 0, 78, "8mm亚克力副梁 1.00m 长基线工位", -95, -85),
    ],
)

# VIEW 2: Turntable & Hollowed Saddles Detail
render_zbuf_view(
    os.path.join(MECH_DIR, "Jig_Render_2_Turntable_Support_Detail.png"),
    azim_deg=-52, elev_deg=21,
    focus_box=(95, 575, -225, 145, -5, 110),
    exclude_names=("Beam_Ext_500mm_Acrylic", "Splice_Bridge_Acrylic", "Outrigger_Support_Foot"),
    title="2. 亚克力+抽壳混合分度转台与 A 字桁架倾角鞍座特写 (单转台总成减重 85%)",
    subtitle="8mm亚克力底盘(08A) + 31cm³轮辐定心轴套(08B) + 100cm³开窗桁架转子(09)；鞍座采用A字双贯通隧道掏空",
    annotations=[
        (335, -75, 8, "08A: 250×250×8mm 浇筑亚克力激光切割72孔底盘", 35, -135),
        (250, -74, 14, "08B: 3D打印镂空轮辐 Ø48轴台 + Ø164平面推力滑环", -355, 85),
        (250, -119, 24, "09: 镂空桁架上转子外伸游标指针臂", -345, 40),
        (250, -106, 54, "10: 立式红色T型分度插销 ×2 (每5°零间隙锁死)", -355, -25),
        (250, -36, 48, "开窗减重 H 型承托立柱 (抬升主梁至 Z=70mm)", 55, -180),
        (250, -48, 68, "11: 开窗减重 0°水平鞍座 (正交销孔秒换倾角鞍座)", 45, -90),
        (430, -185, 25, "12: A字双隧道镂空 15°鞍座 (71.8cm³)", -135, 55),
        (545, -185, 42, "13: A字双隧道镂空 30°鞍座 (87.8cm³)", 15, 50),
    ],
)

# VIEW 3: Sleds & Open-Center Antenna Pod Detail
render_zbuf_view(
    os.path.join(MECH_DIR, "Jig_Render_3_Ref_Alignment_Detail.png"),
    azim_deg=-62, elev_deg=38,
    focus_box=(-75, 275, -135, 135, 55, 125),
    exclude_names=("Beam_Ext_500mm_Acrylic", "Splice_Bridge_Acrylic", "Outrigger_Support_Foot", "Saddle_15deg_Tilt", "Saddle_30deg_Tilt"),
    title="3. Ø121mm 敞口平底天线座与蜂窝抽壳双载板特写 (彻底解决天线尺寸与铝盘贴合干涉)",
    subtitle="取消原Ø60中心凸环：Ø120×2mm整片铝盘零干涉齐平落入Ø121平底槽，外圈5爪+3顶丝兼容50×50方形及Ø116圆形天线",
    annotations=[
        (0, 0, 76, "Ø120×2mm实心铝反射盘 100%齐平落入Ø121敞口平底槽", -155, -145),
        (0, 63, 88, "外圈对中卡爪塔 + M4尼龙顶丝孔 (兼容方形/圆形L1/L5天线)", -185, -95),
        (135, -120, 108, "05A: 蜂窝抽壳参照载板 + L型0.00°平行靠山挡墙", -185, 110),
        (122, -18, 108, "双M4尼龙顶丝侧向夹紧座", -385, -35),
        (150, 0, 96, "04: 6mm亚克力母板 中轴Y=0原位互换双销孔", 65, -95),
        (125, 70, 107, "05B: 蜂窝抽壳被测载板 (PCB止口 + SEN-19895沉槽)", -165, -155),
    ],
)

# VIEW 4: Top Orthographic Plan View
render_zbuf_view(
    os.path.join(MECH_DIR, "Jig_Render_4_Top_Plan_View.png"),
    azim_deg=-90, elev_deg=89.9,
    title="4. 测试夹具 v3.0 正交俯视工程总图 (冰蓝亚克力激光切割平板 + 敞口四爪天线座 + 镂空立体件)",
    subtitle="全部5块大平板由6mm/8mm浇筑亚克力激光切割一次成型；11款抽壳3D打印件全部单连通实体 (上传三维猴零拆分警告)",
    annotations=[
        (0, 0, 86, "ANT1 Ø121敞口座+Ø120反射盘", -85, -145),
        (150, 70, 108, "B板: 抽壳被测载板 (Y=+70)", -80, -110),
        (150, -70, 108, "A板: 抽壳参照载板 (Y=-70)", -95, 105),
        (250, 106, 55, "左舷T型锁销 (+Y外露)", -65, -145),
        (250, -106, 55, "右舷T型锁销 (-Y外露)", -65, 125),
        (300, 0, 78, "0.30m 档位", -30, -95),
        (500, 0, 86, "ANT2 0.50m 黄金档位", -60, -145),
        (800, 0, 78, "0.80m 档位", -35, -110),
        (1000, 0, 78, "1.00m 档位", -55, -110),
    ],
)

# Clean .FCBak backup files in root
for fn in os.listdir(MECH_DIR):
    if fn.endswith(".FCBak") or fn.startswith("方案A_") or fn.startswith("方案B_"):
        os.remove(os.path.join(MECH_DIR, fn))

for fn in (
    "Jig_Render_1_Full_Assembly_Iso.png",
    "Jig_Render_2_Turntable_Support_Detail.png",
    "Jig_Render_3_Ref_Alignment_Detail.png",
    "Jig_Render_4_Top_Plan_View.png",
):
    shutil.copy2(os.path.join(MECH_DIR, fn), os.path.join(ARTIFACT_DIR, fn))
    print("Copied to artifact dir:", fn)

# Package Bundle 1: Full Engineering Pack (excluding backup_v2_solid & .zip)
zip_full = os.path.join(MECH_DIR, "Compass_Test_Jig_ThirdParty_Fab_Pack.zip")
with zipfile.ZipFile(zip_full, "w", zipfile.ZIP_DEFLATED) as zf:
    for root, dirs, files in os.walk(MECH_DIR):
        dirs[:] = [d for d in dirs if d != "backup_v2_solid"]
        for fn in sorted(files):
            fp = os.path.join(root, fn)
            if fp == zip_full or fn.endswith(".zip"):
                continue
            if fn.endswith((".step", ".stl", ".dxf", ".png", ".FCStd", ".md", ".html")):
                rel = os.path.relpath(fp, MECH_DIR)
                zf.write(fp, rel)
print("Packaged v3.0 full vendor ZIP:", zip_full)

# Package Bundle 2: Direct Order Split Pack (Folder 1 = Taobao Acrylic Laser DXF, Folder 2 = JLC 3DP Shelled STL)
zip_split = os.path.join(MECH_DIR, "方案B_省钱推荐_亚克力激光切割DXF+三维猴抽壳3D打印STL.zip")
with zipfile.ZipFile(zip_split, "w", zipfile.ZIP_DEFLATED) as zf:
    dxf_dir = os.path.join(MECH_DIR, "dxf_2d")
    for fn in sorted(os.listdir(dxf_dir)):
        if fn.endswith(".dxf"):
            sub = "1_发淘宝亚克力激光切割店_5块平板DXF" if not fn.startswith("Plate6_") else "3_天线反射盘_发激光切2mm铝盘或贴铜箔DXF"
            zf.write(os.path.join(dxf_dir, fn), f"{sub}/{fn}")
    stl_dir = os.path.join(MECH_DIR, "stl_3d_print_only")
    for fn in sorted(os.listdir(stl_dir)):
        if fn.endswith(".stl"):
            zf.write(os.path.join(stl_dir, fn), f"2_传嘉立创三维猴_11款抽壳减重STL/{fn}")
    zf.write(os.path.join(MECH_DIR, "FABRICATION_GUIDE.md"), "FABRICATION_GUIDE_加工与紧固件清单.md")
print("Packaged v3.0 split order ZIP:", zip_split)
