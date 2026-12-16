# LowPriceCompass 硬件变更通报（跨会话协同契约）

> **文件用途**：本文件由 **PCB/硬件会话** 唯一维护，用于向 **软件/固件（Software）**、**机械结构/夹具/外壳（Mechanical）**、**工业与交互设计（Design）** 及 **采购/测试（QA & BOM）** 等并行会话实时通报所有硬件基线状态与工程变更（ECN）。  
> **协同约定**：
> 1. **硬件会话**：每次在原理图、PCB、引脚分配、跳线配置、板框孔位、接插件坐标、元器件选型或丝印指示发生修改后，**必须在同一次提交中更新本文件**：新增一条 `HC-XXX` 变更记录，并同步刷新第 2 节「当前有效硬件契约快照」。
> 2. **下游会话（软件 / 结构 / 设计等）**：启动任务或排查联调问题前请先读取本文件第 1 节「待同步变更看板」与第 2 节对应专业的接口表；完成适配后可将对应状态标记更新为 `🟢 已适配`（或由用户反馈给硬件会话闭环）。

---

## 1. 跨会话待同步变更看板（Quick Sync Board）

- **当前生效硬件版本**：
  - **量产分体双舱版（最新推荐）**：**`PCB v2.0`**（2026-12-12，适配 `Y3 Enclosure v2.0` 同模双舱的 **`144×64 mm × 2` 单拼板邮票孔双板**，独立存放于 [hardware_v2/](file:///d:/Work/LowPriceCompass/hardware_v2)）
  - **台架单板评估版（保留兼容）**：**`PCB v1.1`**（2026-12-03，`100×86 mm` 矩形单板，完整保留于 [hardware/](file:///d:/Work/LowPriceCompass/hardware)）
- **权威硬件源文件（`PCB v2.0`）**：
  - 原理图：[LowPriceCompass_v2.kicad_sch](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2.kicad_sch) ｜ [PDF](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_Schematic.pdf)
  - 本地符号库：[LowPriceCompass_v2_Lib.kicad_sym](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_Lib.kicad_sym)
  - PCB 版图：[LowPriceCompass_v2.kicad_pcb](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2.kicad_pcb) ｜ [PDF](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_PCB_Layout.pdf) ｜ [3D Top](file:///d:/Work/LowPriceCompass/hardware_v2/LowPriceCompass_v2_3D_Top.png)
  - 生产打样与贴片包：[LowPriceCompass_v2_Gerbers_JLCPCB.zip](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_Gerbers_JLCPCB.zip) ｜ [经济型 SMT BOM](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_Economical_BOM.csv) ｜ [经济型 CPL](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_Economical_CPL.csv) ｜ [标准全贴 BOM](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_SMT_BOM.csv) ｜ [标准全贴 CPL](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_SMT_CPL.csv)
  - 硬件设计详述：[HARDWARE_DESIGN_v2.md](file:///d:/Work/LowPriceCompass/hardware_v2/HARDWARE_DESIGN_v2.md)
- **当前检查状态（`v2.0`）**：ERC **`0 Error / 0 Warning`**；DRC **`0 Error / 0 Warning / 0 未连接`**。

| 变更单号 | 日期 | 目标版本 | 变更摘要 | 软件/固件 | 结构/外壳 | 设计/面板 | 采购/制造 |
|---|---|---|---|---|---|---|---|
| [`HC-003`](#hc-003-2026-12-12--发布-pcb-v20-单拼板-2-up-邮票孔双舱版14464-mm--2适配-y3-enclosure-v20) | 2026-12-12 | **`v2.0`** | 独立目录 [hardware_v2/](file:///d:/Work/LowPriceCompass/hardware_v2) 发布 **`144×64 mm` Core + `144×64 mm` Bow 单拼板邮票孔双板**（一版下单掰开即装同模 `Y3_02` 双舱）；接入 **`M8 #1/M8 #2` (`JST-GH 8P`)**；新增 **`GPIO18 (EXT_DET)`** 单/双舱检测；默认 SMT 贴装改为 **`LC29H(EA)` 移动基线模式**（保留 `TAU1201` 兼容跳线） | 🟡 **新增 `GPIO18` (`EXT_DET` 低=双舱/高=单舱)，默认贴装切为 `LC29H(EA)`** | 🟢 **100% 对齐 `MCR-006` 54 点风筝轮廓与 4×M3 孔位；Bow 副板升级为完整 `144×64 mm` 同模直装** | 🟡 侧翼 LED 对齐 `Y3_02` 导光柱，`+X` 朝船首 | 🔴 **量产/新外壳打样请用 `hardware_v2/fab/` 单拼板 Gerber+BOM+CPL** |
| [`HC-002`](#hc-002-2026-12-03--升级-pcb-v11修复船电浪涌耐压失配vin_adc-错接-gpio38lc29hea-移动基线连线50-ω-gcpw-与射频开路支节及-buck_sw-热回路) | 2026-12-03 | **`v1.1`** | 升级 `80V XL7015E1 + SMBJ33CA + 63V/100V` 电源链与 `1.25mm` `BUCK_SW` 热回路；`VIN_ADC` 改至 **`GPIO8 (ADC1_CH7)`**（`100k/4.7k` 分压）；修正 `LC29H(EA)` `Pin18/19/17` 跳线并默认贴好 `TAU1201` 跳线；重做 `50Ω` GCPW 与 `R30~R33` 零支节选通 | 🔴 **`VIN_ADC` 必改 `GPIO8` 且分压倍率改为 `× 22.2766`** | 🟢 **已对齐 `MCR-001~004`**（孔位/外框/接插件不变，`J7/J8` 左移约 `4mm` 留足 `≥3.7mm` 插拔净空，`C1` 高 `10.2mm≤11mm`） | 🟡 丝印更新为 `v1.1` 与 `DC 9-33V` | 🔴 **下单必用 `v1.1` 全套新版 Gerber/BOM/CPL** |
| [`HC-001`](#hc-001-2026-11-27--修复-u11-tja1051t3-vio-悬空断路隐患清除-drc-警告并统一校准全套-bom) | 2026-11-27 | `v1.0.1` | 将 `U11 Pin 5` 接入 `/ISO_5V` 兼容 `TJA1051T/3`，清除悬空过孔，统一修正本地 3 份 BOM（禁选 `ISO7721FDR`，修正 `D2~D5`/`SW1~2` 封装编号） | ⚪ 无影响 | ⚪ 无影响 | ⚪ 仅丝印升为 `v1.0.1` | 🟢 已并入 `HC-002` (`v1.1`) |
| [`HC-000`](#hc-000-2026-11-27--确立自研混合罗经单板-pcb-v10-基线替代早期洞洞板原型方案) | 2026-11-27 | `v1.0` | 确立自研双频双天线 GNSS + 9 轴磁惯导单板基线（替代 `README.md` 早期 ESP32 洞洞板方案） | 🟡 待核对对齐 | 🟢 测试治具与外壳已对齐 | 🟡 待核对开孔与灯位 | 🟢 已被 `HC-002` 覆盖升级 |

> 状态图例：`🔴 破坏性变更（阻塞联调，需立即修改）` ｜ `🟡 兼容变更/新基线（待下游确认适配）` ｜ `🟢 已同步适配` ｜ `⚪ 无影响`

---

## 2. 当前有效硬件契约快照（Active Hardware Baseline: `v1.1`）

> 下游会话无需翻阅 KiCad 原始工程，直接以本节参数作为当前最新硬件接口标准；若与根目录早期 [README.md](file:///d:/Work/LowPriceCompass/README.md) 冲突，**一律以本文件为准**。

### 2.1 面向【软件 / 固件会话】的硬件接口契约

1. **主控模组**：`U1` 为 **`ESP32-S3-WROOM-1-N16R8`**（双核 LX7 240 MHz，**16 MB Quad Flash + 8 MB Octal PSRAM**）。
   - **严禁占用引脚**：`GPIO35 / GPIO36 / GPIO37` 已被模组内部 8 MB Octal PSRAM 独占，固件严禁初始化或上下拉；`Pin 31 (GPIO38)` 已悬空（`NC`）。
   - **USB 烧录与调试**：`J2`（USB-C）直连 ESP32-S3 原生 USB（`GPIO19 = D-`, `GPIO20 = D+`），请启用 `USB CDC On Boot` 与原生 USB JTAG；`J6` 另引出 `UART0` 排针供底层 Bootloader 日志抓取。
2. **完整 GPIO 与外设分配表（`v1.1` 最新基线）**：

| 子系统 | 信号网络 | ESP32-S3 GPIO | 方向 / 有效电平 | 对接器件与固件开发注意事项 |
|---|---|---|---|---|
| **I2C 传感器总线** | `I2C_SDA` | `GPIO4` | I2C 双向 | 板载 `4.7kΩ (R18)` 上拉至 `+3V3_SENS`，建议速率 `400 kHz` |
| | `I2C_SCL` | `GPIO5` | I2C 时钟 | 板载 `4.7kΩ (R19)` 上拉至 `+3V3_SENS` |
| **6 轴 IMU (`U4`)** | — | I2C `0x6A` | — | `LSM6DS3TR-C`（`SA0` 接地 → `0x6A`） |
| | `IMU_INT1` | `GPIO7` | 输入（中断） | 接 `U4.4` 及研发排母 `J9.5` |
| **3 轴磁力计 (`U5`)** | — | I2C `0x30` | — | `MMC5983MA`；`Pin 10` 已配 `10µF (C25)`，**固件必须支持周期性/手动 `SET/RESET` 脉冲消磁与零偏扣除** |
| | `MAG_INT` | `GPIO6` | 输入（高有效） | 接 `U5.15` 数据就绪中断 |
| **研发兼容口 (`J9`)** | `SENS_RST` | `GPIO15` | 输出（低有效） | 仅接 `J9.6`（`10kΩ` 上拉），首板手焊外插 `BNO085` 模块（I2C `0x4A`）时作硬件复位 |
| **GNSS1 主天线/船尾 (`U2`)** | `GNSS1_RX` | `GPIO9` | MCU TX → 模组 RX | 接 `U2.21 (RXD1)` |
| | `GNSS1_TX` | `GPIO10` | MCU RX ← 模组 TX | 接 `U2.20 (TXD1)` |
| | `GNSS1_PPS` | `GPIO11` | 输入（上升沿） | 秒脉冲硬件捕获（默认贴 `R13` 接 `TAU1201 Pin7`；`R12` 接 `LC29H Pin3` 默认 `DNP`） |
| **GNSS2 从天线/船首 (`U3`)** | `GNSS2_RX` | `GPIO12` | MCU TX → 模组 RX | 经 **`R28 (0Ω 默认贴)`** 接 `U3.21 (RXD1)`（若改用 `LC29H` 模式须拆 `R28` 并固件禁用 `GPIO12` 推挽输出） |
| | `GNSS2_TX` | `GPIO13` | MCU RX ← 模组 TX | 经 **`R29 (0Ω 默认贴)`** 接 `U3.20 (TXD1)` |
| | `GNSS2_PPS` | `GPIO14` | 输入（上升沿） | 秒脉冲硬件捕获（默认贴 `R15` 接 `TAU1201 Pin7`；`R14` 接 `LC29H Pin3` 默认 `DNP`） |
| **船电电压遥测（`HC-002` 更新！）** | `VIN_ADC` | **`GPIO8` (`ADC1_CH7`)** | **模拟输入 (`U1 Pin 12`)** | **`R1=100kΩ / R2=4.7kΩ` 分压（理论换算倍率 `× 22.2766`，即 `(100 + 4.7) / 4.7`）**，配 `100nF (C3)` 滤波；`9~33V` 船电对应 `0.404~1.481V`（建议使用 `ADC_ATTEN_DB_6` 或 `ADC_ATTEN_DB_12` + `esp_adc_cal` 校准，`53.3V` 浪涌钳位下引脚峰值仅 `2.39V < 3.3V` 安全） |
| **隔离 NMEA2000 (`J5`)** | `CAN_TX` | `GPIO42` | TWAI TX | 经 `ISO7721DR (U9, C366164)` → `TJA1051T/3 (U11, C5342108)`，波特率 `250 kbps`（`U11.5` 已接 `ISO_5V`） |
| | `CAN_RX` | `GPIO41` | TWAI RX | 经 `ISO7721DR (U9)` ← `TJA1051T/3 (U11)`（严禁贴装默认低电平的 `ISO7721FDR`） |
| **隔离 NMEA0183 (`J10`)** | `NMEA0183_TX` | `GPIO40` | UART TX | 经 `ISO7721DR (U10, C366164)` → `SP490EEN / MAX490 (U12, C19128)` 全双工 RS-422 发送（默认 `4800 / 38400 8N1` 可配） |
| | `NMEA0183_RX` | `GPIO39` | UART RX | 经 `ISO7721DR (U10)` ← `SP490EEN / MAX490 (U12)` 全双工 RS-422 接收 |
| **状态灯与按键** | `LED_RTK_IO` | `GPIO1` | 输出（**高电平亮**） | 串 `1kΩ (R6)` 驱蓝灯 `D7`（双天线 RTK 固定解指示） |
| | `LED_HDG_IO` | `GPIO2` | 输出（**高电平亮**） | 串 `1kΩ (R7)` 驱黄灯 `D8`（有效航向输出指示） |
| | `MCU_BOOT` | `GPIO0` | 输入（**按下为低**） | `SW2` 按键，外部 `10kΩ (R5)` 上拉；运行态可复用为长按触发磁校准/消磁键 |

3. **双 GNSS 硬件贴装跳线模式（软件需支持自动识别或编译/Web 配置切换）**：
   - **模式 A（华大北斗 `TAU1201` × 2，当前 `v1.1` SMT 默认贴装位）**：贴装 **`R13, R15, R28, R29`**，**不贴** `R12, R14, R16, R17, R27`。MCU 通过 `UART1 (GPIO9/10)` 与 `UART2 (GPIO12/13)` 独立读写两颗模组原始观测量并结合 `GPIO11/14` 双 PPS 解算基线航向。（*注：首板到货需先实测确认采购批次 `TAU1201` 固件支持原始载波相位报文输出。*）
   - **模式 B（移远 `LC29H(EA)` × 2，板载级联 RTCM 移动基线方案）**：**拆下 `R13, R15, R28, R29`**，改焊 **`R12, R14, R16, R17, R27`**。此时主模组 `U2 Pin 18/19 (UART2)` 经 `R16/R17` 直连从模组 `U3 Pin 21/20 (UART1)` 交互 RTCM 移动基线差分数据，`U2 Pin 17 (RESET_CTL)` 经 `R27` 控制从模组 `U3 Pin 8 (RESET_N)`，主模组通过 `U2 UART1 (GPIO9/10)` 直接输出原生 `$PQTMTAR` 真北航向语句。
4. **传感器与船体坐标系映射基准**：
   - **船体正前方 `BOW (+X_ship)`** 对应 **PCB 顶边方向**（即 KiCad 画布 `-Y` 方向，丝印箭头 `BOW (+X) ↑` 指向 `Y_kicad = 36.0 mm` 上板边）。
   - `U5 (MMC5983MA)` 与 `U4 (LSM6DS3TR-C)` 均放置在正面（`Top` 层），旋转角均为 `Rot = 0°`，严格共线于 `X_kicad = 55.0 mm` 基准轴。

---

### 2.2 面向【机械结构 / 夹具 / 外壳会话】的尺寸与布局契约（已全面核验对齐 `MCR-001 ~ MCR-005`）

> **坐标转换说明**：KiCad 原始画布中板框范围为 `X ∈ [45.0, 145.0] mm`、`Y ∈ [36.0, 122.0] mm`（`Y` 向下增大）。下表同时给出以 **PCB 左下角包络交点 `(X_kicad=45.0, Y_kicad=122.0)` 为原点 `(0, 0)`** 的标准笛卡尔坐标 **`(X_rel 向右, Y_rel 向上=船首向)`**，换算公式：`X_rel = X_kicad - 45.0`，`Y_rel = 122.0 - Y_kicad`。

1. **板框外形与净空槽（`v1.1` 100% 未变）**：
   - **总包络尺寸**：宽 **`100.0 mm`** × 高 **`86.0 mm`**，标准板厚 **`1.6 mm`**（FR-4 双面板），四角倒圆 **`R = 2.5 mm`**。
   - **顶边 Wi-Fi/BLE 天线内凹槽**：位于 `X_rel = 35.6 ~ 54.4 mm`（宽 `18.8 mm`），自顶边 `Y_rel = 86.0 mm` 向下内凹至 `Y_rel = 79.9 mm`（深 `6.1 mm`，内角过渡 `R = 1.0 mm`），**外壳此处严禁贴近金属件或导电喷涂**。
2. **安装孔位表与 `MCR-001` 螺柱净空核验（4 孔坐标 100% 未变）**：

| 孔位号 | 孔径规格 | KiCad `(X, Y)` (mm) | 左下原点 `(X_rel, Y_rel)` (mm) | `v1.1` 实测最近焊盘 / 过孔距离（要求 `> 4.0 mm`） | 结构设计强制约束 |
|---|---|---|---|---|---|
| **`H1`** | `Ø3.2 mm` NPTH (M3) | `(49.0, 40.0)` | **`(4.0, 82.0)`** | 最近焊盘 `18.24 mm` / 最近过孔 `8.65 mm` | 位于左上无磁区，**强制使用 PA66 尼龙或 H62 黄铜 M3 紧固件！** |
| **`H2`** | `Ø3.2 mm` NPTH (M3) | `(49.0, 118.0)` | **`(4.0, 4.0)`** | 最近焊盘 `11.98 mm` / 最近过孔 `15.89 mm` | 位于左下无磁区，**强制使用尼龙或黄铜 M3 紧固件！** |
| **`H3`** | `Ø3.2 mm` NPTH (M3) | `(141.0, 40.0)` | **`(96.0, 82.0)`** | 最近焊盘 `7.81 mm` (`F1.1`) / 最近过孔 `16.11 mm` | 右上电源区安装孔，建议全机统一使用尼龙/黄铜 M3 |
| **`H4`** | `Ø3.2 mm` NPTH (M3) | `(99.0, 118.0)` | **`(54.0, 4.0)`** | 最近焊盘 `6.46 mm` (`J8.2`) / 最近过孔 `8.46 mm` | 位于中下；右下角 `X_rel ∈ [73, 100], Y_rel ∈ [0, 47]` 为 3kV 隔离区，禁打穿壳导电柱 |

3. **板边对外接口与板内 `U.FL` 定位表（板边接插件 `J1~J5, J10` 100% 未动）**：

| 位号 | 接口功能 | 封装规格 | 朝向板边 | KiCad `(X, Y)` | 左下原点 `(X_rel, Y_rel)` | 外壳开孔 / 线缆出线设计提示 |
|---|---|---|---|---|---|---|
| **`J2`** | 原生 USB-C 调试/供电 | 16P 贴片卧式 Type-C | **下板边 (`-Y_rel`)** | `(68.5, 118.2)` | **`(23.5, 3.8)`** | 位置不变；调试口配防水塞或开盖使用 |
| **`J3`** | `ANT1` 主天线（船尾基准） | 板边卡板式 SMA 母座 | **下板边 (`-Y_rel`)** | `(88.4, 119.8)` | **`(43.4, 2.2)`** | 位置不变；默认经 `R30 (0Ω)` 直通。备选板内 **`U.FL (J7)`** 位于 KiCad `(82.2, 112.0)` / **`(37.2, 10.0)`**（已留足 `≥ 3.93 mm` 扣合净空，符合 `MCR-002`） |
| **`J4`** | `ANT2` 从天线（船首定向） | 板边卡板式 SMA 母座 | **下板边 (`-Y_rel`)** | `(109.4, 119.8)` | **`(64.4, 2.2)`** | 位置不变（与 `J3` 中心距 `21.0 mm`）；默认经 `R32 (0Ω)` 直通。备选板内 **`U.FL (J8)`** 位于 KiCad `(103.4, 111.8)` / **`(58.4, 10.2)`**（已留足 `≥ 3.71 mm` 扣合净空，符合 `MCR-002`） |
| **`J1`** | `9~33V` 船电输入 | `5.00 mm` 间距 2P 接线端子 | **右板边 (`+X_rel`)** | `(140.5, 48.0)` | **`(95.5, 74.0)`** | 位置不变（Pin1=+9~33V，Pin2=GND） |
| **`J5`** | 隔离 `NMEA2000` (CAN) | `3.50 mm` 间距 5P 水平端子 | **右板边 (`+X_rel`)** | `(141.0, 82.0)` | **`(96.0, 40.0)`** | 位置不变 |
| **`J10`** | 隔离 `NMEA0183` (RS-422) | `3.50 mm` 间距 5P 水平端子 | **右板边 (`+X_rel`)** | `(141.0, 102.5)` | **`(96.0, 19.5)`** | 位置不变 |

4. **垂直限高（`MCR-004`）与无磁区红线**：
   - **板面最高器件（Z 向净空）**：
     - 量产态（不焊 `J9`、`J6`、`JP1`）：最高器件为隔离电源模块 **`PS1`（`B0505S-1WR3` SIP-4 插件，约 `10.0 ~ 10.5 mm`）** 及 `v1.1` 升级的 `63V` 输入电解电容 **`C1`（`RVT1J470M0810` `Ø8×10.5 mm`，标称最大高度 `10.2 mm ≤ 11.0 mm` 外壳红线，完全满足 `MCR-004` `14.5 mm` 顶面净空）**。
     - 研发态（焊接 `J9` 2.54mm 排母外插 BNO085 模块）：仅限开盖台架调试（高度约 `18 ~ 22 mm`）。
   - **无磁红线区（`Zone A`，`X_rel = 0 ~ 19.5 mm` 全长）**：测试夹具与外壳船首基准轴对齐线仍为 **`X_rel = 10.0 mm`（`X_kicad = 55.0 mm`）**，100% 未改动。

---

### 2.3 面向【工业设计 / 面板 / 用户交互会话】的视觉与操作契约

1. **顶壳方向标识**：外壳顶面 **`BOW / 船首向 ↑` 正向基准箭头** 与 PCB `+Y_rel`（朝向 `Y_kicad = 36.0 mm` 顶边）严格平行对齐。
2. **导光柱 / 透明视窗对应 LED 坐标（`v1.1` 100% 未动）**：
   - **`D7`（蓝灯 `RTK_FIX`）**：左下相对坐标 **`(66.5, 70.5) mm`**
   - **`D8`（黄灯 `HDG_VALID`）**：左下相对坐标 **`(66.5, 60.5) mm`**
   - **`D6`（绿灯 `PWR_GRN`）**：左下相对坐标 **`(68.0, 48.5) mm`**
3. **面板按键位置（`v1.1` 100% 未动）**：
   - **`SW1`（`RESET` 硬件复位）**：左下相对坐标 **`(24.5, 65.5) mm`**
   - **`SW2`（`BOOT / 功能键`）**：左下相对坐标 **`(60.0, 54.5) mm`**
4. **外部丝印与接口防呆标签**：
   - 下侧双天线口清晰区分 **`ANT1 (MASTER / STERN 船尾基准)`**（左，`X_rel = 43.4 mm`）与 **`ANT2 (ROVER / BOW 船首定向)`**（右，`X_rel = 64.4 mm`）。
   - 右侧端子排由上至下依次标识：**`DC 9-33V`**（配合 `SMBJ33CA` 额定工作电压标注更新）、**`NMEA 2000 (ISOLATED)`**、**`NMEA 0183 RS-422 (ISOLATED)`**。

---

## 3. 硬件工程变更历史明细（Change Log）

### `HC-003` (2026-12-12) — 发布 `PCB v2.0` 单拼板 2-Up 邮票孔双舱版（`144×64 mm × 2`），适配 `Y3 Enclosure v2.0`

- **目标硬件版本**：`v2.0`（新建独立目录 [hardware_v2/](file:///d:/Work/LowPriceCompass/hardware_v2)，原 [hardware/](file:///d:/Work/LowPriceCompass/hardware) `v1.1` 台架评估单板保持完整不动）
- **变更级别**：`Major`（全新分体双舱形态；对 **机械结构 `Y3 v2.0`** 为 100% 契合闭环，对 **软件/固件** 新增 `GPIO18 EXT_DET` 检测并切换默认贴装为 `LC29H(EA)`）
- **影响范围**：`[软件/固件]` `[结构/外壳]` `[工业设计]` `[采购/BOM/SMT 下单]`
- **核心设计变更**：
  1. **单拼板 2-Up 邮票孔合板（`144 × 131 mm`）**：将 **`Core Pod` (`144×64 mm`)** 与 **`Bow Pod` (`144×64 mm`)** 拼在同一张 2 层板内，中间 `3.0 mm` 铣槽 + 2 处 `4.8 mm` 邮票孔连桥（20 颗 `Ø0.5 mm` NPTH）。打样仅需 **开一版 PCB、一张钢网**，台架联调方便，装壳时直接手掰成两块，**两块板均 100% 落入同一套 `Y3_02` 下壳模具的 4×M3 螺柱**（`(+34, ±18)` / `(-30, ±20)` mm）。
  2. **双 8 芯防水穿舱口（`JST-GH 1.25mm 8P`，LCSC `C157993`）**：
     - **`J1 (M8 #1 TRUNK)`**：`1=VIN_RAW (9~33V)`, `2=GND`, `3=N2K_CANH`, `4=N2K_CANL`, `5=ISO_GND`, `6=N2K_SHIELD (4.7nF/2kV C32)`, `7=RS422_TXP`, `8=RS422_TXN`。
     - **`J3 (Core) ↔ J4 (Bow) (M8 #2 EXT)`**：1:1 直连，`1=BOW_5V`（船首副板自带 `U13 AP2112K-3.3` 本地稳压消除长线压降）、`2/7=GND`、`3=RXD1`、`4=TXD1`、`5=PPS`、`6=SLV_RST`、`8=EXT_DET`（Bow 副板内直接接地）。
  3. **单/双舱自动硬件识别（`EXT_DET`）**：Core 端 `J3 Pin 8` 经 `R34 (10kΩ)` 上拉至 `+3V3` 并接入 **`ESP32-S3 GPIO18 (Pin 11)`**。接入 Bow 副舱为 **`LOW (0)`**（双天线 RTK 航向模式），未接副舱为 **`HIGH (1)`**（单舱单 GNSS + 磁惯导模式）。
  4. **默认 SMT 贴装切换为 `LC29H(EA)` 移动基线模式**：默认贴装 **`R12, R14, R16, R17, R27 = 0Ω`**，保留 **`R13, R15, R28, R29 = 0Ω_DNP`**，可随时通过拆焊 `0Ω` 电阻无损回切 `TAU1201` 双串口独立模式。
  5. **完全满足 `MCR-006` 高度分区与净空约束**：`U1` 天线探入 `+X` 无铜鼻尖；中部 `Ø62.4 mm` 陶瓷天线托盘下方全为 `H ≤ 3.5 mm` 低矮器件；高器件（`PS1/C1/C4/L1/U6`）全部归置船尾高腔区（`H ≤ 10.2 mm`）；双舱均改为板内 `U.FL (J7/J8)` 零支节 `50Ω` GCPW 直连内嵌陶瓷天线；KiCad ERC `0/0`、DRC `0/0`。
- **各关联会话必须执行的动作（Action Items）**：
  - `[软件/固件会话]`：**🟡 适配新特性** —— 新增初始化 **`GPIO18`** 为输入（`EXT_DET`：低电平=双舱 `LC29H(EA)` Moving-Base，高电平=单舱回退模式）；默认出厂硬件已改为 `LC29H(EA)` 移动基线跳线（`U2 UART1` 直接输出 `$PQTMTAR`）；其余全部 GPIO（含 `GPIO8 VIN_ADC`、`GPIO4/5 I2C`、`GPIO41/42 CAN`、`GPIO39/40 RS-422`）与 `v1.1` 保持 **100% 一致**。
  - `[结构/外壳会话]`：**🟢 已闭环对齐 `MC-005 / MC-006 / MCR-006`** —— `Core Pod` 与 `Bow Pod` 现均为完整 `144×64 mm` 54 点风筝轮廓且共用 `(+34,±18) / (-30,±20)` 4×M3 螺柱（无需为副板额外制作小板转接支架）；`J4` 居中位于船首舱尾端 `(-56, 0)` 正对单 M8 防水穿舱座；请同步更新结构装配 BOM 中 Bow PCB 尺寸备注即可。
  - `[采购/制造]`：**🔴 下单指引** —— 量产与新外壳装机请直接上传 [hardware_v2/fab/LowPriceCompass_v2_Gerbers_JLCPCB.zip](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_Gerbers_JLCPCB.zip) 与经济型 SMT 文件（[BOM](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_Economical_BOM.csv) / [CPL](file:///d:/Work/LowPriceCompass/hardware_v2/fab/LowPriceCompass_v2_JLC_Economical_CPL.csv)），1 张板即包含 1 套完整双舱（1×Core + 1×Bow）。

---

### `HC-002` (2026-12-03) — 升级 `PCB v1.1`：修复船电浪涌耐压失配、`VIN_ADC` 错接 `GPIO38`、`LC29H(EA)` 移动基线连线、`50 Ω` GCPW 与射频开路支节及 `BUCK_SW` 热回路

- **目标硬件版本**：`v1.1`
- **变更级别**：`Major`（对 **软件/固件会话** 与 **采购/制造下单** 为破坏性必改项；对 **机械结构会话** 外框/孔位/边缘连接器 100% 兼容并已满足 `MCR-001~004`）
- **影响范围**：`[软件/固件]` `[结构/外壳]` `[工业设计]` `[采购/BOM/SMT 下单]`
- **变更原因（基于投产前 9 项同行深度硬件审查闭环）**：
  1. **浪涌保护与后级耐压失配（高危）**：原 `D1 (SMBJ36CA)` 最大钳位电压 $V_C = 58.1\text{V}$，超过原 `U6 (XL1509-5.0, 极限 45V)`、`C1/C2 (50V)`、`D2/D3 (SS36, 60V 零裕量)`，且经济型 BOM 中 `F1` 误配了仅 `24V` 耐压的 `nSMD050-24V (C70076)`，24V 船电系统充电机（28.8V）及抛负载浪涌下存在击穿损坏风险。
  2. **电压采样引脚无 ADC（中危）**：原 `VIN_ADC` 接在 `U1 Pin 31 (GPIO38)`，而 `ESP32-S3` 的 `GPIO38` 无模拟 ADC 功能，无法读取船电电压。
  3. **原理图符号库一致性告警**：原图内嵌 `TJA1051T_3` 等符号与本地库 `LowPriceCompass_Lib.kicad_sym` 不一致，更新库时易引发引脚漂移。
  4. **双 GNSS `LC29H(EA)` 移动基线接线错误 & 默认跳线不便**：原 `R16/R17` 误将两模组的 `Pin 15/16`（厂商保留脚）互连，而移远《LC29H(EA) Moving Base Application Note V1.0》规定主模组使用 `Pin 18/19 (UART2)` 直连从模组 `Pin 21/20 (UART1)` 并以 `Pin 17 (RESET_CTL)` 控制从模组 `Pin 8 (RESET_N)`；同时需串联隔离跳线 `R28/R29` 防止 MCU `GNSS2_RX` 与级联线冲突，并将默认 SMT 贴装改为开箱即用的 `TAU1201 + SMA` 组合。
  5. **射频走线阻抗失配与 `SMA/U.FL` 开路支节**：原 `1.6 mm` 双面板上 `0.55 mm` 射频线并非真实 `50 Ω`，且 `ANT2` 背面被 `NMEA0183_RX/TX` 纵向穿过割裂参考地；`SMA` 与 `U.FL` 直接并联在使用 `U.FL` 时形成约 `7.8 mm` 开路残桩（Open Stub）。
  6. **开关电源 `BUCK_SW` 热回路过细分散**：原 `BUCK_SW` 线宽仅 `0.2~0.3 mm` 且绕行分散，寄生电感大。
- **修改前后对比（Before → After）**：
  - **电源与浪涌防护链**：
    - `F1`：`nSMD050-24V (1206, 24V)` → **`BSMD1812-050-60V` (`1812`, `C883142`, 真 `0.5A / 60VDC`)**
    - `D1`：`SMBJ36CA (Vc=58.1V)` → **`SMBJ33CA` (`C294912`, $V_{\text{RWM}}=33\text{V}$, $V_C=53.3\text{V}$)**
    - `D2~D5`：`SS36 (60V)` → **`SS210` (`C14996`, `100V / 2A SMA` 基础库)**
    - `C1`：`47µF/50V (6.3×5.4mm)` → **`RVT1J470M0810` (`C72524`, `47µF / 63V`, `8×10.5mm`, 实高 `10.2 mm ≤ 11.0 mm`)**
    - `C2`：`100nF/50V` → **`CL21B104KCFNNNE` (`C28233`, `100nF / 100V X7R 0805`)**
    - `U6`：`XL1509-5.0E1 (SOIC-8, 45V Max)` → **`XL7015E1` (`C73013`, `TO-252-5`, `5~80V` 工作 / `85V+` 极限)** + 新增分压反馈 **`R25 = 10kΩ (C25804)` / `R26 = 3.3kΩ (C22978)`**（输出 `5.04V`）
    - `BUCK_SW` 版图：`0.2/0.3 mm` 细线 → **`1.25 mm` 宽顶层紧凑热回路（`U6.2 → D3.1 → L1.1`）**
  - **船电电压采样（`VIN_ADC`）**：
    - `U1 Pin 31 (GPIO38)` + `R1=100k / R2=10k (× 11.0)` → **`U1 Pin 12 (GPIO8 / ADC1_CH7)` + `R1=100k / R2=4.7k (C23162, 倍率 × 22.2766)`**，`Pin 31` 改为 `no_connect`。
  - **双 GNSS 跳线与本地符号库**：
    - 同步统一 [LowPriceCompass_Lib.kicad_sym](file:///d:/Work/LowPriceCompass/hardware/LowPriceCompass_Lib.kicad_sym) 与原理图内嵌符号（`TJA1051T_3`、`MMC5983MA`、`LC29H_TAU1201`、`XL7015E1` 逐字节一致）。
    - 默认贴装（`TAU1201` 模式）：**`R13, R15, R28, R29 = 0Ω (C21189)`**。
    - 备选不贴（`LC29H(EA)` Moving-Base 模式 `DNP`）：**`R12, R14`**（`Pin 3` PPS）、**`R16`**（`U2.18 TXD2 → U3.21 RXD1`）、**`R17`**（`U2.19 RXD2 ← U3.20 TXD1`）、**`R27`**（`U2.17 RESET_CTL → U3.8 RESET_N`）；`U2/U3 Pin 15/16` 悬空 `NC`。
  - **`50 Ω` GCPW 射频馈线与零支节选通**：
    - 射频主干：`0.55 mm` → **`W = 1.15 mm`、`S = 0.25 mm` 顶层共面地间距 GCPW（`1.6 mm` 1oz FR-4 $\varepsilon_r=4.5$ 下 $Z_0 \approx 50.4\ \Omega$）**，移走 `ANT2` 背面 `NMEA0183_RX/TX` 恢复完整 `B.Cu` 地平面并加密对称接地过孔栅栏。
    - 新增 `0Ω` 选通：**`R30, R32 = 0Ω` 默认导通 `SMA (J3/J4)`**；**`R31, R33 = 0Ω_DNP` 备选切换 `U.FL (J7/J8)`**。`J7/J8` 微调至 `(82.2, 112.0)` / `(103.4, 111.8)`（左下相对坐标 `(37.2, 10.0)` / `(58.4, 10.2)`），中心净空 `≥ 3.71 mm`。
- **各关联会话必须执行的动作（Action Items）**：
  - `[软件/固件会话]`：**🔴 破坏性必改** —— 请将固件引脚定义（如 `FIRMWARE_SPEC.md` 及源码 BSP）中的 `VIN_ADC` 由 `GPIO38` 改为 **`GPIO8 (ADC1_CH7)`**，并将电压分压换算系数由 `11.0f` 改为 **`22.2766f` (`104.7f / 4.7f`)**；同时在 `TAU1201` 实板联调时先验证 `0x02 0x57` 等原始载波相位报文输出。
  - `[结构/外壳会话]`：**🟢 无需改模，仅同步参考文档** —— 板框、4 个安装孔（`R ≤ 4.0 mm` 无器件无过孔已实测达标 `6.46~18.24 mm`）、全部板边端子/SMA/USB-C、LED、按键及传感器轴线 **100% 未动**；`C1` 最大高度 `10.2 mm ≤ 11.0 mm`；若防水穿舱转接线文档引用了 `J7/J8 (U.FL)` 坐标，请同步为 `(37.2, 10.0)` 与 `(58.4, 10.2)`。
  - `[设计/面板会话]`：面板电源输入丝印建议由 `DC 9-36V` 同步为 **`DC 9-33V`**，板面版本号升为 `v1.1`。
  - `[下单/采购会话]`：**🔴 严禁使用任何旧版文件下单** —— 请使用本次 `v1.1` 全新导出的 [LowPriceCompass_Gerbers_JLCPCB.zip](file:///d:/Work/LowPriceCompass/hardware/fab/LowPriceCompass_Gerbers_JLCPCB.zip) + [LowPriceCompass_JLC_Economical_BOM_v2.csv](file:///d:/Work/LowPriceCompass/hardware/fab/LowPriceCompass_JLC_Economical_BOM_v2.csv) + [LowPriceCompass_JLC_Economical_CPL_v2.csv](file:///d:/Work/LowPriceCompass/hardware/fab/LowPriceCompass_JLC_Economical_CPL_v2.csv) 下单（默认已配齐 `TAU1201 + SMA` 所需全部 `0Ω` 跳线，无需手工搬移电阻）。
- **关联提交/导出产物**：已全量重新生成并通过校验：`erc_report.json` (`0` 违规)、`drc_report.json` (`0` 违规 / `0` 未连接)、`LowPriceCompass.net`、`LowPriceCompass_Gerbers_JLCPCB.zip`、`LowPriceCompass_POS.csv`、`LowPriceCompass_Schematic.pdf`、`LowPriceCompass_PCB_Layout.pdf`、3 张 3D 渲染图（`Top/Iso/Bottom`）及全部 3 份 BOM + 2 份 CPL 表。

---

### `HC-001` (2026-11-27) — 修复 `U11 (TJA1051T/3)` `VIO` 悬空断路隐患、清除 DRC 警告并统一校准全套 BOM

- **目标硬件版本**：`v1.0.1`
- **变更级别**：`Major`（对 **PCBA 打样与采购会话** 为破坏性关键修正；对 **软件 / 结构 / 外壳** 零改动）
- **影响范围**：`[采购/BOM/SMT 下单]`
- **变更摘要**：将 `U11 Pin 5` 接入 `/ISO_5V` 兼容 `TJA1051T/3 (C5342108)` / `SIT1051T/3 (C1121842)`，清除 `(53.25, 80.25)` 悬空过孔，修正 `ISO7721DR (C366164)`（严禁 `FDR`）与 `SW1/SW2 (C127509)` 选型。（注：全部修改已完整继承并包含在 `v1.1 / HC-002` 中。）

---

### `HC-000` (2026-11-27) — 确立自研混合罗经单板 `PCB v1.0` 基线（替代早期洞洞板原型方案）

- **变更级别**：`Major`（架构级基线切换）
- **影响范围**：`[软件/固件]` `[结构/外壳]` `[工业设计]` `[采购/BOM]`
- **背景摘要**：替代早期 [README.md](file:///d:/Work/LowPriceCompass/README.md) 洞洞板方案，确立 `ESP32-S3-WROOM-1-N16R8` + 双频双天线 GNSS（`TAU1201` / `LC29H(EA)`）+ 板载 `LSM6DS3TR-C` / `MMC5983MA`（保留 `J9` BNO085 排母）+ `3kV` 隔离 NMEA2000/NMEA0183 单板架构。

---

## 4. 新增变更记录标准模板（供本 PCB 会话后续追加使用）

```markdown
### `HC-00X` (YYYY-MM-DD) — [一句话概括本次硬件修改]

- **目标硬件版本**：`v1.x`
- **变更级别**：`Major（破坏性，下游必须改代码/改模型）` / `Minor（兼容新增）` / `Patch（仅内部走线/阻容优化，外部零影响）`
- **影响范围**：`[软件/固件]` `[结构/外壳]` `[工业设计]` `[采购/BOM]`
- **变更原因**：说明发现的问题、DFM/DRC 优化、成本或性能改进动机。
- **修改前后对比（Before → After）**：
  - 原理图/引脚：`...` → `...`
  - PCB 尺寸/孔位/接插件坐标：`...` → `...`
  - BOM/贴装跳线：`...` → `...`
- **各关联会话必须执行的动作（Action Items）**：
  - `[软件会话]`：`...`（若无影响填“无需修改”）
  - `[结构会话]`：`...`（若无影响填“无需修改”）
  - `[设计会话]`：`...`（若无影响填“无需修改”）
- **关联提交/导出产物**：注明是否已同步重新生成 Gerber / BOM / POS / STEP / PDF。
```
