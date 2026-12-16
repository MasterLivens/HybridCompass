"""
High-resolution engineering renderer for Y3-Final v2 Stealth Hydrofoil Enclosure (v2.0):
  1. Y3_Render_1_DualPod_Hero_Iso.png          (Dual-Pod Bridge Bar hero perspective)
  2. Y3_Render_2_Standalone_Core_Exploded.png  (Standalone Core Pod 8-layer vertical exploded view)
  3. Y3_Render_3_Longitudinal_CrossSection.png (True B-Rep Y=0 cutaway cross-section verification)
  4. Y3_Render_4_Bottom_Wiring_And_Inserts.png (Underside exploded view: circular mount, twin hatches & M8)
  5. Y3_Render_5_Ortho_Top_Bottom.png          (True 90° Orthographic Top Plan + Bottom Underside 1:1 check!)
"""
import os
import math
import FreeCAD
import Part
import numpy as np
from PIL import Image, ImageDraw, ImageFont

V = FreeCAD.Vector
BASE_DIR = r"D:\Work\LowPriceCompass\mechanical\y3_enclosure"
FCSTD_PATH = os.path.join(BASE_DIR, "Y3_Enclosure_Assembly.FCStd")

COLORS = {
    "Core_Upper_Shell":   (244, 246, 249),
    "Bow_Upper_Shell":    (244, 246, 249),
    "Core_Lower_Shell":   (62,  76,  88),
    "Bow_Lower_Shell":    (62,  76,  88),
    "Core_Orange_Trim":   (238, 102, 26),
    "Bow_Orange_Trim":    (238, 102, 26),
    "Core_Light_Pipes":   (72,  208, 248),
    "Bow_Light_Pipes":    (72,  208, 248),
    "Core_M8_Insert":     (82,  98,  112),
    "Bow_M8_Insert":      (82,  98,  112),
    "Core_RF_Tray":       (220, 224, 230),
    "Bow_RF_Tray":        (220, 224, 230),
    "Core_EPDM_Seal":     (28,  32,  38),
    "Bow_EPDM_Seal":      (28,  32,  38),
    "Bridge_Rail_Body":   (60,  74,  86),
    "Bridge_Rail_Cover":  (78,  94,  108),
    "Marine_Pedestal":    (52,  64,  76),
    "REF_Core_PCB_v2":    (24,  118, 62),
    "REF_Bow_PCB_v2":     (24,  118, 62),
    "REF_Core_RF_Disc":   (208, 168, 86),
    "REF_Bow_RF_Disc":    (208, 168, 86),
    "REF_Core_Patch":     (230, 212, 186),
    "REF_Bow_Patch":      (230, 212, 186),
    "REF_Core_M8_Conns":  (34,  40,  48),   # Black IP68 M8 connectors matching Bottom Underside View!
    "REF_Bow_M8_Conn":    (34,  40,  48),
    "REF_Hidden_Cables":  (32,  148, 214),
}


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


def shape_to_mesh(name, shape, col_rgb, lin_def=0.45):
    shp = shape.copy()
    shp.cleaned()
    tris_p, tris_n = [], []
    for f in shp.Faces:
        pts, facets = f.tessellate(lin_def)
        if not pts or not facets:
            continue
        arr = np.array([[p.x, p.y, p.z] for p in pts], dtype=np.float32)
        idx = np.array(facets, dtype=np.int32)
        if f.Orientation == "Reversed":
            idx = idx[:, [0, 2, 1]]
        v0, v1, v2 = arr[idx[:, 0]], arr[idx[:, 1]], arr[idx[:, 2]]
        # Subdivide oversized triangles (>14 mm) so Painter's Algorithm never bleeds through thin shells
        for _ in range(3):
            e01 = np.linalg.norm(v1 - v0, axis=1)
            e12 = np.linalg.norm(v2 - v1, axis=1)
            e20 = np.linalg.norm(v0 - v2, axis=1)
            big = np.maximum(np.maximum(e01, e12), e20) > 14.0
            if not np.any(big):
                break
            bv0, bv1, bv2 = v0[big], v1[big], v2[big]
            m01, m12, m20 = 0.5 * (bv0 + bv1), 0.5 * (bv1 + bv2), 0.5 * (bv2 + bv0)
            v0 = np.concatenate([v0[~big], bv0, m01, m20, m01], axis=0)
            v1 = np.concatenate([v1[~big], m01, bv1, m12, m12], axis=0)
            v2 = np.concatenate([v2[~big], m20, m12, bv2, m20], axis=0)
        fn = np.cross(v1 - v0, v2 - v0)
        fn /= np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-8)
        tris_p.append(np.stack([v0, v1, v2], axis=1))
        tris_n.append(fn)
    edges = []
    for e in shp.Edges:
        if e.Length < 2.2:
            continue
        if e.Curve.__class__.__name__ == "Line":
            p0, p1 = e.Vertexes[0].Point, e.Vertexes[-1].Point
            edges.append([[p0.x, p0.y, p0.z], [p1.x, p1.y, p1.z]])
        else:
            pts = e.discretize(Number=min(18, max(6, int(e.Length / 7.0) + 3)))
            for i in range(len(pts) - 1):
                edges.append([[pts[i].x, pts[i].y, pts[i].z], [pts[i + 1].x, pts[i + 1].y, pts[i + 1].z]])
    t_arr = np.concatenate(tris_p, axis=0) if tris_p else np.zeros((0, 3, 3), dtype=np.float32)
    n_arr = np.concatenate(tris_n, axis=0) if tris_n else np.zeros((0, 3), dtype=np.float32)
    e_arr = np.array(edges, dtype=np.float32) if edges else np.zeros((0, 2, 3), dtype=np.float32)
    return (name, t_arr, n_arr, np.array(col_rgb, dtype=np.float32), e_arr)


def render_to_canvas(draw, W, H, x0, y0, pw, ph, mesh_list, az_deg, el_deg, target, scale, flip_up=False):
    az, el = math.radians(az_deg), math.radians(el_deg)
    fwd = np.array([-math.cos(el) * math.cos(az), -math.cos(el) * math.sin(az), -math.sin(el)], dtype=np.float32)
    if abs(fwd[2]) > 0.999:
        up0 = np.array([0.0, -1.0 if flip_up else 1.0, 0.0], dtype=np.float32)
    else:
        up0 = np.array([0.0, 0.0, 1.0], dtype=np.float32)
    right = np.cross(fwd, up0); right /= np.linalg.norm(right)
    up = np.cross(right, fwd); up /= np.linalg.norm(up)
    tgt = np.array(target, dtype=np.float32)
    view_dir = -fwd

    def proj(pts):
        d = pts - tgt
        return x0 + pw * 0.5 + (d @ right) * scale, y0 + ph * 0.5 - (d @ up) * scale, d @ fwd

    l1 = np.array([0.25, -0.35, 0.90], dtype=np.float32) if el_deg >= 0 else np.array([0.25, 0.35, -0.90], dtype=np.float32)
    l1 /= np.linalg.norm(l1)
    l2 = np.array([-0.55, 0.45, 0.45 if el_deg >= 0 else -0.45], dtype=np.float32); l2 /= np.linalg.norm(l2)

    items = []
    for name, tris, norms, base_col, edges in mesh_list:
        if len(tris) > 0:
            ndv = norms @ view_dir
            eff_n = np.where(ndv[:, None] < 0, -norms, norms)
            shade = np.clip(0.40 + 0.44 * np.maximum(0.0, eff_n @ l1) + 0.20 * np.maximum(0.0, eff_n @ l2), 0.24, 1.05)
            cols = np.clip(base_col[None, :] * shade[:, None], 0, 255).astype(np.uint8)
            sx, sy, sz = proj(tris.reshape(-1, 3))
            sx, sy, sz = sx.reshape(-1, 3), sy.reshape(-1, 3), sz.reshape(-1, 3)
            zm = sz.mean(axis=1)
            vis = (sx.max(axis=1) >= x0) & (sx.min(axis=1) < x0 + pw) & (sy.max(axis=1) >= y0) & (sy.min(axis=1) < y0 + ph)
            for i in np.nonzero(vis)[0]:
                items.append((float(zm[i]), 0,
                              [(float(sx[i, 0]), float(sy[i, 0])), (float(sx[i, 1]), float(sy[i, 1])), (float(sx[i, 2]), float(sy[i, 2]))],
                              (int(cols[i, 0]), int(cols[i, 1]), int(cols[i, 2]))))
        if len(edges) > 0:
            ex, ey, ez = proj(edges.reshape(-1, 3))
            ex, ey, ez = ex.reshape(-1, 2), ey.reshape(-1, 2), ez.reshape(-1, 2)
            ezm = ez.mean(axis=1) - 0.8
            evis = (ex.max(axis=1) >= x0) & (ex.min(axis=1) < x0 + pw) & (ey.max(axis=1) >= y0) & (ey.min(axis=1) < y0 + ph)
            ec = (88, 98, 112) if base_col.mean() > 160 else (34, 44, 56)
            for i in np.nonzero(evis)[0]:
                items.append((float(ezm[i]), 1, (float(ex[i, 0]), float(ey[i, 0]), float(ex[i, 1]), float(ey[i, 1])), ec))

    items.sort(key=lambda x: x[0], reverse=True)
    for _, kind, geom, col in items:
        if kind == 0:
            draw.polygon(geom, fill=col)
        else:
            draw.line(geom, fill=col, width=1)
    return proj


def render_view(mesh_list, az_deg, el_deg, target, scale, title, subtitle, callouts, out_path, bg=(242, 245, 250)):
    W, H = 1920, 1180
    img = Image.new("RGB", (W, H), bg)
    draw = ImageDraw.Draw(img)
    proj = render_to_canvas(draw, W, H, 0, 74, W, H - 74, mesh_list, az_deg, el_deg, target, scale)

    draw.rectangle([0, 0, W, 74], fill=(16, 25, 42))
    f_t, f_s, f_tag = load_font(25, True), load_font(16, False), load_font(17, True)
    draw.text((24, 11), title, fill=(248, 250, 252), font=f_t)
    draw.text((24, 45), subtitle, fill=(148, 168, 196), font=f_s)

    for pt3d, box_xy, text in callouts:
        px, py, _ = proj(np.array([pt3d], dtype=np.float32))
        ax, ay = float(px[0]), float(py[0])
        bx, by = box_xy
        bb = draw.textbbox((0, 0), text, font=f_tag)
        tw, th = bb[2] - bb[0], bb[3] - bb[1]
        rx0, ry0, rx1, ry1 = bx - tw * 0.5 - 10, by - th * 0.5 - 6, bx + tw * 0.5 + 10, by + th * 0.5 + 6
        cx_n, cy_n = max(rx0, min(rx1, ax)), max(ry0, min(ry1, ay))
        draw.line([(ax, ay), (cx_n, cy_n)], fill=(224, 72, 24), width=2)
        draw.ellipse([ax - 4, ay - 4, ax + 4, ay + 4], fill=(224, 72, 24), outline=(255, 255, 255), width=2)
        draw.rectangle([rx0, ry0, rx1, ry1], fill=(255, 255, 255), outline=(224, 72, 24), width=2)
        draw.text((rx0 + 10, ry0 + 4), text, fill=(15, 23, 42), font=f_tag)

    img.save(out_path, optimize=True)
    print("Rendered:", out_path)


def main():
    doc = FreeCAD.openDocument(FCSTD_PATH)

    # 1. Dual-Pod Bridge Bar Hero Isometric
    hero_names = [
        "Core_Upper_Shell", "Core_Lower_Shell", "Core_Orange_Trim", "Core_Light_Pipes", "Core_M8_Insert",
        "Bow_Upper_Shell", "Bow_Lower_Shell", "Bow_Orange_Trim", "Bow_Light_Pipes", "Bow_M8_Insert",
        "Bridge_Rail_Body", "Bridge_Rail_Cover", "Marine_Pedestal",
    ]
    hero_m = [shape_to_mesh(nm, doc.getObject(nm).Shape, COLORS[nm], 0.45) for nm in hero_names]
    render_view(
        hero_m, az_deg=-46, el_deg=28, target=[0, 0, 10], scale=2.15,
        title="1. Y3-Final v2 隐形水翼外壳总装透视图（v2.0 1:1 对齐正俯视/仰视图 · 250×104×30mm · 350mm 基线）",
        subtitle="前后平头圆角 65:35 风筝菱形 (鼻宽26/尾宽34mm · 四折面抬高脊台白壳) + 720×60→44×14mm 平头圆润桨叶底梁",
        callouts=[
            ([260, 0, 34],   (1430, 175), "前舱 Bow Pod (250×104×30mm · 100% 共模)"),
            ([310, -12, 28], (1470, 325), "Y3_03: 全包平头鼻抗UV安全橙卡扣嵌条"),
            ([205, -42, 26], (1450, 490), "Y3_04: 侧翼 52mm 雾面 PC 冰蓝/暖黄细缝导光条"),
            ([0, 0, 14],     (960, 195),  "Y3_08A: 平头圆润桨叶中空底梁 (720×60→44×14mm)"),
            ([0, 0, -24],    (960, 880),  "Y3_09: 居中圆形 Ø56/Ø66 4×M4 + 1\"-14 UNS 底座"),
            ([-180, 0, 44],  (460, 210),  "后舱 Core Pod (四折面中央抬高脊台 · 零顶/侧孔)"),
            ([-340, 0, 8],   (380, 740),  "流线圆润桨叶翼端 (双舱翼尖优雅悬挑 22mm/侧)"),
        ],
        out_path=os.path.join(BASE_DIR, "Y3_Render_1_DualPod_Hero_Iso.png"),
    )

    # 2. Standalone Core Pod 8-Layer Vertical Exploded Assembly View (un-rotate 180° so Bow points +X!)
    exp_specs = [
        ("Core_Upper_Shell",  +116.0),
        ("Core_Orange_Trim",  +92.0),
        ("REF_Core_Patch",    +68.0),
        ("REF_Core_RF_Disc",  +54.0),
        ("Core_RF_Tray",      +38.0),
        ("REF_Core_PCB_v2",   +14.0),
        ("Core_EPDM_Seal",    +28.0),
        ("Core_Light_Pipes",  -4.0),
        ("Core_Lower_Shell",  -14.0),
        ("Core_M8_Insert",    -48.0),
        ("REF_Core_M8_Conns", -64.0),
        ("Marine_Pedestal",   -90.0),
    ]
    exp_m = []
    for nm, dz in exp_specs:
        s = doc.getObject(nm).Shape.copy()
        if nm != "Marine_Pedestal":
            s.translate(V(175.0, 0.0, -14.0))
            s.rotate(V(0, 0, 0), V(0, 0, 1), 180.0)
            s.translate(V(0.0, 0.0, dz))
        else:
            s.translate(V(0.0, 0.0, dz))
        exp_m.append(shape_to_mesh(nm, s, COLORS[nm], 0.45))

    render_view(
        exp_m, az_deg=-48, el_deg=22, target=[0, 0, 16], scale=2.95,
        title="2. 单机核心舱（Standalone Core Pod v2.0）全层级垂直爆炸装配图（250×104×30mm 平头风筝菱形）",
        subtitle="顶部零开孔 · 中央 Ø56mm 圆形 4×M4 底座与尾部独立梯形双 M8 压板前后分离零干涉",
        callouts=[
            ([0, 0, 144],    (460, 175),  "Y3_01: 陶瓷白 ASA 上壳 (四折面中央抬高脊台)"),
            ([110, 0, 106],  (1430, 210), "Y3_03: 国际安全橙包鼻前缘嵌条"),
            ([0, 0, 86],     (450, 310),  "35×35mm 双频陶瓷天线 + Ø58mm 铜/铝反射地盘"),
            ([0, 0, 52],     (1430, 355), "Y3_06: 内置无磁天线托架 (居中直对中央高脊台)"),
            ([25, 0, 21],    (440, 480),  "Core PCB v2.0 (144×64 平头风筝板 · 6600mm² 大面积)"),
            ([70, -22, 41],  (1450, 495), "Y3_07: 整周连续 Ø2.0mm EPDM 防水密封圈"),
            ([-15, -45, -5], (440, 680),  "Y3_02: 深海岩板灰下壳 (中央圆形 4×M4 座 + 尾部梯形槽)"),
            ([-60, 0, -48],  (1430, 690), "Y3_05A: 尾部独立梯形双 IP68 M8 压板 (副舱换单孔)"),
            ([0, 0, -112],   (460, 880),  "Y3_09: 通用 Ø56mm 圆形 4×M4 + 1\"-14 UNS 底座"),
        ],
        out_path=os.path.join(BASE_DIR, "Y3_Render_2_Standalone_Core_Exploded.png"),
    )

    # 3. True B-Rep Longitudinal Mid-Plane Cross-Section (Y >= 0 half kept!)
    cut_box = Part.makeBox(950.0, 200.0, 200.0, V(-475.0, -200.0, -80.0))
    sec_names = [
        "Core_Upper_Shell", "Core_Lower_Shell", "Core_Orange_Trim", "Core_M8_Insert", "Core_RF_Tray", "Core_EPDM_Seal",
        "REF_Core_PCB_v2", "REF_Core_RF_Disc", "REF_Core_Patch", "REF_Core_M8_Conns",
        "Bridge_Rail_Body", "Bridge_Rail_Cover", "Marine_Pedestal", "REF_Hidden_Cables",
    ]
    sec_m = []
    for nm in sec_names:
        s_cut = doc.getObject(nm).Shape.cut(cut_box)
        if s_cut.Volume > 1e-3:
            sec_m.append(shape_to_mesh(nm, s_cut, COLORS[nm], 0.40))

    render_view(
        sec_m, az_deg=-86, el_deg=14, target=[-125, 0, 10], scale=3.8,
        title="3. 核心舱与中空桨叶底梁 1:1 纵向中心剖面（v2.0 · Y = 0 实切干涉与净空核验图）",
        subtitle="核验：中央高脊台距 35×35×6mm 天线净空 ≥5.0mm · 圆形底座座与内向双 M8 梯形插槽完全分离 · 8 芯线经双盖板直入底座空心轴",
        callouts=[
            ([-175, 0, 44],   (520, 195),  "四折面中央高脊台总高 30.0mm (天线顶净空 ≥5.0mm)"),
            ([-175, 0, 32],   (1360, 210), "35×35×6mm L1/L5 陶瓷天线 + Ø58 反射盘"),
            ([-225, 0, 22],   (380, 355),  "ESP32-S3 天线伸入纯塑料外侧平鼻净空区"),
            ([-122, 0, 10],   (1390, 355), "尾部梯形双 IP68 M8 航插直落底梁内侧线腔"),
            ([-65, 0, 5],     (1380, 670), "8 芯防水总线经底梁双检修盖板直通居中底座"),
            ([0, 0, -24],     (1360, 860), "主干线经居中 Ø20mm 空心轴穿入船体甲板"),
        ],
        out_path=os.path.join(BASE_DIR, "Y3_Render_3_Longitudinal_CrossSection.png"),
    )

    # 4. Underside Oblique Exploded View
    bot_m = []
    for nm in [
        "Core_Upper_Shell", "Core_Lower_Shell", "Core_Orange_Trim", "Core_M8_Insert", "REF_Core_M8_Conns",
        "Bow_Upper_Shell", "Bow_Lower_Shell", "Bow_Orange_Trim", "Bow_M8_Insert", "REF_Bow_M8_Conn",
        "Bridge_Rail_Body", "REF_Hidden_Cables",
    ]:
        bot_m.append(shape_to_mesh(nm, doc.getObject(nm).Shape, COLORS[nm], 0.45))
    cov_s = doc.getObject("Bridge_Rail_Cover").Shape.copy(); cov_s.translate(V(0, 0, -50.0))
    ped_s = doc.getObject("Marine_Pedestal").Shape.copy();   ped_s.translate(V(0, 0, -90.0))
    bot_m.append(shape_to_mesh("Bridge_Rail_Cover", cov_s, COLORS["Bridge_Rail_Cover"], 0.45))
    bot_m.append(shape_to_mesh("Marine_Pedestal", ped_s, COLORS["Marine_Pedestal"], 0.45))

    render_view(
        bot_m, az_deg=-52, el_deg=-26, target=[0, 0, -20], scale=2.15,
        title="4. 底面仰视拆解图（中央圆形 4×M4 安装座 + 左右双齐平矩形检修盖板 + 尾部梯形 M8 压板）",
        subtitle="100% 复刻 Bottom Underside View：双舱梯形 M8 压板朝内探入左右双检修腔，居中 Ø66mm 圆形 4 孔底座与单机接口完全统一",
        callouts=[
            ([-115, 0, 12],   (420, 210),  "Core Pod 尾部梯形双 M8 压板 (直入左检修腔)"),
            ([118, 0, 12],    (1480, 215), "Bow Pod 尾部梯形单 M8 压板 (直入右检修腔)"),
            ([0, 0, 4],       (960, 200),  "底梁居中 Ø66mm 圆形 4×M4 底座凸台 (零悬臂弯矩)"),
            ([122, 0, -50],   (1430, 660), "Y3_08B×2: 左右对称齐平 4 螺丝密封盖板 (带排水微孔)"),
            ([0, 0, -125],    (960, 915),  "Y3_09: 船用 1\"-14 UNS 桅杆内螺纹 + 4 孔法兰底座"),
        ],
        out_path=os.path.join(BASE_DIR, "Y3_Render_4_Bottom_Wiring_And_Inserts.png"),
    )

    # 5. TRUE 90° ORTHOGRAPHIC TOP PLAN & BOTTOM UNDERSIDE 4-PANEL SHEET (Direct 1:1 comparison with 17_Y3_TOP_AND_BOTTOM_VIEWS.md!)
    W5, H5 = 1920, 1180
    img5 = Image.new("RGB", (W5, H5), (235, 239, 244))
    d5 = ImageDraw.Draw(img5)
    d5.rectangle([0, 0, W5, 74], fill=(16, 25, 42))
    f_t, f_s, f_lbl = load_font(25, True), load_font(16, False), load_font(18, True)
    d5.text((24, 11), "5. Y3-Final v2 (Enclosure v2.0) 90° 正俯视图与正仰视底面工程图（1:1 复核设计原图比例）", fill=(248, 250, 252), font=f_t)
    d5.text((24, 45), "左上/左下：单机核心舱（250×104mm · 鼻26/尾34mm · 65:35风筝 · 圆座+梯形双M8）｜ 右上/右下：双舱合体（720×60→44mm 平头桨叶底梁 + 双矩形盖板）", fill=(148, 168, 196), font=f_s)

    # Panel dividers
    d5.line([(620, 90), (620, H5 - 20)], fill=(190, 200, 212), width=2)
    d5.line([(20, 625), (W5 - 20, 625)], fill=(190, 200, 212), width=2)

    # Build Standalone Core Pod local-origin meshes (Bow pointing LEFT -X to match design/17_Y3_TOP_AND_BOTTOM_VIEWS.md!)
    solo_names = ["Core_Upper_Shell", "Core_Lower_Shell", "Core_Orange_Trim", "Core_Light_Pipes", "Core_M8_Insert", "REF_Core_M8_Conns"]
    solo_m = []
    for nm in solo_names:
        s = doc.getObject(nm).Shape.copy()
        s.translate(V(175.0, 0.0, -14.0))  # Already bow-left (-X) since Core was rotated 180°!
        solo_m.append(shape_to_mesh(nm, s, COLORS[nm], 0.35))

    dual_top_m = [shape_to_mesh(nm, doc.getObject(nm).Shape, COLORS[nm], 0.40) for nm in [
        "Core_Upper_Shell", "Core_Lower_Shell", "Core_Orange_Trim", "Core_Light_Pipes",
        "Bow_Upper_Shell", "Bow_Lower_Shell", "Bow_Orange_Trim", "Bow_Light_Pipes",
        "Bridge_Rail_Body",
    ]]
    dual_bot_m = [shape_to_mesh(nm, doc.getObject(nm).Shape, COLORS[nm], 0.40) for nm in [
        "Core_Upper_Shell", "Core_Lower_Shell", "Core_Orange_Trim",
        "Bow_Upper_Shell", "Bow_Lower_Shell", "Bow_Orange_Trim",
        "Bridge_Rail_Body", "Bridge_Rail_Cover",
    ]]

    # Top-Left: Standalone Top Plan (az=-90, el=+90)
    render_to_canvas(d5, W5, H5, 20, 90, 580, 510, solo_m, az_deg=-90, el_deg=89.9, target=[-22, 0, 15], scale=1.95)
    d5.text((195, 578), "STANDALONE CORE - TOP (正俯视)", fill=(30, 41, 59), font=f_lbl)

    # Top-Right: Dual-Pod Top Plan (az=-90, el=+90)
    render_to_canvas(d5, W5, H5, 640, 90, 1260, 510, dual_top_m, az_deg=-90, el_deg=89.9, target=[0, 0, 15], scale=1.55)
    d5.text((1115, 578), "DUAL-POD BRIDGE BAR - TOP (正俯视)", fill=(30, 41, 59), font=f_lbl)

    # Bottom-Left: Standalone Bottom Underside (az=-90, el=-90, flip_up=True so bow stays LEFT!)
    render_to_canvas(d5, W5, H5, 20, 640, 580, 510, solo_m, az_deg=-90, el_deg=-89.9, target=[-22, 0, 15], scale=1.95, flip_up=True)
    d5.text((175, 1125), "STANDALONE CORE - BOTTOM (正仰视底面)", fill=(30, 41, 59), font=f_lbl)

    # Bottom-Right: Dual-Pod Bottom Underside (az=-90, el=-90)
    render_to_canvas(d5, W5, H5, 640, 640, 1260, 510, dual_bot_m, az_deg=-90, el_deg=-89.9, target=[0, 0, 15], scale=1.55, flip_up=True)
    d5.text((1095, 1125), "DUAL-POD BRIDGE BAR - BOTTOM (正仰视底面)", fill=(30, 41, 59), font=f_lbl)

    p5 = os.path.join(BASE_DIR, "Y3_Render_5_Ortho_Top_Bottom.png")
    img5.save(p5, optimize=True)
    print("Rendered:", p5)


if __name__ == "__main__":
    main()
