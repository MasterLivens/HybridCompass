# HybridCompass Firmware (ESP32-S3)

本目录存放 `ESP32-S3-WROOM-1-N16R8` 双天线 L1+L5 载波相位测向 + 九轴磁惯导融合 + 隔离 NMEA2000/NMEA0183 固件源码。

- **完整软件配置、硬件接线图、`TAU1201` 实测二进制协议与开发路线图**：请先读 **[FIRMWARE_SPEC.md](FIRMWARE_SPEC.md)**（新开软件开发会话时直接让助手读该文件即可无缝衔接）。
- **联网配置 / 调试通道（Web UI + UDP 命令 + `$HC...` 报文）规范**：**[PROTOCOL.md](PROTOCOL.md)**。
- **当前进度快照 / 交接**：**[AGENT_STATUS.md](AGENT_STATUS.md)**。
- **PC 端 `TAU1201` 实时相位验证脚本**：[`../hardware/scripts/tau1201_phase_monitor.py`](../hardware/scripts/tau1201_phase_monitor.py)
- **本 README 说明**：源码结构、编译烧录、当前里程碑完成度、上位机单元测试、以及两处必须现场确认的硬件/驱动疑点。

---

## 1. 源码结构（ESP-IDF v5.3+ 工程）

```
firmware/
├── CMakeLists.txt              ESP-IDF 工程入口
├── Kconfig.projbuild           基线长度 / PPS 后端 / 总线速率 / VIN ADC 等选项
├── sdkconfig.defaults          16MB QIO + 8MB Octal PSRAM + USB-Serial/JTAG console
├── partitions.csv              16MB 分区（ota_0/ota_1 各 3MB + logstore 4MB，支持回滚）
├── platformio.ini              可选 PlatformIO 入口（首推 idf.py）
├── PROTOCOL.md                 UDP/Web/串口命令语法 + $HC... 报文字段表（改协议必读）
├── sdkconfig.local.defaults    台架覆盖（不入库：现场 Wi-Fi 凭据/热点参数）；用 -Overlay local
└── main/
    ├── hc_board.h              全部 GPIO 分配 + 编译期 PSRAM 引脚保护 + 双核任务编号
    ├── hc_types.h              归一化角度工具 (wrap360/wrap180/wrap_half) + hc_nav_t
    ├── hc_cfg.[ch]             NVS 参数（基线、安装零偏、磁偏角、磁铁校准、SA 地址、Wi-Fi 角色/凭据/网络端口）
    ├── hc_bsp.[ch]             LED / BOOT 键 / 船电 ADC / 引脚表运行时自检 / 复位原因
    ├── hc_pps.[ch]             双 1PPS 捕获：MCPWM capture (80 MHz/12.5 ns) 或 GPIO ISR 退路
    ├── hd_proto.[ch]           HD8040D/TAU1201 F1D9 帧 + Fletcher-8 + 0x02 0x57 / 0x01 0x30 解码
    ├── gnss_rx.[ch]            双 UART(8 kB DMA) 解析任务、历元缓存与双天线配对、NMEA GGA/RMC
    ├── imu_mag.[ch]            I2C 扫描 + LSM6DS3TR-C/ISM330DHCX + MMC5983MA (SET/RESET) + BNO085 探测
    ├── solver.[ch]             单差→双差相位、基线约束 mod-1 网格搜索、EKF(航向+陀螺零偏)、噪声统计
    ├── nav_out.[ch]            NMEA2000 (TWAI, PGN 127250/127257/127251 + 地址声明) 与 NMEA0183 (HDT/HDM/ROT)
    ├── hc_cmd.[ch]             与传输无关的命令解释器（UDP / Web / GNSS UART 旁路共用）
    ├── hc_tlm.[ch]             $HCLP1 / $HCLPI / $HCLS / $HCLXB 报文构造（纯函数，可上位机测）
    ├── hc_wifi.[ch]            Wi-Fi 角色运行时切换：STA / 软 AP / 关；事件组 + 定时器退避重连 + AP 站点列表
    ├── hc_udp.[ch]             UDP 遥测推送 + UDP 命令服务器（只做载体，语法在 hc_cmd）
    ├── hc_web.[ch]             Web UI：/ /status.json /cmd?c=（同一个解释器，不能绕过安全门）
    └── app_main.c              启动自检 + 任务拓扑 + 状态打印 + 任务栈高水位
```

任务拓扑（SPEC §5.1）：Core 1 = `gnss1`/`gnss2`(优先级 22) → `imu100`(20) → `solve`(19)；Core 0 = `navout`(12) + 主任务状态打印。

---

## 2. 编译与烧录（实测过的流程）

```bash
idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor        # console 走原生 USB-Serial/JTAG (GPIO19/20)
```

本机（Windows + ESP-IDF v6.1，`IDF_PATH=D:\esp\.espressif\v6.1\esp-idf`，`IDF_TOOLS_PATH=C:\Espressif\tools`）实测可用的调用方式：从 Git Bash 直接跑 `idf.py` 会被 IDF v6.1 判定为 MSys/Mingw 环境而拒绝构建，必须走 PowerShell profile：

```powershell
$env:MSYSTEM=$null; $env:PYTHONUTF8='1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
Set-Location D:\Work\LowPriceCompass\firmware
idf.py -p COM6 flash
```

抓日志（不必开 `idf.py monitor`，脚本会先硬复位再看完整 boot log）：

```bash
"$IDF_TOOLS_PATH/python/v6.1/venv/Scripts/python.exe" host_test/board_monitor.py COM6 25 reset
```

> **⚠️ 换 Flash 必须打的补丁**：本板的 16 MB Flash 是 XMC C 系列，RDID = `20 70 18`。ESP-IDF v6.1 的 bootloader 白名单只允许 `mfid ∈ {0x20,0x27,0x7F…}`，于是启动死循环报 `XMC flash startup fail`。补丁见 `patches/idf-v6.1-xmc-c-flash-rdid-0x70.patch`（改 `components/bootloader_support/bootloader_flash/src/bootloader_flash.c`，把 `mfid 0x70` + `cpid 0x16..0x18` 加入允许列表）。不打这个补丁，板子只会一直复位，看不到任何应用日志。

- 首次上电后串口日志会打印：复位原因、内部堆/PSRAM 容量、完整 GPIO 表（含冲突/保留脚检查）、`hd_selftest`/角度数学自检结果、I2C 电平与扫描表（含 112 个地址的 NACK 计数）、IMU `WHO_AM_I`、`MMC5983MA` 的 `PRODUCT_ID`/模式/控制寄存器 dump、两块 GNSS 的 UART 字节计数 + `MON-VER` + 帧类型直方图 + 逐星 C/N0 表、MCPWM 1PPS 时基与抖动统计、以及每 2 s 一行的状态块。
- `CONFIG_HC_BOOT_LOG_DELAY_MS`（默认 6000 ms）在启动时空等，避免 Windows 重新枚举 USB-CDC 时丢掉 boot log；接了真 1PPS 做时间精度测试时请把它设为 0。
- Wi-Fi 默认关闭（`sdkconfig.defaults`），符合 SPEC §2.3 的 500 mA 电源红线；M5 打开 Wi-Fi 后请务必把发射功率限制到 11–15 dBm。

`Kconfig` 常用项：`HC_BASELINE_MM`（300/500/800/1000，可运行时被 NVS 覆盖）、`HC_USE_MCPWM_CAPTURE`、`HC_HDT_RATE_HZ`、`HC_NMEA0183_BAUD`、`HC_N2K_SRC_ADDR`、`HC_ENABLE_VIN_ADC`/`HC_VIN_ADC_GPIO`、`HC_LOG_SV_TABLE`（逐星相位表，M2 排障用）。

---

## 2.7 OTA：无线升级 + 自动回滚

分区表是双槽（`ota_0`/`ota_1` 各 3 MB）+ `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`。

升级三步，不用拆任何线：

1. 网页底部 `OTA` 选 `hybridcompass.bin` → `upload+reboot`；或
   `curl -X POST --data-binary "@hybridcompass.bin" http://<ip>/ota`
2. 新镜像写入**另一个槽**、设启动位、重启。新镜像状态 = PENDING。
3. 固件在启动自检（任务全部起、总线有货）后调
   `esp_ota_mark_app_valid_cancel_rollback()`，状态转 VALID。

第 3 步没发生（新固件启动即崩、或自检前挂掉），**引导程序下一次复位自动回到旧槽**，
坏槽被标 ABORTED 不再入选。实测：回滚和确认两条路都在真机上验证过。
`status.json` 的 `ota` 字段与 `ID` 命令第三行直接报槽位/PENDING 状态。

上传中断、镜像超大（>3 MB）、非法镜像都不会动当前槽：写入目标是备用槽，
只有 `esp_ota_end()` 校验通过才改启动位。NVS 地址不变，配置零丢失。

注意：**USB 烧录（idf.py flash）始终写 `ota_0` 并可能重置 otadata**，OTA 之后
再用 USB 烧就是手动选槽，不是错误，只是把回滚链断掉——排查时留意。

## 3. 当前完成度（对照 SPEC §6 里程碑）

| 里程碑 | 状态 | 说明 |
|---|---|---|
| **M1** 脚手架 + 外设自检 | ✅ 代码完成 | 引脚表运行时审计、I2C 扫描、IMU `WHO_AM_I` 判定、MMC5983MA 软复位 + SET/RESET、LED/BOOT 键、MCPWM 1PPS 捕获与抖动统计、PSRAM/复位原因打印 |
| **M2** 双路同步采集 | ✅ 代码完成 + **开发板实测打通** | 自动下发 `0x02 0x01` + `0x06 0x01` 开流（并周期重发防止模块掉配置）、按 `t_epoch` 配对（容差 1 ms）、单差/双差相位、**双差相位噪声 σ 实时统计**（M2 验收指标 < 0.02 cycle 直接打印）。实测：每天线 31–42 个载波通道 / 18–25 颗空间车，C/N0 43–48 dB-Hz，`nsat=11~12`、`ndd=10~11`、残差 RMS 0.13–0.16 cyc。开发板（两台独立晶振模块）双差 σ ≈ **0.20 cycle**，含两台钟的不相关抖动；< 0.02 cycle 的验收必须在 PCBA（单 TAU1201 双 RF）上做。 |
| **M3** 短基线测向 | 🟡 算法完成，**尚未固定解** | 基线长度 $L$ 约束的 mod-1 双差搜索（粗 3° + 精 0.2°，同时解航向与纵摇），$L_1/L_5$ 逐通道波长，`0x01 0x30` 的 (El,Az) 视线向量；固定解判据 = 残差 RMS < 0.10 cyc 且优于次小值 3 倍。开发板上一直 `-> float`：双差 σ 0.20 cyc + 台架真实基线与 `HC_BASELINE_MM=500` 不符 ⇒ 搜索约束错。要拿固定解需（一）把 `bl` 改成实测相位中心间距，（二）共钟前端。基线 < 0.10 m 时固件只发诊断、不发航向。 |
| **M4** 九轴融合 + 断星保持 | ✅ 算法完成（磁铁标定需实机） | EKF(航向, 陀螺零偏) + 加计横滚/俯仰 + 倾角补偿磁航向 + 60 s 陀螺保持；长按 BOOT 键触发 3D 椭球（min/max）硬/软铁标定并存 NVS |
| **M5** 航海总线 + Web | 🟡 部分 | NMEA2000 (`PGN 127250/127257/127251` + 简化地址声明) 与 NMEA0183 (`$HEHDT/$HEHDM/$HEROT` + GGA 透传) 已实现；**Wi-Fi Web 配网页尚未实现**（`CONFIG_HC_ENABLE_WIFI` 关闭） |

安全红线（SPEC §5.2）已在代码里硬编码：
1. **不伪造真航向**：`$HEHDT` 与 PGN 127250 `Reference=true` 只在「载波相位固定解」或「已配置合法磁偏角且磁链健康」或「由真实固定解起步的有限陀螺保持」时输出；否则只发 `$HEHDM` / `Reference=magnetic`（见 `nav_out.c`、`solver.c` 的 `nav_publish()`）。
2. **失效静音**：IMU `NaN/Inf`、I2C 读失败、观测/姿态数据超时（`HC_NAV_MAX_AGE_MS` / `HC_GNSS_MAX_AGE_MS`）都会立刻发布 `valid=false`，总线上停止发送陈旧航向，蓝/黄灯随之熄灭或快闪。
3. **角度归一化**：全部滤波走 `wrap180` / `(sin,cos)` 残差，`hc_angles_selftest()` 在开机时自检 359.5°↔0.5° 类跳变。

---

## 4. 上位机（PC）单元测试：已跑通

不烧板子也能验证最核心的算法、协议层、报文与命令语法，`gcc` 直接编译被测 `.c`（桩化 ESP 头文件）。

```bash
host_test/run_host_tests.sh          # 需要任意 gcc / clang（无需 ESP-IDF）
#   1) hd_proto_test   hd_selftest = 0，SPEC §3.2 五条 HEX 指令逐字节比对 OK，SVINFO/rawx 往返 OK，
#                      故意破坏校验位 -> n_ckerr=1 且能重同步；rawx 自动拟合表头长度；
#                      NAV-POSLLH 用**台上采集的真实字节**验经纬度/高程/精度，全零与翻位必须拒收，
#                      然合由它造的 GGA 文本字段逐个对（时间、ddmm.mmmm、半球、MSL/大地水准面差）
#   2) solver_test     4 个真值航向 + 跨 0° + 3 星拒绝 + AR 确认门 + 离群剔除 + EKF + 失效静音
#   3) hc_tlm_test     $HC... 报文：XOR 校验、字段序、被抑制航向必须是 nan、整句丢弃不截断
#   4) hc_cmd_test     命令语法、参数夹取、REINIT 语义（不重启就能重配传感器流）、
#                      Wi-Fi 角色切换（包括句尾 ON 不得覆盖 MODE=）、网络参数 SET/GET、
#                      秘密不回显、回复不越缓冲区、REBOOT 先回 OK 再重启
#      + cmd_eval      同一个解释器的 PC REPL：./host_test/build/cmd_eval "WIFI MODE=AP ON"
#   5) tlm_roundtrip_test.py  hc_tlm.c 吐出的字节喂给 udp_tool.py 的分包/校验/渲染 -> 两边必须一致
#   0) src_hygiene.py  字节级健庆检查：NUL、字符串里的真 CR/LF、未闭合的 /*、注释里套 /*
#   最后自动对全部 14 个固件 .c 做 gcc -fsyntax-only 类型扇扫，再把网络相关 5 个源文件
#   在 CONFIG_HC_ENABLE_WIFI=n 下再扫-pas（#else 分支自己也会带 bug）（SKIP_SYNTAX=1 可跳过）
#   （host_test/esp_stub/ 是极简桩头，不参与固件构建）
```

上板后的网络自检（不靠人工看日志）：

```bash
python host_test/net_check.py <设备IP> 8
#   命令服务（ID/IP/非法命令/非法键）、SET/GET 往返与越界拒绍、
#   遥测：每句 XOR + 字段布局、四种报文齐全、卫星分组能重组回完整星空、序号递增，
#   Web：/、/status.json（键齐全、IP 自一致、与 UDP 航向一致、漏斗数组）、/cmd?c=、404
```

实测结果（0 failure）：

| 用例 | 真值航向 | 解算 | 误差 | 残差 RMS | 固定解 |
|---|---:|---:|---:|---:|---|
| 1 | 123.4° | 123.40° | 0.000° | 0.0117 cyc | FIX（次小值 0.2180 cyc @ 87°） |
| 2 | 359.7° | 359.80° | 0.100° | 0.0084 cyc | FIX |
| 3 | 0.4°（跨 0°） | 0.40° | 0.000° | 0.0093 cyc | FIX |
| 4 | 271.0° | 270.60° | 0.400° | 0.0149 cyc | FIX |
| 5 | 仅 3 星 | — | — | — | 正确拒绝（FLOAT，转 EKF 保持） |

- 40 历元后 EKF 航向误差 0.084°；双差相位噪声 σ = 0.0041 cycle（与注入的 0.005 cycle/接收机一致）。
- 注入 `NaN` 加速度后 `valid` 立即翻假（失效静音验证）。
- 另外：全部 14 个 `.c` 已用同一套桩头通过 `gcc -Wall -Wextra -fsyntax-only` 类型检查（网络文件另加一
  遍 `CONFIG_HC_ENABLE_WIFI=n`）；所用 ESP-IDF API 签名（I2C master / UART / TWAI / MCPWM capture /
  ADC oneshot / NVS / Wi-Fi / http_server）逐一对照官方头文件核实过，并且已经用 **ESP-IDF v6.1 真机
  `idf.py build` + 烧录**通过（v6 的 TWAI/MCPWM/Wi-Fi 少量签名差异已做兼容处理）。

---

## 5. ⚠️ 两处必须现场确认的疑点

### 5.1 硬件勘误：`VIN_ADC` 不能在 GPIO38
`FIRMWARE_SPEC.md` §2.2 与 `HARDWARE_CHANGES.md` 把船电分压点写成 `GPIO38 (ADC1_CH7)`，但 **ESP32-S3 的 GPIO38 没有任何 ADC 功能**（官方 `soc/esp32s3/include/soc/adc_channel.h`：ADC1 = GPIO1…GPIO10 = CH0…CH9，ADC2 = GPIO11…GPIO20；且 ADC2 在 Wi-Fi 开启时不可用）。`GPIO38` 只是普通 GPIO / Touch6。

- 真正对应 `ADC1_CH7` 的引脚是 **GPIO8**，与原理图命名只差一步。
- 固件处理：`CONFIG_HC_VIN_ADC_GPIO` 默认 **8**，并在启动时校验；若填了非 ADC1 引脚会打印明确错误并禁用遥测（不影响航向输出）。
- 开发板阶段 `VIN` 未接 → `CONFIG_HC_ENABLE_VIN_ADC=n`（已写进 `sdkconfig.defaults`），日志显示 `VIN telemetry disabled`；接上船电后改回 `y`。
- 建议改版：把分压点从 GPIO38 挪到 **GPIO8**（或任一 GPIO3–GPIO10，注意 GPIO1/2 是状态灯）。

### 5.2 `MMC5983MA` 寄存器与量程（按 Rev-A datasheet + SparkFun 参考驱动校正）

权威来源：`../datasheet/IMU_model/19921-09102019_MMC5983MA_Datasheet_Rev_A.pdf` 与
`../datasheet/IMU_model/Arduino Libraries/SparkFun_MMC5983MA_Magnetometer_Arduino_Library`。
datasheet 中控制寄存器名为 “Internal control 0/1/2/3”，**地址依次 `0x09/0x0A/0x0B/0x0C`**：

| 地址 | 名称 | 关键位 |
|---|---|---|
| `0x00…0x06` | X/Y/Z OUT + `XYZ_OUT_2` | 18 bit 无符号大端，三个轴的最低 2 bit 打包在 `0x06` |
| `0x07` | `T_OUT` | 温度，无符号，`-75…125 °C`，`0.8 °C/LSB`（0 = −75 °C） |
| `0x08` | `STATUS` | bit0 `Meas_M_Done`，bit1 `Meas_T_Done`，bit4 `OTP_Read_Done` |
| `0x09` | `CTR0` | bit3 **SET**，bit4 **RESET**，bit5 **AUTO_SR_EN**，bit1 `TM_T`（温度测量使能），bit6 `OTP_READ` |
| `0x0A` | `CTR1` | bit7 `SW_RST`（写 1 后需 **10 ms** 上电时间），bit4 `YZ_INHIBIT`，bit2 `X_INHIBIT`，bits1:0 `BW` |
| `0x0B` | `CTR2` | bit7 `EN_PRD_SET`，bits6:4 `PRD_SET`，bit3 `CMM_EN`，bits2:0 `CM_FREQ` |
| `0x2F` | `PRODUCT_ID` | = `0x30`（实测确认，不是 MMC5603 / “Ninja” 兼容片） |

关键量程与配置事实（已写入 `imu_mag.c` 顶部注释）：

- 满量程 **±8 G**；18 bit 模式灵敏度 **16384 counts/G**（LSB = `0.0610 µT`，手册写 `0.0625 mG/LSB`）；
  零场输出 **131072 counts**。（16 bit 模式对应 4096 counts/G / 32768 counts。）
- `BW[1:0]` 带宽档：`00`=50 Hz / 0.4 mG rms（噪声最低），`01`=100 Hz / 0.6 mG，`10`=225 Hz / 0.8 mG，
  `11`=580 Hz / 1.2 mG。固件取 **`BW=01`**（与 100 Hz 输出率匹配，噪声次低）。
- `CM_FREQ=101` → 连续测量 100 Hz（该频率表以 `BW=00` 为基准）。
- **周期 SET 由芯片自己完成**：需 `EN_PRD_SET` + `PRD_SET` + `AUTO_SR_EN` + `CMM_EN` 同时置位；
  `PRD_SET=011` → 每 100 次测量（100 Hz 下 = 1 s）自动 SET 一次。比 MCU 手动脉冲可靠（抑制零场温漂），
  固件另外保留 5 min 一次的手动 SET/RESET（怀疑被强磁暴露时使用）。
- 早期代码的错误已改正：SET/RESET 曾写在 `0x0B`（正确是 `0x09` bit3/bit4）；带宽曾写 `0x0A=0x02`
  （那其实是 225 Hz 档）；`MMC_LSB_UT` 曾取 `0.00305`（正确 `100/16384 = 0.00610 µT/count`）。
- 实测：`T_OUT` 必须先使能 `TM_T`，否则恒读 0（会显示 −75 °C）；修正后 `T = 31.4 °C` ✓；
  静置 |B| 抖动仅 ±0.1 µT。
- ⚠️ **静置 |B| = 142 µT**（X≈+0.5，Y≈+115，Z≈+83 µT），而武汉地磁总量约 49–52 µT、
  竖直分量约 30 µT ⇒ 开发板旁存在 **2–3 倍局部磁场**（钢桌、开发板 DC-DC/LDO、USB 线、磁吸底座）。
  后果：场强合理性保护（`0.25×…3×` nominal）会把磁链判无效，硬铁误差也变大。
  做法：把模块拿离开发板/钢面 ≥10–20 cm，目标 |B| 落到 45–60 µT，再做 BOOT 长持标定
  （标定同时会把 nominal 场强写入 NVS，保护阈值随即可用）。
### 5.3 另外几项尚未实现（不影响 M1–M4）
- `BNO085` 只做了地址探测 + `GPIO15` 复位脚配置，SH-2/SHTP 四元数驱动属 M4 备选路径。
- NMEA0183 的 RX（`GPIO39`）已接命令解释器（§6.7）；风速/计程仪转发属 M5。

---

## 6. 板级 bring-up 实测记录（COM6 = 原生 USB-Serial/JTAG）

下列结论是在实物板上跑通 `idf.py -p COM6 flash` 后、从 boot log 直接读到的：

| 填目 | 实测结果 |
|---|---|
| 芯片 / Flash / PSRAM | ESP32-S3 QFN56 r0.2；16 MB Flash（XMC C 系列，RDID `20 70 18`，需 §2 的补丁）；8 MB Octal PSRAM 正常开启；MAC `7c:df:81:34:8d:bd` |
| 启动 | 无复位循环，`app` 任务正常跑，`heap internal ~135 KB / PSRAM 8 MB` |
| GPIO 审计 | 无重复、无禁用脚（GPIO35/36/37 已强制拦截） |
| 协议自检 | `hd_selftest = 0`，`angle selftest OK` |
| IMU | ✅ `ISM330DHCX @0x6B`，`WHO_AM_I = 0x6B`，已配为 104 Hz / ±4 g / ±2000 dps |
| 磁力计 | ✅ `MMC5983MA @0x30`，`PRODUCT_ID = 0x30`，连续 100 Hz + 自动 SET/RESET，静置 |B| ≈ 61 µT（±10 counts 抖动） |
| GNSS 串口 | ✅ 两块都是 `MON-VER: 3.1509.dcaae6 HD8040D.00523ee4`，能回 ACK、能持续发 `F1D9` 帧（RX 字节计数持续上涨，无 framing/parity 错误） |
| GNSS 观测量 | ❌ 绝大多数历元 `0 channels tracked / 0 SVINFO / best C/N0 0`；曾瞬时出现过 `1 raw-ch / 3 sv / C/N0 40 dB-Hz` |
| 1PPS | 按设计未接线，因此 `edges=0`；MCPWM 时基已为 80 MHz / 12.5 ns |
| CAN / NMEA0183 | `TWAI up @250 kbit/s SA=4`，`N2K tx=1 err=0`（地址声明已发）；NMEA0183 4800 bps 已开 |
| 导航输出 | 按安全策略抑制：`NAV: ... src=NONE [OUTPUT SUPPRESSED]`，`0183 tx=0` ✓ 正确行为 |

### 6.1 GNSS “能通信但没有观测量”的排查顺序
固件已经把区分“串口链路问题”和“RF/天线问题”的证据全部打出来：

1. `gnss#N: bytes=+xxxx (+yyy/s)` 持续上涨 且 `wire: f1 d9 ...` → **串口/电平/波特率正常**（115200 下若有波特率错会立刻看到 `framing/parity errors`）。
2. `framed: 0x02 0x57 rawx len=... xN | 0x01 0x01 NMEA xM` → 模块在发原始帧，**但无 `0x01 0x30 NAV-SVINFO`**（除非开 `HC_LOG_SV_TABLE` 的逐星表里有星）。
3. `0 channels tracked (antenna/RF?)` → 模块自己报 0 跟踪通道。结合已下发的 `0x02 0x01` / `0x06 0x01` 都得到 ACK，结论指向 RF 侧：
   - 有源天线供电：`TAU1201` 需 `DC BLOCK`（馈电由接收机提供），`UM982` 那路才是 `DC PASS`——接反/短路会直接没星；检查天线馈电电压与 SMA 是否拧到位。
   - 首次冷启动在室内几乎不可能跟踪；拿到室外开阔处，看 `SVINFO` 星数从 0 逐分钟增加属正常。
   - 如果一直 `0 channels`：用 `../hardware/scripts/tau1201_phase_monitor.py` 直连接收机串口交叉验证，确认不是固件配置指令被模块忽略。
4. `rawx len=94 / len=46` 的短帧：本固件按 “头部自适应”处理（不会把短帧误判为校验错误），说明该模块的 rawx 载荷比 SPEC 假设的 25 通道短，通道数应从 `len` 反推，已在代码里兼容。

### 6.2 九轴 “时好时坏”的排查顺序（重要）
真机上出现过：某几次开机完整找到 `0x30 + 0x6B`，某几次 `0 devices (NACKs=112)`，甚至出现过 `0x12 + 0x4E` 这种非法地址 ACK。同时 `SUPPLY:` 读数从稳定的 3.36 V 变成 0.00–22 V 乱跳——这两个现象同时出现，指向**供电/插座而不是软件**：

- 固件已经做了三件事，软件侧能自己恢复的都已兜住：`SENS_RST` 四种驱动模式（拉高 / 真复位脉冲 / 悬空）逐一尝试 + 最多 4 次扫描重试 + 若开机没找到则每 5 s 重新探测（模块后上电也能自动上线）。
- 硬件侧请确认：
  1. `3V3_SENS` 在传感器上电时实测电压（不要只看 MCU 的 3V3）；
  2. 九轴子板/排线/焊点（异常 ACK 地址往往是子板处于半供电或闩锁状态）；
  3. **`SENS_RST` (GPIO15) 必须接线**：用户确认本板未接 GPIO15。若该脚就是各芯片的 RESET，悬空会让 LSM6DS3TR-C/ISM330DHCX/MMC5983MA 停在复位里——请接 GPIO15 或在子板上把 RESET 上拉到 3V3。
  4. `VIN_ADC` 分压输入悬空时读数乱跳属正常现象（未接船电时请关掉 `HC_ENABLE_VIN_ADC` 或接上 VIN）。

---

## 6.5 开发板阶段（PCBA 未焊接）——当前实际接线与预期日志

现在的硬件状态：**只接了电源和 I2C**，用的是现成模块
`SparkFun 9DoF ISM330DHCX + MMC5983MA`（`datasheet/IMU_model/SparkFun_9DoF_ISM330DHCX-MMC5983MA.pdf`）。
该模块**没有 RST 引脚**，`INT` 也没接，`VIN` 未接入，1PPS 未接。固件已按这个现实配置：

```
CONFIG_HC_SENS_RST_GPIO=-1          # 模块无复位脚：GPIO15 完全不碰（PCBA 上它只接 J9.6）
CONFIG_HC_USE_SENSOR_INT_PINS=n     # 只接 4 根线：100 Hz 轮询，不用 INT
CONFIG_HC_I2C_KHZ=400               # 杜长线长了就降到 100
CONFIG_HC_ENABLE_VIN_ADC=n          # VIN 未接，不读浮空 ADC
CONFIG_HC_MAG_DECLINATION_TENTHS=-30 # 磁偏角 -3.0°（0 = 未设置，会压制 HDT）
```

（以上已写入 `sdkconfig.defaults`；改这些值后需要 `idf.py reconfigure`，否则 `sdkconfig.h` 不会更新。）

接线（模块 ←→ ESP32-S3）：`VCC→3V3`、`GND→GND`、`SDA→GPIO4`、`SCL→GPIO5`。
模块自身带上拉，固件也打开了内部上拉；总线空闲必须 `SDA=1 SCL=1`。

预期日志（当前实测）：

```
sens: sensor RESET pin unused (HC_SENS_RST_GPIO=-1): the 9-axis module has no RST, ...
sens: I2C idle levels: SDA(GPIO4)=1  SCL(GPIO5)=1  (both must be 1, bus @400 kHz)
sens: I2C device ACK at 0x30
sens: I2C device ACK at 0x6B
sens: mag first sample (uT, mid-scale removed): X -0.7  Y +90.5  Z +65.0  |B| 111.4
sens: IMU: ISM330DHCX @0x6B who=0x6B | MAG: MMC5983MA | BNO085: no
app:  SENS: IMU ISM330DHCX @0x6B who=0x6B | MAG MMC5983MA |B|=141.8 uT (...) T=31.4 C setreset=1 | read errors imu=0 mag=0
app:  BUSY: N2K tx=1 err=0 | 0183 tx=0 | VIN telemetry disabled
app:  NAV: hdg_true=nan hdg_mag=3.46 rot=+0.214 deg/s roll=-1.7 pitch=+0.1 src=NONE  [OUTPUT SUPPRESSED]
solver: magnetometer refused: NOT CALIBRATED - long-press BOOT to start the 3-D calibration, ...
```

即：**IMU 与磁力计通信、配置、读数全部正常**（姿态 roll/pitch/rot 已在算），航向仍被压制，
原因由固件直接给出：**磁力计未标定**（SPEC §5.2 安全模型：未标定的磁力计不允许作为航向源）。

本阶段解锁磁航向的步骤：

1. 把模块离开发板和钢面 ≥10–20 cm（先看 `SENS:` 行 |B| 是否落到 45–60 µT 附近）。
2. **长按 BOOT(GPIO0) 3 s** 启动 3-D 椭球标定 → 日志 `3-D magnetometer calibration started`；
   每 500 样本打印一次 `mag cal: n=... span=(...)`。
3. 缓慢做全姿态回转（滚转、俯仰、艏向各转满）≥60 s。
4. 再**长按 BOOT** 结束 → 日志 `calibration stored: off=(...) scale=(...) |M|=... uT`，写入 NVS。
5. 此后 `NAV:` 应变为 `src=MAG`，`$HEHDM`/PGN 127250 开始输出（`$HEHDT`/Reference=true 需
   `CONFIG_HC_MAG_DECLINATION_TENTHS != 0`，已在 `sdkconfig.defaults` 设为 -30）。

若 `SENS:` 显示 |B| 落在 `0.25×…3× nominal` 之外，日志会给出
`magnetometer refused: |B|=... outside ... uT (nominal ...)`，说明现场有铁磁/电流干扰，
不是传感器故障。

### 6.5.1 开发板阶段能看到的 GNSS 实际成果（2026-07-27 实测）

接好 GNSS1/GNSS2 串口（TX9/RX10、TX12/RX13）+ 两根天线到开阔天，日志应变成：

| 日志行 | 实测值 | 含义 |
|---|---|---|
| `GNSS: a1 rx=… raw=36 … drop=0` | `raw` 持续递增 | rawx 已解析（`drop=0` 确认没有整帧被丢） |
| `ANT0 rawx layout: header=540 B stride=48 B N=35 sane=35/35` | `sane=N/N` | 布局自动拟合成立 |
| `TRACK: a1 34 raw-ch / 23 sv \| a2 38 raw-ch / 25 sv \| best C/N0 47 / 43 dB-Hz` | 非零且稳定 | 载波通道与空间车集合都到位 |
| `SOLVE: nsat=9 ndd=8 rms=0.0589 cyc (2nd 0.1266 @ 81 deg) -> float` | `nsat>0` | 两颗模块的通道已按 (sv,sig) 互相匹配、双差成立 |
| `DD groups (5): \| GPS-L1CA x2 0.013 cyc \| BDS-B1I x3 …` | 每星座/信号一组 | 双差只在组内形成（跨信号不配对）；`x N` 是该组成员数 |
| `sigma_dd 0.0333 cyc over 77 deltas` | 空基线目标 <0.020 | **双差**的历元间噪声（按 (星,信号) 对齐，参考星换了就跳过）。旧 statistic 取单差之差，量的是两台晶振的钟漂 |
| `channel pairing: 32 matched \| 2 only in a1 (sv 31..34) \| no look angle: 0` | 两侧 only 尽量小 | 按 `(hd_sv_key, 信号组)` 配对的通道数；未匹配通道的 sv 范围是判断"编号约定不一致"还是"那台没跟踪"的唯一证据 |
| `MAG SET/RESET: field … \| bridge offset …` | \|O\| 小、\|B\| 接近 45 uT | `field` 随桥极性反转=真磁场；`bridge` 不反转=芯片零场偏置（已自动扣除） |
| `BUSY: … stack free imu=2416 solve=5412 nav=3304 words` | 不递减 | 任务栈余量（FreeRTOS 高水位） |

**踩过的三个坑（都是固件/文档错误，不是硬件）**：

1. `HD_MAX_PAYLOAD=2048` 偏小 ⇒ 这台固件的 rawx 帧长 `549~2308 B`，超长的整帧按长度错误丢弃，表面上看就是
 “有字节数但没有 rawx”。现提到 `4096`，并在状态行加 `drop=`、`no usable raw epochs` 行加 `framed-too-big=`。
2. rawx **头部长度可变（492~540 B）**，SPEC 写的 `260 + N×48` 不成立（步长 48 B 是对的）；
   `t_epoch` 也不是整秒而是 `0.1 s` 网格（但两颗模块逐位相同，配对仍可用）。详见 SPEC §3 更正表。
3. 通道/卫星上限提到 64 后，`hc_epoch_t` 约 `5 kB`，**放在任务栈上直接打穿 main 任务栈**（4 次 `Guru Meditation`）。
   现已改为 `static`，并把 solve 任务栈提到 8192 words，状态行打印栈高水位。

**双差噪声 0.196 cycle 的解释**：开发板阶段是**两台独立模块、各自晶振**，双差里含两颗钟的差（互不相关），
0.2 cycle（≈ 3.8 cm @L1）是这类台架的正常量级；PCBA 上单个 TAU1201 双 RF 口共时采样时应显著降低。
这就是 SPEC §11 要求量化的东西，不要拿开发板数字去判断 RTK 能否固定。

**短基线保护**：`HC_BASELINE_MM`（或 NVS `bl`）低于 `0.10 m` 时，固件仍打印 `SOLVE` / `DD noise` 统计，
但 **不发布航向**——这么短的基线无法定义航向，误用会把假航向当固定解输出。日志：
`carrier-phase fix valid but baseline is only 0.050 m - heading NOT published …` ⇒ 把 `bl` 改成真实相位中心间距。

### 6.5.2 阳台 / 开发板上的“对准”流程（实测 730 mm 基线）

把基线长度填成实测值（`CONFIG_HC_BASELINE_MM=730`）后，第一次拿到真固定解：

```
I solver: baseline FIXED: heading 211.00 deg  pitch  1.32 deg  rms 0.0421 cyc
                      (11 sats, 9 DD; 2nd minimum 0.1348 cyc @ 134 deg)
I app:    SOLVE: … | ch funnel: 36 raw -> 21 snr/lock -> 18 paired -> 11 look-angle -> 11 above mask
                     -> 10 inlier(s) after residual rejection (1 dropped), worst residual 0.148 cyc
I app:    ALIGN: GNSS baseline  211.00 deg true (accepted fix) | compass  283.79 deg mag
                     =  280.79 deg true (dec -3.0) | GNSS - compass = -69.8 deg
W solver: board/baseline misalignment: phase pitch +1.3 deg vs IMU board pitch +2.7 deg
                     => set CONFIG_HC_MOUNT_PITCH_TENTHS=… (NVS 'mpoff'=…)
```

对准时只看 `ALIGN:` 一行：它把两路航向换算到**同一个真北坐标系**并给出差值。

艏向为 `nan` 时先看这两行，别去猜算法：

```
I app:    PAIR: a1 t=56980.100 ch=34 age=0 ms | a2 t=56977.900 ch=35 age=5 ms
                    | dt=+2200.0 ms -> receivers on different epochs (0 paired / 1090 refused)
I app:    TIME: nav time a1 434660.000 s  a2 434660.000 s  agree to +0.000 s
                    | rawx epochs +2.200 s apart  -> rawx epoch base is per-receiver:
                    wire the 1PPS lines (GPIO11/14) or both receivers must be time-synced
```

- `PAIR:` = 两台接收机的观测到底有没有配成一对，以及**被哪一道门挡掉**（无 rawx / 历元过期 / 历元不同）。
- `TIME:` = 两台接收机的**导航时间**（POSLLH iTOW）与**载波相位历元**（rawx t_epoch）分别是否一致。
  实测过一组决定性的数：nav time 差 `0.000 s`，rawx 历元差 `+2.200 s` ⇒ 定位时间是同步的，
  但 rawx 的历元基准是**各自上电自由计时**。两路相位不是同一瞬间取的，双差在物理上无效，
  任何"按到达顺序配对"的做法都等于把相隔 2 s 的观测相减。这条只能接 1PPS 解决（见 §1.7 SPEC 红线）。
- 之前"能解算"其实是巧合：两台模块同时上电时两个自由基准恰好对齐。单独重启一台就会整条链路失效，
  以前只能靠猜，现在 `PAIR:`/`TIME:` 直接说。

| 配置项 | 单位 | 怎么定 |
|---|---|---|
| `CONFIG_HC_BASELINE_MM` / NVS `bl` | mm | 两天线相位中心实测距离（**必须**，否则 mod-1 约束是错的） |
| `CONFIG_HC_HEADING_OFFSET_TENTHS` / NVS `hofs` | 0.1° | `ALIGN` 差值里属于**安装艏向**的部分（以前只能写 NVS，现在 Kconfig 可设） |
| `CONFIG_HC_MOUNT_PITCH_TENTHS` / `HC_MOUNT_ROLL_TENTHS` / NVS `mpoff` / `mroff` | 0.1° | `board/baseline misalignment` 行直接给出建议值（IMU 板与基线平面不共面） |
| `CONFIG_HC_MAG_YAW_TENTHS` / NVS `myaw` | 0.1° | **磁罗经 X 轴与基准方向的夹角**：`ALIGN` 差值就是它（模块没跟基线同向时用它，或直接把模块转过去） |

三必须记住的事：

1. **未校准时磁侧不可信**（`MAGHDG: … (NOT CALIBRATED)`，当时 |B|=164 µT，而武汉地磁 ~50 µT）。
   对准以 GNSS 固定解为基准，最后再长按 BOOT 做磁校准。磁倾角 ~58° ⇒ `tan ≈ 1.6`：
   15° 的安装倾斜会换来 ~24° 的磁航向误差，这是物理，不是传感器故障。
2. **用 pitch 一致性判断固定解可不可信**：`baseline FIXED … pitch` 要接近 `NAV:` 里的 IMU `pitch`
   （上例 +1.3° vs +2.7° ✅；伪解往往给 −11°/+14°）。AR 确认门也在报：
   `AR candidate … awaiting the next epoch to confirm`。
3. **遮挡情看 `sky table`**（`CONFIG_HC_LOG_SV_TABLE=y` 逐星打 `El/Az/C/N0/PR`）：当时 22 颗、
   El 21°–86°（中位 50°）、没有 El < 20° 的星；`0x01 0x30` 的 Az 是**机体系**方位（±180），
   加上基线航向才是真方位——当时空区在真方位 ~129°→309°（南–西南–西）。

### 6.5.3 为了在噪声台架上拿到固定解所做的算法改动

| 改动 | 理由 | 实测效果 |
|---|---|---|
| `DD_MIN_SNR 30 → 24 dB-Hz` | 24 dB-Hz 在 1 Hz 环宽下载波相位噪声仍 < 0.05 cyc，30 是在白白丢星 | `paired` 11 → 18，`nsat` 7–8 → 11 |
| 残差剔除：`OUTLIER_CYCLES=0.20`，最多剔 1/3，**且只在第一遍 rms < 0.10 cyc 时才启用** | 一颗周跳就同时毁掉残差与判据比；但在错误极小值处残差近似均匀分布，盲目剔星会越剔越错 | 残差 0.046–0.065 → **0.026–0.042 cyc**，固定解从 40 历元 1 次变成可重复 |
| AR 确认门：`FIX_CONFIRM_DEG=15`，5 s 内需重现 | 侥幸单历元不能把航向甩几十度 | 主机测试覆盖“单历元拒绝 / 重现后接受” |
| 通道漏斗 `ch funnel:`、`worst residual`、`n_inlier/n_outlier`、`ALIGN:`、`MAGHDG:` | 之前低 `nsat`、艏向对不上只能猜 | 一眼看出丢在 SNR、配对还是缺视角；两路航向直接可比 |

回归测试在 `host_test/solver_test.c`：每例两历元（AR 确认）、`gate:` 用例（跳变必须被挡）、
`outlier:` 用例（注入 0.34 cyc 周跳后航向仍在 0.6° 内且 `dropped>=1`）。

### 6.5.4 I2C 偶发“传感器消失”的自动处理

开发板+杜长线阶段出现过 `SDA=0`（总线被拽死）与 `0x12/0x4E/0x74` 这类幽灵地址 ACK：

- **总线被拉死**（从机在半途掉电/复位后会一直拉着 SDA）：`hc_i2c_scan()` 发现无人应答时会自动调用
  `i2c_master_bus_reset()`（9 个时钟 + STOP）并重扫一次；日志 `bus levels SDA=0 SCL=1: trying 9-clock recovery + STOP`。
- **幽灵 ACK**：扫描要求同一地址**连续两次 ACK** 才算存在，抖动边缘造成的假地址被丢弃并打
  `N unstable ACKs suppressed - the bus edges are marginal`；此时建议 `CONFIG_HC_I2C_KHZ=100`。
- **开机没找到**：传感器任务每 5 s 自动重新探测，模块后上电/重新插好会自动上线
  （日志 `9-axis chain came up on a later probe (...) - magnetic fallback enabled`）。

## 6.6 联网配置 / 调试通道（Web UI + UDP；角色不用重编译）

完整语法与报文字段表在 **[PROTOCOL.md](PROTOCOL.md)** §二/§三/§六；这里只记开发板上跑通的用法与陷阱。

编译期只需要把射频驱动编进来（`CONFIG_HC_ENABLE_WIFI=y`，当前默认构建已经编入），
**角色默认 OFF**；角色、SSID、AP 名/密码/信道、最大发射功率都是运行时参数，改完存 NVS：

```text
WIFI MODE=STA SSID=LivensOffice2 PASS=xxxx            # 加入路由器（DHCP），日志里会打 IP
WIFI MODE=AP  APSSID=HCbench APPASS=bench1234 APCH=6   # 设备自建网络，固定 192.168.4.1

免 USB 调试（v0.5 起）：设备宣告 **http://hybridcompass-XXXX.local/**（mDNS，
  后缀 = Wi-Fi MAC 后两字节，多台设备天然不冲突；`NAME 艉机` 设人类可读名，
  `NAME stern HOST=stern` 可钉死标签为 http://stern.local/；`NAME` 查看，
  `discover.py` 一条命令列出全网所有设备的 NAME/MAC/IP/航向。
`_http._tcp`）；网页有 20 Hz 指南针、诊断区、命令框、日志 follow 面板；
`GET /log?since=N` / `LOG` 读 16 kB RAM 日志环（含开机 banner）。
热点拦 mDNS 组播或本机代理劫持 .local 时，退回 status.json 里报的 IP。
WIFI MODE=OFF                                          # 关射频（RF 干净测量 / 功耗红线）
IP                                                     # 角色、实际在跑的角色、IP/掩码/网关/MAC/信道/RSSI/AP 站点
```

| 位置 | 默认 | 说明 |
|---|---|---|
| `CONFIG_HC_ENABLE_WIFI` | **y**（角色仍为 OFF） | 发射突发 480–560 mA（SPEC §2.3 功耗红线），所以默认不武装 |
| 控制台 REPL | `CONFIG_HC_CMD_ENABLE_CONSOLE=y` | 在日志那个口（开发板上是 S3 原生 USB-Serial/JTAG，`COM6`）敲 `IP`/`WIFI MODE=…`，回复直接打回来；**不依赖网络**，设备卡在 AP 角色时这是唯一把手 |
| UDP 遥测推送 | 端口 `18100`，5 Hz | `TLM ON` + 目标；AP 角色不设目标时自动推给第一个连入的站点 |
| UDP 命令服务 | 端口 `18101` | 回复回发送方源端口；`SET/GET/CAL/SV/IMU/SENS/NET/IP/REINIT/TLM/WIFI` 全不用重烧 |
| Web UI | 端口 `80` | `/` 单页（发布艏向、**原始角度（每传感器一行）**、解算质量、姿态、卫星表、命令框），`/status.json`，`/cmd?c=` |
| GNSS UART 命令旁路 | 默认 n | 在 GNSS1/2 的 RX 线上发 `$STAT\r` 即可（先要求首字符 `$`，故不会误触接收机配置） |

```bash
# 台架覆盖文件：模板入库，真文件不入库（里面有现场 Wi-Fi 密码）
cp sdkconfig.local.defaults.example sdkconfig.local.defaults   # 然后填 SSID/密码
powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action flash -Port COM6 -Overlay local
# PC 端
python host_test/net_check.py <设备IP> 8      # 一次自检：命令服务/遥测/卫星分组/Web/JSON 一致性
python host_test/udp_tool.py listen            # 收遥测（校 XOR）
python host_test/udp_tool.py cmd  <ip> STAT    # 发一条命令
python host_test/udp_tool.py sky  <ip>         # 只看卫星几何 + 导航行
python host_test/serial_cmd.py COM6 "IP" "NET"  # 不插网线也能配网络（控台 REPL）
python host_test/0183_listen.py --baud=38400 COM5 9 "STAT"  # 听 0183 口（含 GGA）并在那个口上发命令
./host_test/build/cmd_eval "WIFI MODE=AP ON"   # 不接设备也能试命令文法（run_host_tests.sh 会造）
python host_test/web_page_check.py            # 把 hc_web.c 里 PAGE[] 原样抽出来，用 node 渲染，
                                             # 断言每个面板真被填上（JSON 改键名会在这里报错）
```

实测（2026-12-03，双 USB 供电）：STA 模式下 `net_check.py` 全项通过（命令服务、
SET/GET 往返、121 句遥测校和+布局全对、卫星分组重组 78 行、`/status.json` 与 UDP 航向一致）。
AP（热点）模式在 `TXP=40`（10 dBm）下稳定；`TXP=60`（15 dBm）与 `84`（21 dBm）会在射频启动后
~1 ms 内 brown-out 复位——连续 beacon 比突发式 STA 更吃电流，所以软 AP 默认只给 10 dBm。
连续 3 次“射频武装却因 brown-out 复位”会**本次启动不武装射频**（角色保留在 NVS 里，
计数器留在 1，下次启动自动再试；`WIFI ON` 当场恢复），启动日志会写明原因与恢复方法。
**默认角色是 STA**（`sdkconfig.defaults` 与 Kconfig 里都是 `HC_WIFI_BOOT_MODE_STA`）：开机就加入
站点网络，否则 IP / Web / UDP 这三条调试通道根本不存在。软 AP 是“还没配凭据时的备选”，
不是默认；需要 RF 干净时用 `CONFIG_HC_WIFI_BOOT_MODE_OFF`。运行时 `WIFI MODE=…` 会把
Web 服务器一起带上/带下（否则开机角色 OFF、事后武装的设备有 IP 但 `http://…` 连不上）。

五个踩过的坑（已修，改动时不要退回去）：

- **改了 `main/Kconfig.projbuild` 必须 reconfigure**：否则新宏不存在，`#if CONFIG_HC_NEW` 永远为 0，
  功能默默从镜像里消失（不报错、主机钔扫也看不到）。现 `idf.ps1` 自己比较时间戳并自动 reconfigure。
- **覆盖配置必须追加**：只传 `-D SDKCONFIG_DEFAULTS=sdkconfig.local.defaults` 会丢掉 16 MB flash
  与分区表（造出 2 MB 镜像）；PowerShell 传 `"a;b"` 还会被剔成语法错误。现方案：`idf.ps1` 把
  `sdkconfig.defaults;sdkconfig.local.defaults` 作为**单个** cmake 参数传入。
- **改了 defaults 文件必须删掉生成的 `sdkconfig.<overlay>`**：`SDKCONFIG_DEFAULTS` 只填充缺失项，
  不会覆盖已有项；不删就会拿到上一次的角色/功率/分区设置（实测被坑过一次）。
- **`WIFI MODE=` 比句尾 `ON` 优先**：`ON` 曾经把角色打回上一个角色还回答 `OK`。
- **`hc_cmd.c` 里不能用 C 注释举例子**：写 `/* SET L=730 */` 会提前终止（`*/`）。

## 6.7 NMEA0183（RS-422）口：命令入口 + 经纬度输出（实测）

接线（开发板阶段，裸 TTL）：`GPIO40`(TX) → 适配器 `RXD`，`GPIO39`(RX) ← 适配器 `TXD`，共地。
PCBA 上这两个脚已经接 `SP490EEN`，**不要**把 TTL 直接接 A/B 差分端子。

```bash
python host_test/0183_listen.py COM5 9 "STAT"            # 4800（默认）
python host_test/0183_listen.py --baud=38400 COM5 9 "STAT"
```

两件事在这个口上已经实测通：

1. **命令（双向）**：`CONFIG_HC_CMD_ENABLE_0183=y`（台架 overlay 默认开，出厂默认关）后，
   凡是 `hc_cmd_looks_like_command()` 认得的动词开头的行，都送同一个 `hc_cmd_exec()`，
   回复从同一个口发回。`COM5` 发 `STAT` → 收到 10 行 `STAT ...`，`STAT bus` 里 `rx=6 cmd=1`。
   正常的 NMEA 输入（`$GNGGA,...`）不会被误当命令，别人的 0183 数据流不会意外改配置。
   `cmd` 与导航输出 `tx` 分开计数（命令回复不是航行数据）。
2. **经纬度**：`$GNGGA` 每秒一句，坐标来自接收机自己的二进制定位（下面）。位置不受航向安全门
   约束（经纬度不是航向），但“无定位就不发 GGA”仍成立——陈旧坐标比缺失更坏。

### 6.7.1 为什么经纬度从二进制拿，而不是让接收机发 NMEA

用户要求：“能从二进制拿就从二进制拿”，而实测结果也只允许这条路：

- 这台 HD8040D（固件 `3.1509.dcaae6`，由 `MON-VER` 读到）**对所有 `CFG-MSG` class `0x0E`（NMEA）
  一律 ACK-NAK**；`01/07`（NAV-PVT）也被 NAK。所以“把接收机 NMEA 透传出去”这个方案在这批固件上不存在。
- 但它本来就按 1 Hz 输出自己的定位：`01/01`（POSECEF）、`01/02`（**POSLLH**，28 B）、`01/11`、`01/12`、
  `01/21`、`01/22`、`01/30`（SVINFO）、`01/31`、`02/57`（RAWX）、`0A/04`（MON-VER）。
  这个表在设备上用 `STAT msg a1` 看，`HDSEND LIST` 会把结论列出来。
- `01/02` 的字段是 u-blox V3 布局（`iTOW`、`lon`/`lat` 1e-7°、`height`/`hMSL` mm、`hAcc`/`vAcc` mm）。
  **怎么确定是对的**：两副天线解出来都是 `22.70961°N 114.38917°E`、椭球高 130 m、`hAcc` 4–7 m，
  与阳台位置一致；`01/01` 的 ECEF 三轴也自洽。接收机的这套配置只存在 RAM，所以开机时会重发使能帧。
- 解码在 `hd_parse_posllh()`（纯函数，用真实字节做回归测试）：全零（无定位）和越界
  （单 bit 翻转能把纬度推到 210°）一律拒收。
- 出口：日志 `POS: a1 … | a2 …`（含龄期 ms）、`STAT pos a1|a2`、Web 位置行与 `status.json` 的
  `lat/lon/alt/acc/posage`、以及 0183 的 `$GNGGA`。

### 6.7.2 GGA 里什么写、什么故意留空

实测长这样（2026-12-04，阳台）：

```text
$GNGGA,160215.000,2242.5771760,N,11423.3497560,E,1,25,,131.46,M,-1.20,M,,*79
```

- `quality=1`（单点）：这套消息里没有任何字段能证明它是差分或 RTK，所以不敢报 4/5。
- **`HDOP` 留空**：`01/21` 也在 1 Hz 输出，但字节解不出 u-blox DOP 结构（两次采样完全相同）；
  没有可验证的值就不填一个看起来合理的，接收机自己的 `hAcc` 改在 `STAT pos`/Web 里报。
- 时间字段 = `iTOW − 18 s`（2017-01-01 起的 GPS−UTC 跳秒）。这台接收机的 `NAV-UTC`（`01/09`）被 NAK，
  读不到真跳秒，所以它是常量 `HD_GPS_LEAP_MS`；将来多一秒就改这一行（差 1 s 在海上就是几十米）。
- GGA **只在定位刷新时发一次**（1 Hz），不按 HDT 的 10 Hz 复读：同一个坐标每秒贴 10 遍会把航向句
  淹没（实测踩过，`s_gga_new` 就是为此存在）。
- **4800 会饱和**（算术，不是抱怨）：4800 bit/s ≈ 480 B/s，HDT/HDM/ROT@10 Hz + GGA 已经接近上限，
  一条 700 B 的 `STAT` 回复要 1.5–2 s 才排完。`SET BAUD0183=115200` 立即生效（不用重启），测试阶段
  台架就设 115200；出厂默认仍用 4800（海事标准）。
- **配过网络就默认开机 ON**；`WIFI OFF` 只静音本次开机（要持久化写 `WIFI OFF SAVE`）。
  这样为省电/为 RF 干净做的一次关闭不会让设备重启后失去 IP、Web 和 UDP。见 PROTOCOL §6。
- **两台模块的秒脉冲已接 `GPIO11`/`GPIO14`，历元配对用 1PPS 捕获时刻**（不是接收机自己的历元计数）。
  开机后约 8–10 s 两台 `PPS` 才 LOCK，在那之前 `PAIR:` 会一直拒配，这是正常的。判据与判读见 PROTOCOL §4.1.1。
- **网页会分开展示两台模块各自的定位**（`posa`/`posb` + `f2f`）。`f2f` 是两次独立 code 级定位之差，
  **不是基线**：730 mm 基线上实测差 1.9–5 m，所以它只用来确认“两台模块看到的是同一个地方”。
- **但提带宽只能提 0183 这一侧，接收机串口不是瓶颈**：实测 `GNSS bus: a1 4.1 kB/s = 36% of 115200 bps | a2 3.7 kB/s = 32%`
  （115200 8N1 实际只有 baud/10 = 11.5 kB/s），`drop=0 ckerr=0`，还有 ~3 倍余量。而且这台模块**不实现
  CFG-UART**（`HDSEND ANT=1 CLS=06 ID=00` 连 ACK 都不回），波特率无法从固件改；
  `CONFIG_HC_GNSS_BAUD` 只用于匹配“已经用 PC 工具改过”的模块，两侧必须同步。

---

## 7. M2/M3 现场流程速查

1. **零基线噪声自检（SPEC §6 M2）**：两块 `TAU1201` 接同一根有源天线（一分二功分器，注意 `DC PASS→UM982 / DC BLOCK→TAU1201`），上电后看日志行
   `sigma_dd 0.00xx cyc over N deltas`（空基线目标 <0.020 cyc；这一行是**双差**的历元间噪声，不是单差之差）。
   同时看 `PPS: … skew=… ns`（MCPWM 80 MHz 时基下应为个位数 ns 内，反映两路电缆长度差）。
2. **短基线对标（SPEC §6 M3）**：`HC_BASELINE_MM` 填真实基线，按 15° 步进转台，比对 `UM982`。EKF 会在与固定解差 > 10° 时自动重对齐（不会拖 15° 台阶）。
3. **磁校准（SPEC §6 M4）**：远离铁磁/电流体，**长按 BOOT 键 3 s** 开始，缓慢全姿态回转 ≥ 60 s，再长按结束；结果写 NVS 并在 `cfg:` 行回读。
