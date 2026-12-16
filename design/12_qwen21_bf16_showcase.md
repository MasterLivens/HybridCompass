# Qwen Image 2.1 全精度（`bf16`）旗舰质感存档：Style Y5-A + S1~S5

全部以下图像均已切换至 **`qwen_image_2.1_bf16.safetensors`（全精度 bf16）** 生成，独立存档未覆盖任何历史版本。

> [!NOTE]
> **历史对照索引**：
> - `int8` 版 S1~S5 画廊：[qwen21_five_styles_gallery.md](./11_qwen21_int8_five_styles.md)
> - `int8` 版 Style Y5-A 首测：[comfyui_y5_y6_test_showcase.md](./10_comfyui_y5_y6_test.md)

---

## 1. Style Y5-A 星舰飞梭（全精度 `bf16` · 双形态）

### ① 合体完整态：100% 同模前后串联 + 居中中空直梁（`bf16`）

![Style Y5-A 合体双舱串联版（Qwen Image 2.1 bf16 全精度）](./images/LPC_StyleY5A_bf16.png)

### ② 独立单机态：星舰飞梭核心主机（`bf16` 增补单机视角）

![Style Y5-A 独立核心主机单机态（Qwen Image 2.1 bf16 全精度）](./images/LPC_StyleY5A_Standalone_bf16.png)

- **全精度 `bf16` 观感提升**：白色哑光 ASA 棱面的微弱明暗过渡、拉丝钛银腰线的金属高光边缘、深海灰底座的磨砂颗粒感以及冰蓝导光缝的柔光晕染都明显更细腻扎实；单机独立态极具超级游艇与星舰雕塑美感，且前后两舱 100% 共模。

---

## 2. S1 ~ S5 全精度 `bf16` 完整存档（同种子对照）

````carousel
![S1 意式悬浮穹翼（bf16）](./images/LPC_S1_FloatingCanopy_bf16.png)
<!-- slide -->
![S2 北欧极简雕塑（bf16）](./images/LPC_S2_NordicMinimal_bf16.png)
<!-- slide -->
![S3 美洲杯竞技碳纤（bf16）](./images/LPC_S3_RacingCarbonFoil_bf16.png)
<!-- slide -->
![S4 机能硬核航海（bf16）](./images/LPC_S4_TacticalExoFrame_bf16.png)
<!-- slide -->
![S5 仿生海洋背鳍（bf16）](./images/LPC_S5_BiomimeticHydroFin_bf16.png)
````

---

## 下一步您想怎么推进？

如果 **Style Y5-A（星舰飞梭 · 100% 前后同模 + 居中中空直梁 + 抗 UV 国际橙尖端嵌件）** 已经让您心动：
1. 可以告诉我是否需要再微调细节（例如：把合体图里两颗舱改为**同向朝前**、或者再出几张**仰视底部双 M8 防水口细节图 / 俯视图**）；
2. 或者直接拍板，告诉我期望的**双天线中心基线**（`300 mm` 或 `350 ~ 400 mm`），我立刻进入 **FreeCAD 1:1 实体建模**，把现有 `100×86 mm` 主板、双 GNSS 天线、底部 IP68 M8 螺纹口和居中中空藏线底梁全部精准建出来并输出可 3D 打印的 `.STL / .STEP`！
