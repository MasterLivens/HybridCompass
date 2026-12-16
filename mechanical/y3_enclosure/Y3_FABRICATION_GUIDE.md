# LowPriceCompass Y3-Final v2 隐形水翼外壳 (`Enclosure v2.0`) — 3D 打印打样与装配指南

> **设计依据**：1:1 精确对齐正俯视与正仰视工程图 [17_Y3_TOP_AND_BOTTOM_VIEWS.md](file:///d:/Work/LowPriceCompass/design/17_Y3_TOP_AND_BOTTOM_VIEWS.md)（[正俯视图](file:///d:/Work/LowPriceCompass/design/images/style_y3_top_plan_view.jpg) · [正仰视底面图](file:///d:/Work/LowPriceCompass/design/images/style_y3_bottom_underside_view_aligned.jpg)）与 [Y3_ENCLOSURE_DESIGN_SPEC.md](file:///d:/Work/LowPriceCompass/mechanical/Y3_ENCLOSURE_DESIGN_SPEC.md)。
> **10 秒一键参数化重算**：全部顶层尺寸（`POD_X_BOW/STERN/WING`、`POD_HW/BOW_HW/STERN_HW`、`BASELINE_MM`、`DUAL_POD_MIRROR`、`RAIL_WID_CTR/END/H`）均位于 [build_y3_enclosure.py](file:///d:/Work/LowPriceCompass/mechanical/scripts/build_y3_enclosure.py) 顶部。

---

## 一、核心工程校验结论（`v2.0` 1:1 正交图锁定 · 19 项零干涉 + 全单连通实体）

- **单体平头圆角风筝菱形水翼舱（Core Pod / Bow Pod 100% 共模）**：
  - 外包络：**`250.0 × 104.0 × 30.0 mm`**（`65%` 前鼻 : `35%` 后尾，平头圆角鼻宽 **`26.0 mm`** / 尾宽 **`34.0 mm`**，彻底消除过尖针角）；
  - 上壳四折面结构：中央抬高流线弧拱脊台 + 左右大斜角隐形翼面，顶/侧零开孔；
  - 底部工程布局：居中 **`Ø56 mm` 圆形 4×M4（`28×28 mm` 方阵）安装座** 与 **尾部独立梯形可替换 M8 压板** 前后完全分离，单机装座与插拔双 M8 零干涉。
- **居中平头圆润桨叶中空底梁（默认 `350.0 mm` 基线）**：
  - 外包络：**`720.0 × 60.0 → 44.0 × 14.0 mm`**（顶面 100% 盲封防水，双舱翼尖优雅悬挑 `22.0 mm/侧`）；
  - 底面复刻正仰视图：正中 **`Ø66 mm` 圆形 4×M4 桅杆座** + 左右对称 **2 块齐平 4 螺丝矩形密封盖板**（各带 `Ø3.0 mm` 排水微孔），8 芯 M8 线全隐身藏于底梁内部。
- **B-Rep 校验结果**：10 款制造件全部 `Solids == 1`、`Valid == True`；19 项内外部配对布尔交集体积均为 **`0.0000 mm³`**。

---

## 二、首版 3D 打印打样零件清单（`stl_3d_print/` & `fab_parts/`）

| 编号 | STL / STEP 文件名 | 单件体积 | 双舱完整版数量 | 单机版数量 | 材质 / CMF 规范 |
|---|---|---:|---:|---:|---|
| **`Y3_01`** | `Y3_01_Upper_Shell_ASA_White_x2` | `66.18 cm³` | **2** | 1 | **抗 UV 陶瓷航海白 ASA**（四折面弧拱脊台，纯透波严禁碳纤） |
| **`Y3_02`** | `Y3_02_Lower_Shell_ASA_SlateGrey_x2` | `55.93 cm³` | **2** | 1 | **抗 UV 深海岩板灰 ASA / PA66+GF30**（居中圆座 + 尾部梯形 M8 槽） |
| **`Y3_03`** | `Y3_03_Bow_Orange_Trim_ASA_x2` | `1.27 cm³` | **2** | 1 | **抗 UV 国际安全橙 ASA** 包鼻平齐前缘嵌条（上下双视角可见） |
| **`Y3_04`** | `Y3_04_Side_Light_Pipe_PC_x4` | `0.42 cm³` | **4** | 2 | **雾面透明 PC / PMMA** 侧翼 `52 mm` 细缝导光条（每舱左右各 1） |
| **`Y3_05A`** | `Y3_05A_Core_Dual_M8_Insert_x1` | `4.09 cm³` | **1** | 1 | 深海岩板灰 ASA（**Core Pod 尾部梯形双 M8 压板**，`22 mm` 中心距） |
| **`Y3_05B`** | `Y3_05B_Bow_Single_M8_Insert_x1` | `4.21 cm³` | **1** | 0 | 深海岩板灰 ASA（**Bow Pod 尾部梯形单 M8 压板**） |
| **`Y3_06`** | `Y3_06_Internal_RF_Antenna_Tray_x2` | `4.00 cm³` | **2** | 1 | ASA / PA66（内置居中天线托架，承载 `Ø58` 地盘 + `35×35` 天线） |
| **`Y3_08A`** | `Y3_08A_Bridge_Rail_Blade_Bar_x1` | `372.08 cm³` | **1** | 0 | **深海岩板灰 ASA / PA66+GF30**（`720×60→44×14 mm` 平头桨叶底梁） |
| **`Y3_08B`** | `Y3_08B_Bridge_Rail_Bottom_Cover_x2` | `11.57 cm³` | **2** | 0 | 深海岩板灰 ASA（左右对称齐平 4 螺丝矩形密封盖板，各带 Ø3 排水孔） |
| **`Y3_09`** | `Y3_09_Marine_Mast_Pedestal_x1` | `65.91 cm³` | **1** | 1 | 深海岩板灰 PA66+GF30（圆形 `Ø56` 接口 + `1"-14 UNS` 桅杆 + 4 孔法兰） |
| **合计** | **共 10 款文件（全部 `Solids=1` 零警告）** | — | **18 件 (`725.86 cm³`)** | **8 件 (`198.22 cm³`)** | 单机套打样树脂体积约 **`198 cm³`**（约 ¥100） |

---

## 三、标准无磁紧固件、密封件与 IP68 M8 航插配套表

> **严苛无磁红线**：全机严禁混入任何铁、碳钢或普通 201/304 不锈钢螺丝与热熔螺母！

| 物料规格 | 强制材质要求 | 双舱用量 | 安装部位 |
|---|---|---:|---|
| **低剖面 IP68 M8 8 芯黑色面板穿舱母座（带 O 圈与螺母）** | **PA66 全塑壳 或 H62 无磁黄铜镀金** | **3 只** | Core 尾部梯形压板 `Y3_05A` × 2（间距 `22 mm`）；Bow `Y3_05B` × 1 |
| **IP68 M8 8 芯 90° 弯头对插防水短跳线（长约 `300 mm`）** | 船用耐油耐盐雾 PUR 护套 + 全塑/黄铜头 | **1 条** | 隐藏收纳于 `Y3_08A` 中空底梁内直连左右内向 M8 口 |
| **IP68 M8 防丢系绳防水盲帽** | PA66 尼龙带硅胶垫与防丢绳 | **1 只** | 单机模式时旋紧封闭 Core Pod 尾部外侧扩展口 |
| **`Ø2.0 mm` 连续 EPDM 橡胶密封条 / O 型圈** | 耐臭氧抗 UV 船用 EPDM（硬度 60A） | **2 圈** | 嵌于上下壳分模面连续密封槽（单圈周长约 `530 mm`） |
| **M3 × 5 mm / M2.5 × 4 mm 热熔嵌件螺母** | **H62 无磁黄铜** | **32 颗** | 上壳合模柱(12×M3)、PCB 柱(8×M3)、双矩形盖板(8×M3)、梯形 M8 压板(8×M2.5) |
| **M4 × 5 mm 热熔嵌件螺母** | **H62 无磁黄铜** | **12 颗** | 双舱圆形底座(8) + 底梁正中圆形底座(4)，统一 `28 × 28 mm` 方阵 |
| **M3 / M2.5 沉头及杯头螺丝** | **PA66 尼龙 或 TC4 钛合金** | **32 颗** | 隐藏式底进合模、锁紧梯形压板与双矩形底盖 |
| **M4 × 14 mm 内六角螺栓** | **PA66 尼龙 或 TC4 钛合金** | **12 颗** | 舱体锁固于底梁 / 底座锁固于底梁或单机 |
| **`Ø4 × 10 mm` 精密圆柱定位销** | **H62 无磁黄铜 或 POM 赛钢** | **6 根** | 位于 `(0, ±21.0) mm`，实现 `< 0.05°` 艏向找正 |
| **`Ø58 × 1.0 mm` 天线反射地盘** | **双面覆铜 FR-4 或 6061 无磁铝** | **2 片** | 贴合嵌入 `Y3_06` 居中天线托架凹槽，托载 `35×35×6 mm` 双频陶瓷天线 |

---

## 四、配套可视化与交互文件

- **FreeCAD 总装源文件**：[Y3_Enclosure_Assembly.FCStd](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Enclosure_Assembly.FCStd)
- **标准三维总装 STEP**：[双舱合体完整版 STEP](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Enclosure_DualPod_With_Internals.step) ｜ [单机核心版 STEP](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Enclosure_Standalone_Core.step)
- **三形态交互式 WebGL 3D 爆炸与透视预览页**：[y3_enclosure_3d_guide.html](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/y3_enclosure_3d_guide.html)
- **5 张高清工程与正交比对渲染图**：
  - [5. 90° 正俯视 + 正仰视底面四宫格比对图（强烈推荐直接对照设计图）](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Render_5_Ortho_Top_Bottom.png)
  - [1. 双舱合体水翼杆透视（v2.0）](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Render_1_DualPod_Hero_Iso.png)
  - [2. 单机核心舱垂直爆炸图](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Render_2_Standalone_Core_Exploded.png)
  - [3. 纵向中心 Y=0 实切剖面核验图](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Render_3_Longitudinal_CrossSection.png)
  - [4. 底面圆形底座 + 双盖板与梯形 M8 拆解图](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/Y3_Render_4_Bottom_Wiring_And_Inserts.png)
