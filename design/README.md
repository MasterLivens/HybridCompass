# LowPriceCompass 外观工业设计归档 (`design/`)

本目录存放 **LowPriceCompass** 船用双天线卫星罗经 + 九轴磁罗经的全部外观工业设计文档、渲染效果图及后续外壳 3D 结构设计资料。所有文档均使用相对路径引用 `./images/`，可在 Git / VS Code 中直接离线预览。

---

## 最终定稿方案

- **[15_Y3_FINAL_v2_SPEC.md](./15_Y3_FINAL_v2_SPEC.md)** — **Y3-Final v2（超薄前后双尖菱形隐形水翼 · 单机与双舱 100% 同模一致版）**
  - **整机架构**：路线 3（Scheme Y）— 两颗 100% 同模独立水翼舱 + 居中流线翼型中空底梁 + 底部隐藏 IP68 船规 M8 8 芯螺纹防水接口（外部 0 飞线、0 侧孔，兼顾一体游艇杆与分体 1~2 m 长基线外拉玩法）
  - **CMF 规范**：抗 UV 哑光陶瓷航海白 ASA 上壳 + 深海岩板灰下舱与中空底梁 + 抗 UV 国际安全橙 ASA 前缘独立嵌条（5~10 年不褪色）+ 侧翼冰蓝/暖黄细缝状态光条
  - **下一步**：待最终 PCB 尺寸与双天线基线定版后，按此规范在 `design/` 下直接产出 FreeCAD 1:1 外壳 `.FCStd` / `.STEP` / 3D 打印 `.STL`。

---

## 完整设计演进索引（按时间顺序独立存档）

| 序号 | 文档 | 内容说明 |
|---|---|---|
| 01 | [01_appearance_design_concepts.md](./01_appearance_design_concepts.md) | 初始三形态对比（方案 A 分体主机盒 / 方案 B 一体罗经杆 / 方案 C 家族化三件套） |
| 02 | [02_scheme_b_v2_drop_on_sleeve.md](./02_scheme_b_v2_drop_on_sleeve.md) | 方案 B-v2：360° 全圆飞碟主机 + 顶部环形套入式 + 原理图 8 针线束核算 |
| 03 | [03_scheme_b_v3_axial_sleeve.md](./03_scheme_b_v3_axial_sleeve.md) | 方案 B-v3：前后轴向锥面深套式 + 顶置按压锁扣 |
| 04 | [04_scheme_b_v4_deep_wrap_screw_lock.md](./04_scheme_b_v4_deep_wrap_screw_lock.md) | 方案 B-v4：用户手绘“装饰即结构”流线深套 + 侧/顶无磁螺丝紧固 |
| 05 | [05_scheme_b_final_variants_compare.md](./05_scheme_b_final_variants_compare.md) | 三大终极架构对比（B-v4 深套 / 方案 X 底部 M8+腹槽藏线 / 方案 Y 居中流线中空底梁） |
| 06 | [06_scheme_y1_y2_y3_styles.md](./06_scheme_y1_y2_y3_styles.md) | 路线 3（方案 Y）非圆形外观第一批：Y1 破浪艇首 / Y2 建筑倒角 / Y3 隐形水翼 |
| 07 | [07_scheme_y_shared_mold_uv_proof.md](./07_scheme_y_shared_mold_uv_proof.md) | 路线 3 前后 100% 共模降本与海上抗 UV 防褪色工艺专项分析 |
| 08 | [08_scheme_y4_y5_y6_styles.md](./08_scheme_y4_y5_y6_styles.md) | 路线 3 共模外观第二批：Y4 仿生蝠鲼 / Y5 星舰飞梭 / Y6 意式游艇悬浮穹翼 |
| 09 | [09_scheme_y1_to_y6_complete_gallery.md](./09_scheme_y1_to_y6_complete_gallery.md) | **Y1 ~ Y6 六大非圆形外观一页完整合集** |
| 10 | [10_comfyui_y5_y6_test.md](./10_comfyui_y5_y6_test.md) | 本地 ComfyUI MCP 首测（Qwen Image 2.1 vs Z-Image-Turbo） |
| 11 | [11_qwen21_int8_five_styles.md](./11_qwen21_int8_five_styles.md) | 本地 Qwen Image 2.1 (`int8`) 五大风格画廊（S1 ~ S5） |
| 12 | [12_qwen21_bf16_showcase.md](./12_qwen21_bf16_showcase.md) | 本地 Qwen Image 2.1 (`bf16`) 全精度质感对照（Style Y5-A + S1 ~ S5） |
| 13 | [13_ph3_t2i_six_styles.md](./13_ph3_t2i_six_styles.md) | 本地 `image_p_h3_t2i`（P-H3）同提示词 6 套实测画廊 |
| 14 | [14_y3_final_v1_spec.md](./14_y3_final_v1_spec.md) | Y3-Final v1 一致性初稿 |
| 15 | [15_Y3_FINAL_v2_SPEC.md](./15_Y3_FINAL_v2_SPEC.md) | **Y3-Final v2 最终定稿（原版超薄双尖菱形水翼 · 100% 一致版）** |
| 16 | [16_y3_three_engines_compare.md](./16_y3_three_engines_compare.md) | Y3 三引擎（内置生图 / Qwen Image 2.1 int8 / P-H3）同题对比 |
| 17 | [17_Y3_TOP_AND_BOTTOM_VIEWS.md](./17_Y3_TOP_AND_BOTTOM_VIEWS.md) | **Y3-Final v2 正俯视图 + 正仰视底面工程图（含底部双 M8 与底梁藏线盖板）** |
