# HybridCompass (LowPriceCompass) 固件开发配置、接线与协议总手册

> **用途说明**：本文档作为开启独立固件开发会话的完整上下文基准，汇总了 `ESP32-S3` 引脚分配、面包板/杜邦线联调接线、供电与无磁注意事项、`TAU1201` 实测双频载波相位二进制协议、九轴传感器配置、核心融合算法及航海输出协议规范。
>
> **硬件零修改迁移保证**：按本文档引脚接线，开发板面包板阶段编写的固件可**一字不改直接烧录**到嘉立创打样的正式自研 PCBA 上运行。

---

## 一、主控芯片与构建环境配置

- **目标模组**：`ESP32-S3-WROOM-1-N16R8`（双核 240 MHz LX7 + 单精度 FPU，**16 MB Flash** + **8 MB Octal PSRAM**）
- **推荐框架**：`ESP-IDF v5.x`（推荐原生使用 `driver/mcpwm_cap.h`、`driver/twai.h`、`driver/i2c_master.h`、`driver/uart.h`）或 `PlatformIO (espidf / arduino-esp32)`
- **关键编译/板级配置项（`sdkconfig` / `platformio.ini`）**：
  - Flash 模式：`QIO`，大小 `16 MB`
  - PSRAM 模式：**`Octal (OPI) PSRAM`**（`8 MB`）
  - **严禁占用的 GPIO**：`GPIO35 / GPIO36 / GPIO37`（已被内部 Octal PSRAM 占用，绝对不可复用！）
  - **Strapping 引脚避让**：`GPIO0`（BOOT 键）、`GPIO3 / GPIO45 / GPIO46` 未外接冲突上下拉，软件勿随意改作上电敏感外设。
  - **原生 USB 调试口**：`GPIO19 (D-) / GPIO20 (D+)` 直连 Type-C（启用 `USB Serial/JTAG` 或 `TinyUSB CDC`，免外置串口芯片）。

---

## 二、完整硬件接线图与 GPIO 引脚分配表

### 1. 杜邦线联调拓扑图

```mermaid
flowchart LR
    subgraph ESP["ESP32-S3-WROOM-1-N16R8 开发板 / 自研PCB"]
        PWR["3V3 / 5V(VBUS) / GND"]
        I2C["GPIO4 (SDA) / GPIO5 (SCL)<br/>GPIO6 (MAG_INT) / GPIO7 (IMU_INT1)<br/>GPIO15 (SENS_RST)"]
        U1["UART1: GPIO9 (TX) / GPIO10 (RX)<br/>GPIO11 (PPS1 - MCPWM Capture)"]
        U2["UART2: GPIO12 (TX) / GPIO13 (RX)<br/>GPIO14 (PPS2 - MCPWM Capture)"]
        BUS["TWAI(CAN): GPIO42(TX)/GPIO41(RX)<br/>RS-422: GPIO40(TX)/GPIO39(RX)<br/>ADC: GPIO38 | LED: GPIO1/2"]
    end

    subgraph COMP["9轴罗经模块 (3.3V ONLY!)"]
        CP["VCC(3.3V) / GND<br/>SDA / SCL / INT / RST"]
    end

    subgraph G1["GPS1 主天线 (船尾基准 TAU1201 #1)"]
        G1P["VCC(5V或3.3V看丝印) / GND<br/>RXD / TXD / 1PPS"]
    end

    subgraph G2["GPS2 从天线 (船首定向 TAU1201 #2)"]
        G2P["VCC(5V或3.3V看丝印) / GND<br/>RXD / TXD / 1PPS"]
    end

    PWR ---|"3.3V + 共地 (严禁5V!)"| CP
    I2C ---|"SDA↔SDA, SCL↔SCL"| CP

    PWR ---|"优先接5V分流(若板载LDO) + 共地"| G1P
    U1 ---|"串口交叉: GPIO9→RXD, GPIO10←TXD, GPIO11←PPS"| G1P

    PWR ---|"优先接5V分流(若板载LDO) + 共地"| G2P
    U2 ---|"串口交叉: GPIO12→RXD, GPIO13←TXD, GPIO14←PPS"| G2P
```

### 2. 全功能 GPIO 引脚对照表（与自研 PCB 100% 锁定）

| 功能子系统 | 网络名 | ESP32-S3 GPIO | 方向 | 连接目标与软件配置说明 |
|---|---|---:|---|---|
| **I2C 磁惯导总线** | `I2C_SDA` | **`GPIO4`** | 双向 | I2C0 `400 kHz`（4.7k 上拉至 3.3V） |
| | `I2C_SCL` | **`GPIO5`** | 输出 | 同上 |
| | `MAG_INT` | **`GPIO6`** | 输入 | `MMC5983MA` 数据就绪中断（高有效，可选） |
| | `IMU_INT1` | **`GPIO7`** | 输入 | `LSM6DS3TR-C` / `ISM330DHCX` / `BNO085` 中断（可选） |
| | `SENS_RST` | **`GPIO15`** | 输出 | 外插 `BNO085` 硬件复位脚（低电平复位，可选） |
| **GNSS1 主模块 (船尾)** | `GNSS1_RX` | **`GPIO9`** | MCU TX | 接 `TAU1201 #1` 的 **`RXD`**（UART1，`115200 bps`） |
| | `GNSS1_TX` | **`GPIO10`** | MCU RX | 接 `TAU1201 #1` 的 **`TXD`**（UART1，`115200 bps`） |
| | `GNSS1_PPS` | **`GPIO11`** | 输入 | 接 `TAU1201 #1` 的 **`1PPS`**（建议绑定 **MCPWM 硬件捕获**） |
| **GNSS2 从模块 (船首)** | `GNSS2_RX` | **`GPIO12`** | MCU TX | 接 `TAU1201 #2` 的 **`RXD`**（UART2，`115200 bps`） |
| | `GNSS2_TX` | **`GPIO13`** | MCU RX | 接 `TAU1201 #2` 的 **`TXD`**（UART2，`115200 bps`） |
| | `GNSS2_PPS` | **`GPIO14`** | 输入 | 接 `TAU1201 #2` 的 **`1PPS`**（建议绑定 **MCPWM 硬件捕获**） |
| **隔离 NMEA2000 (CAN)** | `CAN_TX` | **`GPIO42`** | 输出 | ESP32-S3 TWAI `250 kbps` → `ISO7721DR` → `TJA1051T/3` |
| | `CAN_RX` | **`GPIO41`** | 输入 | 同上 |
| **隔离 NMEA0183 (RS-422)** | `NMEA0183_TX` | **`GPIO40`** | 输出 | UART0/软件或串口映射 → `ISO7721DR` → `SP490EEN` (`4800/38400 bps`) |
| | `NMEA0183_RX` | **`GPIO39`** | 输入 | 可选接收外部风速/计程仪 NMEA0183 转发 |
| **系统状态与电源监测** | `VIN_ADC` | **`GPIO38`** | 模拟输入 | 船电 `9~36V` 经过 `100k / 10k` 分压（分压比 `1/11`） |
| | `LED_RTK_IO` | **`GPIO1`** | 输出 | 蓝灯：双天线载波相位固定解（RTK Fix）指示 |
| | `LED_HDG_IO` | **`GPIO2`** | 输出 | 黄灯：混合罗经航向有效输出指示 |
| | `MCU_BOOT` | **`GPIO0`** | 输入 | BOOT 按键（兼作长按恢复出厂/触发磁校准按键） |

### 3. 硬件联调 5 条核心避坑事项

1. **电压红线**：9 轴罗经模块（`MMC5983MA` / `LSM6DS3` / `SEN-19895` / `BNO085`）**必须接 `3.3V`，严禁接 `5V`**！
2. **供电与 500 mA 临界点**：
   - 关 Wi-Fi 整机均值约 `165 ~ 255 mA`（普通 500 mA USB 口轻松带动）；
   - 开 Wi-Fi 时发射瞬态峰值可达 `480 ~ 560 mA`，**开发板自带 `3.3V` LDO 极易掉压触发 Brownout 重启**！
   - **对策**：两块带板载 LDO 的 GPS 模块优先接开发板 **`5V (VBUS)`** 引脚分流，只把 9 轴模块留在 `3V3` 上；插电脑 USB 3.0（900 mA）+ 短粗线；如仍遇重启，固件初始化 Wi-Fi 后把发射功率限制在 `11 ~ 15 dBm`（`esp_wifi_set_max_tx_power`），并在电源轨并一颗 `470~1000 µF` 电解电容。
   - **实测确认（开发板，双 USB 供电）**：STA 关联办公网在 `15 dBm` 下正常；**软 AP（热点）角色更容易拉垮电源**，因为 beacon 是连续的且没有 modem sleep——`21 dBm` 与 `15 dBm` 都在 `esp_wifi_start()` 之后 ~1 ms 内触发 `Brownout detector was triggered`，`10 dBm` 才稳定。所以软 AP 台架默认 `CONFIG_HC_WIFI_MAX_TX_POWER=40`（=10 dBm），并且启动时按 `esp_reset_reason()`+`rtc_reset_reason()` 识别 brown-out，连续 3 次“射频已武装却 brown-out 复位”就自动不武装射频（存 NVS），避免无限重启循环。
3. **串口必须交叉 + 全局共地**：`ESP32 TX → GPS RXD`、`ESP32 RX ← GPS TXD`，所有模块 `GND` 必须可靠连通。
4. **功分器防馈电对冲（对标 `UM982` 时）**：使用一分二有源功分器同时喂给 `UM982` 与 `TAU1201` 时，务必把 **`DC PASS`（直流直通）口接 `UM982`**、**`DC BLOCK`（隔直）口接 `TAU1201`**，防止两路 3.3V 天线馈电对冲。
5. **地磁无磁红线**：测试罗经模块时远离电脑、USB 金属接头与电源电感；外置有源天线装上无磁测试夹具前，**务必揭开底贴抠除内置钕铁硼强磁铁**。

---

## 三、TAU1201（HD8040D）实测底层载波相位二进制协议规范

> 以下协议与字节偏移均已在实机 `COM5 @ 115200 bps`（芯片 `HD8040D.00523ee4`，出厂标准固件 `3.1509.dcaae6`）上实测抓包验证通过；完整 Python 验证脚本见 [`hardware/scripts/tau1201_phase_monitor.py`](../hardware/scripts/tau1201_phase_monitor.py)。

### 1. 协议帧格式与校验算法（Allystar HD Binary）
- **帧结构**：`0xF1 0xD9`（2B 同步头） + `Class` (1B) + `ID` (1B) + `Length` (2B 小端无符号) + `Payload` (`Length` B) + `CK_A` (1B) + `CK_B` (1B)
- **校验和（Fletcher-8，计算范围：从 `Class` 字节到 `Payload` 最后一个字节）**：
  ```c
  uint8_t ck_a = 0, ck_b = 0;
  for (size_t i = 0; i < body_len; i++) {
      ck_a = (uint8_t)(ck_a + body[i]);
      ck_b = (uint8_t)(ck_b + ck_a);
  }
  ```
- **应答帧**：`ACK-OK` = `F1 D9 05 01 02 00 <cls> <id> ...`；`ACK-NAK` = `F1 D9 05 00 02 00 <cls> <id> ...`。
- **重要避坑**：固件 `3.1509.dcaae6` **屏蔽了标准 RTCM 3.3 MSM4/MSM7（`0xF8 0x4D/0x7F` 等均返回 `ACK-NAK`）**，必须使用下方实测有效的 `0x02 0x01` + `0x01 0x30` 组合！

### 2. 上电初始化必发指令（HEX 原文）

| 作用 | Class / ID | 完整十六进制指令帧（直接 `uart_write_bytes` 发送） |
|---|---|---|
| 查询固件版本 (`MON-VER`) | `0x0A 0x04` | `F1 D9 0A 04 00 00 0E 34` |
| **开启基带周期原始载波相位流** | **`0x02 0x01`** | **`F1 D9 02 01 01 00 01 05 12`** *(开启后 1Hz 输出 `0x02 0x57`)* |
| 关闭基带原始载波相位流 | `0x02 0x01` | `F1 D9 02 01 01 00 00 04 11` |
| **开启 1Hz `NAV-SVINFO`（伪距+仰角/方位角）** | **`0x06 0x01`** | **`F1 D9 06 01 03 00 01 30 01 3C A3`** *(开启后 1Hz 输出 `0x01 0x30`)* |
| 关闭 `NAV-SVINFO` | `0x06 0x01` | `F1 D9 06 01 03 00 01 30 00 3B A2` |
| **开启 1Hz `NAV-POSLLH`（接收机自己的经纬度）** | **`0x06 0x01`** | **`F1 D9 06 01 03 00 01 02 01 0E 47`** *(解析表见 §3.5)* |
| 关闭 `NAV-POSLLH` | `0x06 0x01` | `F1 D9 06 01 03 00 01 02 00 0D 46` |

> **2026-12-04 实测补注**：这台固件对 class `0x06` 的使能帧**多数回 ACK-NAK**（包括所有 `0x0E xx` NMEA），
> 但 `01/02`、`01/30`、`02/57` 本来就在输出。固件仍然每次都发使能帧（接收机配置只存 RAM，掉电丢），
> 并在 `STAT msg a1` 里列出实际收到的消息；探新消息用 `HDSEND`（发原始帧 + 读 ACK-OK/NAK）。

> **注意**：开启原始流后单颗模块每秒数据量约 `2.5 ~ 3.0 KB/s`（NMEA + `0x02 0x57` + `0x01 0x30`），在 `115200 bps`（`~11.5 KB/s`）下带宽充裕，建议 ESP32-S3 两路 UART RX 环形缓冲区均设为 **`>= 8192 bytes`**。

### 3. 核心数据帧 `0x02 0x57`（基带双频载波相位跟踪包）解析表

> **⚠️ 2026-07-27 实测更正（固件 `3.1509.dcaae6 HD8040D.00523ee4`，开发板 + 双模块实测）**
> 早期文档写的“定长 `260 + N × 48`”**不成立**。实测：
>
> | 项目 | 实测值 |
> |---|---|
> | 记录步长 | **`48 B`（与文档一致）** ✅ |
> | 头部长度 | **可变：`492 ~ 540 B`**，随通道数增长（疑似头部内含每通道子表），因此 **不能用 `len - 260` 反推通道数** |
> | 整帧长度 | `len = 549 ~ 2308 B`（payload，`F1 D9 02 57 <len16>`），即 **最大 payload 上限必须 ≥ 4096 B**，否则整帧按长度错误丢弃（`raw=0` 假象） |
> | `t_epoch` | 不是整秒！实测 `629.100 / 636.100 / 967.100 s`，**`0.1 s` 网格**。⚠️ 但它的**基准是每台接收机自己的自由计时**，不是 GPS 历元——见下面 2026-12-04 的更正，当时“两台数值逐位相同”只是**同时上电的巧合** |
>
> 固件现按“头部长度 = `len − k × 步长`”反推布局：先定记录起点使**两条相邻记录合理**，再要求**至少 1 条合理记录**并取最多合理记录的解；同时保留对 `260 + N×48` 的识别与日志（`rawx layout: header=... stride=... sane=...`）。
> 实测样例：`header=540 B stride=48 B N=35 sane=35/35`、`header=492 B stride=48 B N=39 sane=39/39`。
>
> 另：通道数可达 **38/39**（L1CA + L5 + B1I + B2a + E1 多频并存），固件的通道/卫星上限相应提到 `64`；`hc_epoch_t` 因此约 `5 kB`，**不得放在任务栈上**（实测会把 main 任务栈打穿 ⇒ `Guru Meditation` 复位）。

> **⚠️ 2026-12-04 实测更正：`t_epoch` 历元配对不可单独依赖，`1PPS` 不是可选项**
>
> 同一对模块（`3.1509` 固件）、同一台开发板，单独重启其中一台后：
>
> ```text
> TIME: nav time a1 434660.000 s  a2 434660.000 s  agree to +0.000 s
>       | rawx epochs +2.200 s apart  -> rawx epoch base is per-receiver
> PAIR: a1 t=56980.100 ch=34 age=0 ms | a2 t=56977.900 ch=35 age=5 ms
>       | dt=+2200.0 ms -> receivers on different epochs (0 paired / 1090 refused)
> ```
>
> 结论：
> - 两台的**导航时间**（`01/02` POSLLH 的 iTOW）完全同步（差 `0.000 s`）——定位本身没问题；
> - 但 rawx 里的 `t_epoch` 是**每台自己从上电起的自由计时**（两台各走各的，差值就是上电时刻差），
>   所以它只能证明“每台自己的采样是 1 Hz 连续”，**不能证明两台在同一瞬间观测**；
> - 历元差 2.2 s 时两路载波相位对应不同时刻的卫星位置，双差在物理上无效；固件拒绝配对是**正确行为**；
> - **不得**改成“按到达顺序配对”或“学习一个固定历元偏差”——卫星在 2 s 内移动米级，而 730 mm 基线
>   要的是厘米级（L1 上 1 个整数周 = `15.1°` 方位）；
> - 双天线载波相位测向**必须接 `1PPS`（`GPIO11`/`GPIO14`）**，用硬件捕获把两台锁到同一个上升沿；
>   上一段“两台 `t_epoch` 逐位相同”仅当两台同时上电时成立，单独重启任一台就会整条链路静默失效。
>
> 固件现在把这件事写成两行日志（`PAIR:` 配对被哪道门挡住、`TIME:` 导航时间 vs rawx 历元基准）
> 并在 Web 原始角度面板里给出 `pairwhy` / `pairdt` / `itowdiff`。

> **⚠️ 2026-12-04 实测：GNSS 串口带宽不是瓶颈，提模块波特率也解决不了输出问题**
>
> ```text
> GNSS bus: a1 4.1 kB/s = 36% of 115200 bps | a2 3.7 kB/s = 32% of 115200 bps
> ```
>
> - 115200 **8N1** 的实际字节率 = baud/10 = **11.5 kB/s**；两台模块在 rawx(1 Hz、单帧最大 2308 B)
>   + SVINFO + 导航报文下各跑 3.6–4.3 kB/s，**~3 倍余量**，`drop=0 ckerr=0`；
> - 紧的是 **NMEA0183 输出侧**：4800 bit/s = 480 B/s，比 GNSS 入口小 24 倍；它的波特率有运行时
>   旋钮 `SET BAUD0183=`（NVS `nmbd`，立即生效，测试阶段设 115200，出厂 4800）；

> **状态更新（秒脉冲已接）**：两台模块 1PPS → `GPIO11`/`GPIO14`，`hc_pps` 双路捕获
> `skew=4000 ns`、`jit≈0.3-0.7 µs`。§5.2 #2 里“必须接 1PPS”这一条已满足：配对改判
> **1PPS 捕获时刻同一秒 + 每台历元跟着自己脉冲走**（`main/hc_timebase.c`），
> 实测 `dpps=+0.005 ms`、`epoch base ... 21 ok / 0 bad`，漏斗 `24 paired → 20 进解算 → 19 DD`，
> `nsat=20 ndd=19 rms=0.135 cyc`、GNSS 原始角 `229.20 deg`。仍是 float，所以航向仍不输出。
> - 这台接收机**不响应 CFG-UART**：`HDSEND ANT=1 CLS=06 ID=00`（CFG-UART 查询）没有任何回复
>   （既无 ACK-OK 也无 ACK-NAK），同理 `CFG-MSG` 的 `0x0E` 目标全部 ACK-NAK、`01/07`、`01/09` 直接 NAK。
>   所以它的波特率**不能从固件改**；`CONFIG_HC_GNSS_BAUD`（默认 115200）只用于匹配已用 PC 工具
>   改过波特率的模块，两侧必须同步，否则只会变成 `ckerr` 计数。
> - 固件把这份负载直接打出来（日志 `GNSS bus:`、`status.json` 的 `gnssbaud/gnsskbps/gnssbus`、
>   Web 原始角度面板里的 “receiver UART load” 行），免得再靠算术猜。

- **帧头关键字段（前 ~500 字节）**：
  - `offset 0` (`double`, 8B)：`t_epoch` — 历元时间（s，**0.1 s 网格**）。❗ **每台接收机自己的自由计时基准**，
    所以下一步必须先接 `1PPS` 把两台锁到同一个上升沿，才能做同历元配对（见上方 2026-12-04 更正）
  - `offset 16` (`double`, 8B)：`t_rx` — 本机硬件时钟锁存时刻（s）
- **通道记录区（起始偏移见上表，每通道 `48` 字节，`#pragma pack(1)` 小端）**：

| 相对偏移 | 类型 | 字段名 | 物理意义与实测说明 |
|---:|---|---|---|
| `+0` | `uint16_t` | `sv` | 卫星 PRN 号（如 GPS `1..32`，QZSS `193..199`，BDS `1..63`） |
| `+2` | `uint16_t` | `sig` | 星座与频点码：`0x0002` GPS-L1CA、`0x0402` **GPS-L5**、`0x0004/0x0005` QZS-L1、`0x0404/0x0405` **QZS-L5**、`0x0020/0x0021` BDS-B1I、`0x0420` **BDS-B2a(L5)**、`0x0010` GAL-E1、`0x0410` **GAL-E5a** |
| `+4` | `int16_t` | `h4` | 通道/数据位索引（导频无数据通道为 `-1`） |
| `+6` | `int16_t` | `bit_rate` | 导航电文速率（`50` bps / `250` SBAS / `500` BDS GEO / `0` L5 导频） |
| `+8` | `float` | `code_frac` | 码相位小数部分（`0.0 ~ 1.0`） |
| **`+12`** | **`float`** | **`carr_frac`** | **载波相位小数周 $\phi \in [0.0, 1.0)$ cycle（核心观测量，毫米级精度！）** |
| `+16` | `double` | `nco_carr` | 载波 NCO 频率 = $f_{\text{IF}} + f_{\text{Doppler}}$（Hz；L1 IF≈`938 kHz`，L5/B2a IF≈`1215 kHz`，B1I IF≈`2370.2 kHz`） |
| `+24` | `double` | `nco_code` | 码 NCO 频率（Hz） |
| `+45` | `uint8_t` | `lock` | 载波跟踪锁存计数/标志 |
| `+46` | `uint16_t` | `h46` | 低字节 `h46 & 0xFF` 为载噪比 **`SNR` (`dB-Hz`)** |

### 4. 辅助数据帧 `0x01 0x30`（`NAV-SVINFO`：伪距 + 卫星仰角/方位角）解析表
- **包总长度**：`8 + numCh × 24` 字节
- **帧头**：`offset 0` (`uint32_t`): `iTOW` (ms)；`offset 4` (`uint32_t`): `numCh`
- **每通道 24 字节（小端 `<HBBBbhifd`）**：
  - `+0` (`uint16_t`): `svid`（GPS `1..32`，QZSS `193..199`，**北斗为 `200 + PRN`**）
  - `+4` (`uint8_t`): `cno` (`dB-Hz`)
  - **`+5` (`int8_t`): `elev`**（卫星仰角，度 `0..90°`）
  - **`+6` (`int16_t`): `azim`**（卫星方位角，度 `0..360°` 或 `-180..180°`）
  - `+12` (`float`): `doppler_dm_s`（径向多普勒速度）
  - **`+16` (`double`): `pseudorange_m`**（完整米级伪距，约 `2.0e7 ~ 3.8e7 m`）
- **工程红利**：直接用 `(elev, azim)` 构造 ENU 坐标系下的卫星视线单位向量 $\mathbf{e}^i = [\cos\text{El}\sin\text{Az},\; \cos\text{El}\cos\text{Az},\; \sin\text{El}]^T$，**ESP32-S3 无需解算广播星历即可直接构建双差观测矩阵！**

### 5. 实测消息集，以及位置帧 `0x01 0x02`（NAV-POSLLH）

本节是 2026-12-04 在台架上拿真实字节读出来的，**不是文档中的**。查法：`STAT msg a1`（直方图 +
包长）、日志里每种 class/id 前 3 条 payload 的 hex、`HDSEND CLS=… ID=… PAY=…` 发原始帧并读 ACK。

- **接收机默认就在发（两副天线各自）**：`02/57`（RAWX，~2.3 kB）、`01/30`（SVINFO，584–656 B）、
  `01/01`、`01/02`、`01/11`、`01/12`、`01/21`、`01/22`、`01/31`，以及对 `CFG-VER` 的回复 `0A/04`（固件版本
  `3.1509.dcaae6`，硬件串 `HD8040D.`），对 class `0x02` 配置帧的回复 `05/01`（ACK-OK）。
- **想开 NMEA 输出是行不通的**：所有 `CFG-MSG` 目标 `0x0E xx`（GGA/RMC/…）都是 **ACK-NAK**，
  `01/07`（NAV-PVT）、`01/09`（NAV-UTC）也被 NAK。所以**0183 口的经纬度必须由固件自己从二进制造**。
- **`01/02` = NAV-POSLLH（28 B，u-blox V3 布局，小端）**：

  | 偏移 | 类型 | 含义 |
  |---:|---|---|
  | 0 | `uint32` | `iTOW`（GPS 周内毫秒，**不是 UTC**） |
  | 4 | `int32` | 经度，`1e-7 deg` |
  | 8 | `int32` | 纬度，`1e-7 deg` |
  | 12 | `int32` | 椭球高，`mm` |
  | 16 | `int32` | 平均海平面高，`mm` |
  | 20 | `uint32` | `hAcc`，`mm` |
  | 24 | `uint32` | `vAcc`，`mm` |

  验证方式：两副天线都解到 `22.70961°N 114.38917°E`、椭球高 130 m、`hAcc` 4–7 m，与阳台位置一致；
  `01/01`（POSECEF，ECEF `mm`）三轴与之自洽。
  全零（无定位）和越界（单 bit 翻转能把纬度推到 210°）必须拒收；使能帧在 `hc_gnss_enable_stream()`
  里随 RAWX/SVINFO 一起发（接收机的消息配置只存在 RAM，掉电会丢）。
- **`01/21` 看着像 DOP 但解不出**（两次采样逐字相同），所以固件吐的 `GGA` 里 **`HDOP` 留空**而不是填
  一个看着合理的数；`01/22` 像速度但未确认，因此 `$GPVTG` 暂不输出。

---

## 四、I2C 九轴传感器配置清单

| 传感器芯片 | I2C 地址 (7-bit) | 适用场景 | 固件驱动关键点 |
|---|---:|---|---|
| **`LSM6DS3TR-C`** (6 轴 IMU) | **`0x6A`** | 自研量产 PCB (`U4`) | `ODR = 104 Hz` 或 `208 Hz`；加速度量程 `±4g`，陀螺仪 `±500 dps` |
| **`ISM330DHCX`** (6 轴 IMU) | `0x6B` / `0x6A` | 研发 `SEN-19895` 套件 | 寄存器与 LSM6DS3 高度兼容，注意 `WHO_AM_I = 0x6B` |
| **`MMC5983MA`** (3 轴磁力计) | **`0x30`** | 量产 PCB (`U5`) & `SEN-19895` | 18-bit 超低噪声（0.4 mG）；**上电与周期性执行片上 SET/RESET 消磁脉冲** (`(M_set - M_reset)/2` 彻底消除传感器零偏与剩磁！) |
| **`BNO085`** (集成 9 轴) | `0x4A` / `0x4B` | 研发手焊插 `J9` 备选 | SH-2 SHTP 协议，支持直接输出四元数，硬件复位接 `GPIO15` |

> **建议固件启动时自动 I2C 扫描探测**：检测 `0x30` + (`0x6A` 或 `0x6B`) 走原生九轴融合驱动；检测到 `0x4A/0x4B` 自动切换 `BNO085` 驱动。

---

## 五、软件系统架构、核心算法与安全红线

### 1. ESP32-S3 双核 FreeRTOS 任务划分建议
- **Core 1（实时解算核，高优先级）**：
  - `task_gnss_rx`：双串口 DMA/中断收包解析 `0x02 0x57`、`0x01 0x30` 与 NMEA (`GGA/RMC/ZDA`)
  - `MCPWM Capture ISR`（`IRAM_ATTR`）：80 MHz (`12.5 ns`) 硬件捕获 `GPIO11 / GPIO14` 的 `1PPS` 上升沿，消除任何 FreeRTOS/Wi-Fi 中断抖动
  - `task_imu_mag`：`100 Hz` 采样六轴 IMU + `50~100 Hz` 采样 `MMC5983MA`（周期性 SET/RESET）
  - `task_heading_solver`：双天线同历元配对 → L1+L5 双差载波相位基线约束搜索（AFM / Constrained LAMBDA，固定基线长度 $L \in \{0.30, 0.50, 0.80, 1.00\}\text{ m}$ 可配）→ 与九轴 EKF 融合输出平滑航向、横滚、纵摇、转向率
- **Core 0（通信与管理核）**：
  - `task_nmea2000`：TWAI `250 kbps`，输出标准 `PGN 127250`（船首向）、`PGN 127257`（姿态）、`PGN 127251`（转向率）
  - `task_nmea0183`：RS-422（默认 `4800` 或可配 `38400 bps`）+ Wi-Fi TCP/UDP 广播 `$GNHDT`、`$GPHDM`、`$GNROT`
  - `task_web_cfg`：Wi-Fi AP/STA Web 配网与参数页（配置基线长度、船首安装零偏、磁偏角、触发 3D 椭球磁校准、实时查看双天线残差与卫星状态，参数存 NVS）

### 2. 必须严格遵守的航海安全红线（写代码时强制校验）
1. **严禁伪造真航向（`HDT`）**：仅当双天线载波相位固定解（RTK Fix）有效，或用户显式配置了合法磁偏角并处于有效磁校准状态时才允许输出真航向；磁偏角未配置时，纯磁罗经模式**只能输出 `$GPHDM`（磁航向）和 PGN 127250 Magnetic**，严禁伪装成 `$GNHDT`！
2. **失效静音原则**：当传感器 I2C 通信异常、数据超时（如 `> 500 ms`）、出现 `NaN / Inf` 或磁校准失效时，必须立即置无效标志并停止输出旧的陈旧航向值，同时熄灭/快闪状态灯。
3. **角度归一化与跨 `0°/360°` 连续性**：所有航向角严格归一化到 `[0.0, 360.0)`；滤波与插值必须在单位圆 $(\sin\theta, \cos\theta)$ 或最短圆弧差 `wrap180(a - b)` 上进行，防止 `359.5° ↔ 0.5°` 跳变抖动。
4. **位置可以输出，但不准掺水**：经纬度不是航向，不受第 1 条的源合法性门约束（磁链未校准时
   `$GNGGA` 照样发）；但必须：定位新鲜（实测 `age < 2 s`，否则不发）；`quality` 只报能证明的那一档
   （这套消息只能证明单点定位 ⇒ 永远报 `1`，不许报 `4`/`5`）；**没有可验证来源的字段一律留空，
   而不是填一个看着合理的数**（现在 `HDOP` 就是空的）；而两天线 POSLLH 之差（米级）
   **不得**当航向用——那正是载波相位存在的理由。

---

## 六、新软件会话推荐开发顺序（Milestone 清单）

1. **M1 — 工程脚手架与外设自检**：搭建 ESP-IDF / PlatformIO 工程（开启 16MB Flash + 8MB Octal PSRAM），跑通 I2C 扫描、九轴原始数据读取、`GPIO1/2` LED 与 `GPIO11/14` MCPWM 1PPS 捕获。
2. **M2 — 双路 `TAU1201` 同步采集器**：串口自动发 `0x02 0x01` 与 `0x01 0x30` 开启指令，实现双路 `0x02 0x57` 按 `t_epoch` 精确历元对齐，串口打印双天线同星双差小数周相位 $\nabla\Delta\phi$（先接同一根天线经功分器做**零基线测试**，验证双差相位噪声 `< 0.02 cycle ≈ 4 mm`！）。
3. **M3 — 短基线单历元测向解算器**：基于基线长度约束 $L$ + 双频（L1+L5/B2a）双差载波相位搜索解算三维基线向量 $(\text{Heading}, \text{Pitch})$，在室外无磁夹具上与 `UM982` 黄金基准板逐 `15°` 同角对标验收。
4. **M4 — 九轴 EKF 融合 + 断星保持**：加入 `MMC5983MA` SET/RESET 消磁与在线硬/软铁校准，实现卫星 Fix 时自标定、断星瞬间无缝切换九轴磁惯导保持航向。
5. **M5 — 航海总线与 Web 配网**：打通 NMEA2000 (`PGN 127250/127257/127251`)、NMEA0183 (`HDT/HDM/ROT`) 及 Wi-Fi Web 调试/配置界面。
