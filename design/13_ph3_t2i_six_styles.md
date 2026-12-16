# `image_p_h3_t2i`（P-H3）同提示词 6 套风格实测画廊（独立存档）

已直接调用您服务器上保存的 **`image_p_h3_t2i.json`** 工作流（`minimax_h3_fl2va_pruned_int8_convrot` + `p-h3-image_lora_bf16`，关闭自动扩写以保证与上一轮提示词 100% 严格对齐），生成了 **Style Y5-A + S1 ~ S5** 全部 6 张高清 16:9 对比图（独立存档，未覆盖此前任何方案）。

> [!NOTE]
> **同提示词模型横向对照入口**：
> - `Qwen Image 2.1 (int8)` 版：[qwen21_five_styles_gallery.md](./11_qwen21_int8_five_styles.md) · [comfyui_y5_y6_test_showcase.md](./10_comfyui_y5_y6_test.md)
> - `Qwen Image 2.1 (bf16)` 版：[qwen21_bf16_showcase_y5a.md](./12_qwen21_bf16_showcase.md)
> - **当前文档**：`P-H3 (image_p_h3_t2i)` 版

---

## 1. Style Y5-A：星舰飞梭（P-H3 版）

![P-H3 Style Y5-A 星舰飞梭](./images/LPC_PH3_Y5A_Tandem.png)

## 2. Style S1：意式悬浮穹翼（P-H3 版）

![P-H3 Style S1 意式悬浮穹翼](./images/LPC_PH3_S1_FloatingCanopy.png)

## 3. Style S2：北欧极简雕塑（P-H3 版）

![P-H3 Style S2 北欧极简雕塑](./images/LPC_PH3_S2_NordicMinimal.png)

## 4. Style S3：美洲杯竞技碳纤（P-H3 版）

![P-H3 Style S3 美洲杯竞技碳纤](./images/LPC_PH3_S3_RacingCarbonFoil.png)

## 5. Style S4：机能硬核航海（P-H3 版）

![P-H3 Style S4 机能硬核航海](./images/LPC_PH3_S4_TacticalExoFrame.png)

## 6. Style S5：仿生海洋背鳍（P-H3 版）

![P-H3 Style S5 仿生海洋背鳍](./images/LPC_PH3_S5_BiomimeticHydroFin.png)

---

## 7. `P-H3` vs. `Qwen Image 2.1 (int8)` 实测对比总结

| 对比维度 | `image_p_h3_t2i`（P-H3） | `image_qwen_image_2_1_t2i`（int8） |
|---|---|---|
| **3/4 立体视角与同向一致性** | **★★★★★ 极强**（6 张全部精准 3/4 立体视角、双舱 100% 同向朝船首，零镜像错误） | ★★★★☆ 偶尔给正侧视图，或把双舱画成背向对称 |
| **工业细节与锐度** | **★★★★★ 极锐利**（尤其 S3 碳纤织纹、S4 防撞外骨骼与刻度盘细节炸裂） | ★★★★☆ 表面过渡柔和高级，偏极简柔光 |
| **造型抽象度** | 偏写实字面遵循（所以 S5 写“dolphin”会直接画出仿真海豚鳍） | 更偏向抽象工业设计语言转译 |
| **推荐分工** | **主力结构/3/4立体外观探索**（尤其适合硬核机能 S4、竞技碳纤 S3、星舰 Y5-A） | **平时极简柔光探索用 `int8`，最终定稿精修时可按需切 `bf16`** |

---

## 接下来您最想锁定哪一套方案进入 FreeCAD 1:1 实体建模？

这几轮下来，**P-H3 版 S3（美洲杯竞技碳纤）**、**P-H3 版 S4（机能硬核航海）**、**P-H3 / Qwen 版 Y5-A（星舰飞梭）** 以及 **S2（北欧极简雕塑，最省模具费）** 都是完成度极高的候选！请告诉我您最终定哪一套（以及是否还需要补单机视角/微调），我随时为您启动 **FreeCAD 1:1 实体与 3D 打印建模**！
