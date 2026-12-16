# 本地 ComfyUI MCP 实测与路线 3 新外观（Style Y5 / Y6 · 独立存档）

已成功打通您局域网 `192.168.1.4:8188` 上的 **ComfyUI MCP**，分别实测了 **`image_qwen_image_2_1_t2i`（Qwen Image 2.1）** 与 **`image_z_image_turbo`（Z-Image-Turbo）** 两个文生图流程，**单张仅需约 7 ~ 10 秒，零额度限制，工业设计渲染质感极佳！**

> [!NOTE]
> **全系列历史方案独立存档索引（均未覆盖）**：
> - 初始三形态（A / B / C）：[appearance_design_concepts.md](./01_appearance_design_concepts.md)
> - 方案 B-v2 / v3 / v4：[scheme_b_modular_design.md](./02_scheme_b_v2_drop_on_sleeve.md) · [scheme_b_v3_axial_sleeve_design.md](./03_scheme_b_v3_axial_sleeve.md) · [scheme_b_v4_deep_wrap_screw_lock.md](./04_scheme_b_v4_deep_wrap_screw_lock.md)
> - 三大路线对比（B-v4 / X / Y）：[scheme_b_final_variants_visual_compare.md](./05_scheme_b_final_variants_compare.md)
> - 路线 3 非圆形外观（Y1 / Y2 / Y3）：[scheme_y_style_explorations.md](./06_scheme_y1_y2_y3_styles.md)
> - 路线 3 共模与抗 UV 工艺笔记：[scheme_y_shared_mold_uv_proof.md](./07_scheme_y_shared_mold_uv_proof.md)
> - **当前文档**：本地 ComfyUI 实测效果（Style Y5 / Y6）

---

## 1. 实测主力推荐：Qwen Image 2.1（`image_qwen_image_2_1_t2i` · 7.2 秒/张）

### ① Style Y5-A：星舰飞梭 · 100% 共模前后串联版（居中直梁 + 抗 UV 国际橙尖端嵌件）

![Style Y5-A：Qwen Image 2.1 生成的星舰飞梭 100% 共模前后串联版](./images/LPC_StyleY5_Tandem_Qwen21.png)

- **生图质量评价**：**极其惊艳！** 7.2 秒直接出 KeyShot 旗舰级光影，精准执行了「两颗 100% 同模星舰棱面舱 + 前后串联居中细梁 + 底部无外露线 + 抗 UV 国际橙尖端嵌件 + 极细冰蓝灯缝」全部要求！
- **外观与工程亮点**：比 Y3 内部空间更饱满（轻松装入 `100×86 mm` 主板），又不失游艇与星舰的锋利雕塑美感，而且两颗完全共模（仅开一套主壳模具）。

### ② Style Y5-B（意外惊喜彩蛋）：星舰飞梭 · 双体船横向并列版（Catamaran Style）

![Style Y5-B：Qwen Image 2.1 生成的双体船并列式星舰飞梭](./images/LPC_StyleY5_Qwen21.png)

- **灵感启发**：双天线卫星罗经在物理上**既可以前后串联（0° 轴），也可以左右横向并列（90° 轴，固件加 90° 偏置即可，定向精度完全一样！）**——这种「双体快艇式」并列形态在视觉上充满力量感且前后尺寸更紧凑！

---

## 2. 实测对比：Z-Image-Turbo（`image_z_image_turbo` · 约 8 秒/张）

### ③ Style Y6：意式游艇悬浮穹翼（Z-Image-Turbo 实测）

![Style Y6：Z-Image-Turbo 生成的意式游艇悬浮穹翼](./images/LPC_StyleY6_ZImageTurbo.png)

- **生图质量评价**：材质光影极其干净高级（类似 Riva 豪华游艇雕塑），但对复杂多组件空间关系（如“两颗独立舱分开装在底梁两端”）的指令遵循度略弱于 **Qwen Image 2.1**（倾向于把两颗自动融合成一整片悬浮一体机翼）。

---

## 3. 两个本地流程实测结论

| 模型流程 | 耗时 | 工业设计质感 | 复杂结构指令遵循度 | 推荐使用场景 |
|---|---|---|---|---|
| **`image_qwen_image_2_1_t2i`（Qwen Image 2.1）** | **~7.2 秒** | ★★★★★ 旗舰 KeyShot 级 | **★★★★★ 极强**（精准控双舱/共模/位置/细节） | **主力方案生成与多风格批量探索** |
| **`image_z_image_turbo`（Z-Image-Turbo）** | **~8 秒** | ★★★★★ 极简材质惊艳 | ★★★☆☆ 复杂装配易自动融合 | 单体灵感发散 / 一体机概念探索 |

---

## 接下来我们拥有“无限出图自由”了！

您看中了上面的 **Y5-A（星舰飞梭前后串联）**、**Y5-B（双体船并列）**、还是想用 **Qwen Image 2.1** 再一口气多刷几套新风格（比如 **意式悬浮穹翼双舱版 Y6 / 仿生流体翼修正版 Y4 / 碳纤+陶瓷白竞技帆船风 Y7**），或者用 **`image_qwen_image_2_1_image_edit`** 直接对您最喜欢的一张图做局部精修（改角度、出三视图、改配色）？您点菜，我 7 秒一张秒出！
