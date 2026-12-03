# AGENT_STATUS — 给其它 Agent 会话的交接文件

> 本文件是**唯一权威进度快照**。改完固件请更新 §1/§2/§5。
> 最后更新：2026-07-27，工作目录 `firmware/`，分支 `main`。

## 0. 30 秒上手

```bash
# 主机测试（不需要 ESP-IDF，改了 main/*.c 必须跑）
cd firmware && sh host_test/run_host_tests.sh
# 期望最后两行：
#   0 failure(s)
#   syntax sweep over 9 firmware sources: clean
```

```powershell
# 编译 + 烧录（Windows + Git Bash 下直接跑 idf.py 会失败，必须用 PowerShell profile）
$env:MSYSTEM=$null; $env:PYTHONUTF8='1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
Set-Location D:\Work\LowPriceCompass\firmware
idf.py reconfigure; idf.py -p COM6 flash
```

```bash
# 抓串口日志（第三个参数 reset = 先硬复位再抓）
"$IDF_TOOLS_PATH/python/v6.1/venv/Scripts/python.exe" host_test/board_monitor.py COM6 30 reset
```

**改了 `main/Kconfig.projbuild` 之后必须 `idf.py reconfigure`**，否则新 `CONFIG_HC_*` 宏不存在，编译报
`'CONFIG_HC_XXX' undeclared`（已踩过 3 次）。

## 1. 当前状态：能跑、能量到东西

| 子系统 | 状态 | 证据（真实板子日志） |
|---|---|---|
| 启动/烧录 | ✅ | `hybridcompass.bin ~0x49970`，无 `Guru Meditation`，无复位循环 |
| XMC C 系列 flash | ✅ 需补丁 | `patches/idf-v6.1-xmc-c-flash-rdid-0x70.patch`（未打补丁会 `XMC flash startup fail` 死循环） |
| I2C 9 轴 | ✅ | `IMU: ISM330DHCX @0x6B who=0x6B \| MAG: MMC5983MA`，自动扫描/幽灵地址抑制/总线恢复/掉线重探 |
| MMC5983MA | ✅ | `PRODUCT_ID(0x2F)=0x30`，100 Hz 连续 + 芯片级周期 SET，`T=` 介质温度 |
| GNSS 链路 | ✅ | `MON-VER: 3.1509.dcaae6 HD8040D.00523ee4` ×2，`drop=0` |
| rawx 解析 | ✅ | `rawx layout: header=540 B stride=48 B N=35 sane=35/35` |
| 观测量 | ✅ | `TRACK: a1 35 raw-ch / 24 sv \| a2 34 raw-ch / 20 sv \| best C/N0 48 / 43 dB-Hz` |
| 双差 + 固定解 | 🟡 偶发 | `baseline FIXED: heading 211.00 deg pitch 1.32 rms 0.0421 cyc (11 sats, 9 DD; 2nd 0.1348 @ 134 deg)`；受 0.21 cyc DD 噪声限制 |
| 磁链 | ⏸ 未校准 | `magnetometer refused: NOT CALIBRATED`；`MAGHDG: 283.8 deg (NOT CALIBRATED)` |
| 1PPS | ⏸ 未接线 | `PPS: a1 free edges=0`（PCBA 才有） |
| VIN 遥测 | ⏸ 禁用 | 硬件勘误：原理图把 `VIN_ADC` 接 `GPIO38`，S3 上不是 ADC 脚；`CONFIG_HC_ENABLE_VIN_ADC=n` |
| NMEA2000 / NMEA0183 | ✅ 代码 | `N2K tx=1`；输出受安全门控制，无合法源时 `[OUTPUT SUPPRESSED]` |
| Wi-Fi / Web / UDP | ❌ 未实现 | 见 §6 计划 |

**当前实测几何**：两天线实测 **730 mm**（`CONFIG_HC_BASELINE_MM=730`），开发板 + 阳台半遮挡。
GNSS 固定解集中在 **211–213°**，磁（未校准）= 283.8°磁 = 280.8°真 ⇒ 差 **−69°**（= 模块 X 轴安装艏向误差）。

## 2. 踩过的坑（不要再踩）

1. **rawx 帧长不是 `260 + N×48`**。步长 48 B 对，**头部长度可变（实测 492–554 B）**，整帧最大 2308 B。
   ⇒ `HD_MAX_PAYLOAD=4096`；解析用 `hd_rawx_fit()` 反推布局。详见 `FIRMWARE_SPEC.md` §3 更正表。
2. **`HD_MAX_PAYLOAD` 太小时整帧被当长度错误丢弃**，现象是“串口有字节但 `raw=0`”。状态行有 `drop=`，
   告警行有 `framed-too-big=`。
3. **`t_epoch` 不是整秒**，是 0.1 s 网格（629.100 / 967.100 s），但两颗模块逐位相同 ⇒ 配对仍成立。
4. **`hc_epoch_t` ≈ 5 kB，不能放任务栈**（`HC_MAX_CHAN=HC_MAX_SV=64`）。放栈上直接打穿 main 任务栈 ⇒ 4 次
   `Guru Meditation`。`app_main.c` 里两处快照都是 `static`。`BUSY:` 行打印栈高水位。
5. **局部结构体新增字段必须初始化**：`sat_t.bad` 忘记初始化导致随机丢通道，固定解算到错误极小值
   （`host_test` 当场抓到）。
6. **残差剔星不能在错误极小值处做**：错误极小值处 mod-1 残差近似 ±0.5 均匀分布，会剔掉一半好通道、
   越剔越错。⇒ 只在第一遍 `rms < 0.10 cyc` 时才启用（`solver.c` 注释里有推导）。
7. **单历元 AR 侥幸**：加了确认门 `FIX_CONFIRM_DEG=15` / 5 s 内须重现；主机测试有 `gate:` 用例。
8. **`ESP_LOGx` 里 `snprintf` 截断**会 `-Werror=format-truncation`；`hc_epoch_t` 打印格式改动要小心。
9. **Git Bash 里跑 idf.py** 会被 IDF v6.1 拒绝（`MSYSTEM` 非空）。
10. **GPIO35/36/37 绝对禁用**（Octal PSRAM 占用）。`hc_bsp.c` 有运行时引脚审计；开发板阶段
    `CONFIG_HC_SENS_RST_GPIO=-1`（模块没有 RST 脚）、`CONFIG_HC_USE_SENSOR_INT_PINS=n`。

## 3. 代码地图

| 文件 | 责任 |
|---|---|
| `main/hd_proto.c/.h` | `F1 D9` 帧、Fletcher-8、rawx 布局拟合（`hd_rawx_fit`）、`0x01 0x30` 解析 |
| `main/gnss_rx.c/.h` | 双 UART 接收、开流、历元配对、通道/几何快照、诊断（`ch funnel`、`sky table`） |
| `main/solver.c/.h` | EKF(航向,陀螺零偏)、mod-1 基线搜索（`search_best`）、残差剔星、AR 确认门、安全发布 `nav_publish()` |
| `main/imu_mag.c/.h` | LSM6DS3TR-C/ISM330DHCX + MMC5983MA 驱动、I2C 扫描/恢复/重探 |
| `main/hc_cfg.c/.h` | NVS 参数：`bl hofs myaw mroff mpoff dec mogx.. mscx.. magcal` |
| `main/hc_bsp.c/.h` | 引脚审计、LED、BOOT 键、VIN ADC（含勘误处理） |
| `main/hc_pps.c/.h` | 1PPS：MCPWM 捕获（首选）/ GPIO ISR + esp_timer（备用） |
| `main/nav_out.c/.h` | NMEA2000(TWAI) + NMEA0183；真航向安全门 |
| `main/app_main.c` | 任务拓扑、状态日志（`PPS/TRACK/SOLVE/NAV/MAGHDG/ALIGN/SENS/BUSY`）、传感器健康自动重配 |
| `host_test/` | `hd_proto_test.c`、`solver_test.c`、`run_host_tests.sh`、`esp_stub/`（最小 IDF 桩）、`board_monitor.py` |

主机测试覆盖：协议帧/checksum/rawx 布局拟合（含非 SPEC 的 2034 B 帧）、求解器（含 AR 确认门 `gate:`、
周跳剔星 `outlier:`、EKF 40 历元收敛、失效静音）、以及**全部 9 个 `main/*.c` 的 `-fsyntax-only` 扫描**。
新增 `CONFIG_HC_*` 时要同步 `host_test/esp_stub/sdkconfig.h`，否则扫描会失败。

## 4. 关键 Kconfig（`main/Kconfig.projbuild`）

| 项 | 当前值 | 说明 |
|---|---|---|
| `HC_BASELINE_MM` | **730** | 必须是实测相位中心间距；<100 mm 时只发诊断不发航向 |
| `HC_HEADING_OFFSET_TENTHS` | 0 | 基线↔艏向（0.1°），也可 NVS `hofs` |
| `HC_MAG_YAW_TENTHS` | 0 | 磁 X 轴↔基准方向（0.1°），`ALIGN` 行直接给值；NVS `myaw` |
| `HC_MOUNT_ROLL_TENTHS` / `HC_MOUNT_PITCH_TENTHS` | 0 | IMU 板与基线平面的安装角；`board/baseline misalignment` 行给值 |
| `HC_MAG_DECLINATION_TENTHS` | -30 | 武汉 ≈ −3.0°；不设则真航向永久静音 |
| `HC_SENS_RST_GPIO` / `HC_USE_SENSOR_INT_PINS` | -1 / n | 开发板阶段没有 RST / INT 线 |
| `HC_I2C_KHZ` | 400（杜长线不稳时降 100） | |
| `HC_ENABLE_VIN_ADC` | n | 硬件勘误未修前禁用 |
| `HC_LOG_SV_TABLE` | n（排障时 y） | 打印 rawx 逐通道表 + `sky table`（El/Az/C/N0/PR） |

## 5. 待办（按优先级）

1. **机械对准 + 磁校准**（用户侧）：固定位置 → 等 `baseline FIXED` → 看 `ALIGN:` → 转模块或设 `myaw` →
   长按 BOOT 校准（先让 `|B|` 回到 45–60 µT）→ 确认 `src=MAG` 并开始发 `$HEHDM`/PGN127250。
2. **命令协议 + 参数设置**：把 `SET/GET/SAVE/REINIT/REBOOT/CAL` 做成文本指令，UDP + Web 都能下（见 §6）。
3. **Wi-Fi Web 服务**：看卫星 El/Az、IMU 姿态、固定解状态；注意 500 mA 电源红线，默认关。
4. **UDP 推流**：可配目标 IP/端口/频率，自定义句子（卫星角度、IMU 姿态、双差/残差/通道漏斗等调试量）。
5. **PCBA 之后**：共钟前端下的 `DD noise < 0.02 cyc` 验收、1PPS `skew` 验收、转台 15° 对标 UM982。

## 6. 未完成子系统的设计约定（新会话从这里接）

- 新文件建议：`hc_cmd.c/.h`（文本命令解析，纯 C 可主机测试）、`hc_tlm.c/.h`（自定义句子构造，纯 C 可测试）、
  `hc_udp.c/.h`（socket + 任务）、`hc_web.c/.h`（`esp_http_server`）。
  **纯逻辑放 `hc_cmd`/`hc_tlm` 并进主机测试；socket/HTTP 文件从 `-fsyntax-only` 扫描里跳过**
  （MinGW 没有 `sys/socket.h`），跳过表写在 `host_test/run_host_tests.sh`。
- 命令语法（草案）：一行一条 ASCII，响应 `OK ...` / `ERR ...`；`SET L=730`、`SET HOF=+12.3`、
  `SET MYAW=+69.8`、`SET DEC=-3.0`、`CAL START|STOP|STATUS`、`REINIT SENS|GNSS|ALL`、`SV TABLE`、`IMU`、
  `TLM HOST=192.168.1.20 PORT=18100 RATE=5 ON|OFF`、`LOG LEVEL=warn`、`REBOOT`、`HELP`。
- 自定义 UDP 句子（NMEA 风格、XOR checksum、`\r\n` 分隔）：`$HCLP1` 导航/解算、`$HCLPI` IMU/磁、
  `$HCLS` 卫星（每句 ≤6 颗：sv, El, Az, C/N0, sig, lock, carr_frac）、`$HCLXB` 调试计数。
  写进 `firmware/PROTOCOL.md`。
- 卫星数据取 `hc_gnss_snapshot(ant, &epoch)` 的 `geo[]`（El/Az/C/N0）与 `chan[]`（sig/snr/lock/carr_frac）；
  姿态取 `hc_solver_nav()`；调试计数取 `hc_gnss_stats()` / `hc_sensors_status()` / `hc_solver_diag()`。

## 7. 硬件/文档勘误（对外要一致）

- `HARDWARE_CHANGES.md` / 原理图把 `VIN_ADC` 接到 `GPIO38`：**ESP32-S3 的 GPIO38 没有 ADC 功能**。
  固件默认 `HC_VIN_ADC_GPIO=8`（ADC1_CH7），且启动时校验；PCBA 改版要挪分压抽头到 GPIO8。
- `FIRMWARE_SPEC.md` §3 已按实测更正 rawx 布局（可变头部、payload 上限、0.1 s 历元、64 通道）。
- 本仓库**尚未 commit** 的内容：整个 `firmware/` 目录（M1–M5 代码 + 主机测试 + IDF 补丁）。
