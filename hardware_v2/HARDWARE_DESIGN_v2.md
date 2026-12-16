# LowPriceCompass PCB v2.0 硬件设计说明（单拼板 2-Up 邮票孔双舱版）

> **适配外壳**：`Y3 Enclosure v2.0`（`MC-005` / `MC-006` / `MCR-006` 同模双舱结构，Core Pod + Bow Pod 共用同一套 `Y3_02` 下壳模具）  
> **工程目录**：[hardware_v2/](file:///d:/Work/LowPriceCompass/hardware_v2)（原 [hardware/](file:///d:/Work/LowPriceCompass/hardware) `v1.1` 台架评估单板保持不动）  
> **检查验收**：原理图 ERC **`0 Error / 0 Warning`**；PCB DRC **`0 Error / 0 Warning / 0 未连接`**；BOM/CPL 位号 100% 逐项对齐。

---

## 1. 拼板结构与机械对齐（`MCR-006` 100% 达标）

为实现 **“只开一版 PCB、只开一张钢网、台架测试方便、量产掰开即装同模双舱”**，本版采用 **单拼板 2-Up 邮票孔连板** 设计：

| 参数 | Core Pod 主板（上方） | Bow Pod 副板（下方） |
|---|---|---|
| **单板外形** | 精确复刻 [Y3_PCB_v2_Outline_Coords.json](file:///d:/Work/LowPriceCompass/mechanical/y3_enclosure/pcb_v2_dxf_handoff/Y3_PCB_v2_Outline_Coords.json) 54 点风筝轮廓（**`144.0 × 64.0 mm`**） | **完全一致的 `144.0 × 64.0 mm` 54 点风筝轮廓**（直接落入同模 `Y3_02` 船首副舱） |
| **拼板总包络** | **`144.0 × 131.0 mm`**（两板中心距 `67.0 mm`，中间 `3.0 mm` 铣槽） | — |
| **邮票孔连接桥** | 2 处 `4.8 mm` 宽连桥（位于机械 `X = -36.0 mm` 与 `+16.0 mm`），共 20 颗 `Ø0.5 mm` NPTH 邮票孔，手掰即断 | — |
| **板厚 / 层数** | `1.6 mm` FR-4 双面板，1 oz 铜厚，无铅喷锡 / 沉金均可 | 同左 |
| **M3 安装孔位** | `H1~H4` 精确位于机械 `(+34, ±18)`、`(-30, ±20)` mm，`Ø3.2 mm` NPTH，`R ≥ 3.85 mm` 铜皮/器件净空 | `H5~H8` 同坐标 `(+34, ±18)`、`(-30, ±20)` mm（与 `Y3_02` 螺柱 100% 通用） |
| **船首基准轴** | **`+X` 向右指向船首**（丝印 `-> CORE v2.0`） | **`+X` 向右指向船首**（丝印 `BOW (+X) ->`） |
| **电气隔离** | 独立网络域（`/GND`、`/ISO_GND`），无任何铜线跨越邮票孔槽 | 独立网络域（`/BOW_*`、`/BOW_GND`），掰开后 0 断线 |

### 分区限高合规核验（`MCR-006`）

- **船首天线净空鼻尖（`X_mech > +50 mm`）**：`U1 (ESP32-S3-WROOM-1)` 陶瓷/PCB 天线探出至无铜鼻尖区，四周与底层无覆铜、无走线。
- **中部 `Ø62.4 mm` 陶瓷天线托盘下方（限高 `H ≤ 3.5 mm`）**：仅放置低矮器件 `U2 (LC29H, 2.4 mm)`、`U3 (LC29H, 2.4 mm)`、`J7/J8 (U.FL, 1.25 mm)`、`U4/U5` 传感器及 `0603` 阻容。
- **船尾高腔区（`X_mech ∈ [-62, -25] mm`，限高 `H ≤ 10.2 mm`）**：集中放置高器件 `PS1 (B0505S-1WR3)`、`C1 (47µF/63V, 10.2 mm)`、`C4 (100µF/16V)`、`L1 (47µH)`、`U6 (XL7015E1)` 及 `J1/J3/J4 (JST-GH 8P, 2.9 mm)`。
- **两侧翼导光柱位（`±Y` 边缘）**：`D7 (RTK 蓝灯)` 与 `D8 (HDG 黄灯)` 对齐侧翼视窗方向。

---

## 2. 对外 8 芯防水连接器线序定义（`M8 #1` 与 `M8 #2`）

两块板内均采用 **`JST-GH 1.25mm 8P` 卧式贴片座（`SM08B-GHS-TB`，LCSC `C157993`，额定 `1.0A / 50V`）** 转接至壳体尾部 `M8` 8 芯防水穿舱座：

### 2.1 `M8 #1` 主干总线口（Core Pod `J1 TRUNK`）

| Pin | 网络名 | 功能说明 |
|---|---|---|
| `1` | `VIN_RAW` | 船电直流输入 **`DC 9~33V`**（经 `F1 60V PPTC + D1 SMBJ33CA + D2 SS210` 进入 `XL7015E1`） |
| `2` | `GND` | 船电电源负端（系统原边地） |
| `3` | `N2K_CANH` | 隔离 NMEA 2000 `CAN_H`（经 `U11 TJA1051T/3 + D9 SM712`） |
| `4` | `N2K_CANL` | 隔离 NMEA 2000 `CAN_L` |
| `5` | `ISO_GND` | NMEA 2000 / NMEA 0183 隔离地（`3kV` 隔离副边地） |
| `6` | `N2K_SHIELD` | 总线屏蔽层（经 `C32 4.7nF / 2kV` 高压安规电容泄放至 `ISO_GND`） |
| `7` | `RS422_TXP` | 隔离 NMEA 0183 `TX+ (A)`（经 `U12 SP490EEN + D10 SM712`） |
| `8` | `RS422_TXN` | 隔离 NMEA 0183 `TX- (B)`（注：`U12` RX 引脚已由 `R22/R23 10kΩ` 偏置防浮空） |
| `MP` | `GND` | 金属固定脚接地 |

### 2.2 `M8 #2` 主副舱互联口（Core `J3` ↔ Bow `J4`，1:1 直连线）

| Pin | Core 端网络 (`J3`) | Bow 端网络 (`J4`) | 功能与设计说明 |
|---|---|---|---|
| `1` | `BOW_5V` (`+5V` 经限流) | `BOW_5V` | **`5V` 馈电至 Bow Pod 本地 `U13 (AP2112K-3.3)` LDO**，消除 1~2m 线缆压降 |
| `2` | `GND` | `BOW_GND` | 电源与信号回流地 |
| `3` | `GNSS2_MOD_RXD` | `BOW_RXD1` | 从模组 `U3 Pin 21 (RXD1)`（默认接 `U2.18 TXD2` 移动基线） |
| `4` | `GNSS2_MOD_TXD` | `BOW_TXD1` | 从模组 `U3 Pin 20 (TXD1)`（默认接 `U2.19 RXD2` 移动基线） |
| `5` | `GNSS2_PPS` | `BOW_PPS` | 从模组 `1PPS` 秒脉冲 → ESP32-S3 `GPIO14` |
| `6` | `LC_SLV_RST` | `BOW_RST` | 主模组 `U2 Pin 17 (RESET_CTL)` → 从模组 `U3 Pin 8 (RESET_N)` |
| `7` | `GND` | `BOW_GND` | 伴随信号回流地（降低长线串扰） |
| `8` | **`EXT_DET`** | **`BOW_GND`（副板内直接接地）** | **单/双舱硬件在位检测**：Core 端经 `R34 (10kΩ)` 上拉至 `+3V3` 并接入 **`ESP32-S3 GPIO18 (Pin 11)`**。插接 Bow 舱 → **低电平 (`0`) = 双舱双天线模式**；悬空未插 → **高电平 (`1`) = 单舱磁惯导+单GNSS模式** |

---

## 3. `LC29H(EA)` 默认贴装与 `TAU1201` 零电阻兼容跳线表

本版 **默认 SMT 贴装为 `LC29H(EA)` 移动基线（Moving-Base）测向模式**，同时 100% 保留 `TAU1201` 双串口独立解算的兼容焊盘，拆焊 `0Ω` 电阻即可无损切换：

| 跳线位号 | 功能通道 | **`LC29H(EA)` 移动基线（v2.0 SMT 默认）** | `TAU1201` 双串口独立模式（兼容备选） |
|---|---|---|---|
| `R12` | `U2 Pin 3 (1PPS)` → `GNSS1_PPS (GPIO11)` | **贴 `0Ω`** | `DNP` |
| `R14` | `U3 Pin 3 (1PPS)` → `BOW_PPS (GPIO14)` | **贴 `0Ω`** | `DNP` |
| `R16` | `U2 Pin 18 (TXD2)` → `GNSS2_MOD_RXD (U3.21)` | **贴 `0Ω`** | `DNP` |
| `R17` | `U2 Pin 19 (RXD2)` ← `GNSS2_MOD_TXD (U3.20)` | **贴 `0Ω`** | `DNP` |
| `R27` | `U2 Pin 17 (RESET_CTL)` → `LC_SLV_RST (U3.8)` | **贴 `0Ω`** | `DNP` |
| `R13` | `U2 Pin 7 (1PPS)` → `GNSS1_PPS (GPIO11)` | `DNP` | **贴 `0Ω`** |
| `R15` | `U3 Pin 7 (1PPS)` → `BOW_PPS (GPIO14)` | `DNP` | **贴 `0Ω`** |
| `R28` | `ESP32 GPIO12` → `GNSS2_MOD_RXD` | `DNP` | **贴 `0Ω`** |
| `R29` | `ESP32 GPIO13` ← `GNSS2_MOD_TXD` | `DNP` | **贴 `0Ω`** |

---

## 4. 生产交付清单（嘉立创直接下单包）

- **PCB 制板 Gerber**：[LowPriceCompass_v2_Gerbers_JLCPCB.zip](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_Gerbers_JLCPCB.zip)（下单选 **2 层板、1.6 mm 板厚、外形尺寸 `144 × 131 mm`、单个单片下单即可**，内含 Core + Bow 两块板）
- **经济型 SMT 贴片（99 颗贴片件，推荐）**：
  - BOM：[LowPriceCompass_v2_JLC_Economical_BOM.csv](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_Economical_BOM.csv)
  - CPL：[LowPriceCompass_v2_JLC_Economical_CPL.csv](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_Economical_CPL.csv)
  - *手焊件（共 3 颗插件 + 2 颗 GNSS 模组）*：`PS1 (B0505S-1WR3)`、`JP1 (2P 120Ω 跳针)`、`J6 (4P UART0 排针)` 及自购 `U2/U3 (LC29H(EA))`。
- **标准全贴 SMT（102 颗）**：
  - BOM：[LowPriceCompass_v2_JLC_SMT_BOM.csv](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_SMT_BOM.csv)
  - CPL：[LowPriceCompass_v2_JLC_SMT_CPL.csv](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_SMT_CPL.csv)
- **图纸与 3D 预览**：
  - 原理图 PDF：[LowPriceCompass_v2_Schematic.pdf](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_Schematic.pdf)
  - PCB 版图 PDF：[LowPriceCompass_v2_PCB_Layout.pdf](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_PCB_Layout.pdf)
  - 3D 渲染图：[Top](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_3D_Top.png) ｜ [Iso](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_3D_Iso.png) ｜ [Bottom](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_3D_Bottom.png)
  - ERC / DRC 机器报告：[erc_report.json](file:///d:/Work/LowPriceCompass/hardware_v2/erc_report.json) ｜ [drc_report.json](file:///d:/Work/LowPriceCompass/hardware_v2/drc_report.json)
