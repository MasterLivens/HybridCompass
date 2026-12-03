# AGENT_STATUS — 给其它 Agent 会话的交接文件

> 本文件是**唯一权威进度快照**。改完固件请更新 §1/§2/§5。
> 最后更新：2026-07-28，工作目录 `firmware/`，分支 `main`。
> 联网调试层的接口规范在 **`PROTOCOL.md`**；进度快照只看本文件。

## 0. 30 秒上手

```bash
# 主机测试（不需要 ESP-IDF，改了 main/*.c 必须跑）
cd firmware && sh host_test/run_host_tests.sh
# 期望最后两行：
#   0 failure(s)
#   syntax sweep over 14 firmware sources: clean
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

```bash
# 联网版（Wi-Fi + Web + UDP）：独立 sdkconfig.wifi + build_wifi/，不会污染默认构建
powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action flash -Port COM6 -Overlay wifi
python host_test/udp_tool.py listen        # PC 端收 $HC... 遥测（校 XOR）；另有 cmd / mon / sky
```

**改了 `main/Kconfig.projbuild` 之后必须 `idf.py reconfigure`**，否则新 `CONFIG_HC_*` 宏不存在，编译报
`'CONFIG_HC_XXX' undeclared`（已踩过 3 次）。

## 1. 当前状态：能跑、能量到东西

| 子系统 | 状态 | 证据（真实板子日志） |
|---|---|---|
| 启动/烧录 | ✅ | `hybridcompass.bin 0x67a50`（默认关 Wi-Fi）/ `0xf0220`（开 Wi-Fi）；无 `Guru Meditation`，无复位循环 |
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
| 命令/遥测层（传输无关） | ✅ 代码 + 主机测试 | `hc_cmd`（语法/夹取/REINIT 语义）、`hc_tlm`（`$HCLP1/PI/LS/XB`）各有独立测试 |
| Wi-Fi / Web / UDP | ✅ 编译通过，**未上机** | 默认 `CONFIG_HC_ENABLE_WIFI=n`；烧 Wi-Fi 版前先确认电源能吃突发（480–560 mA）；默认构建下日志 `NET:` 行已能看到命令服务器在跑 |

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
11. **`hc_cmd.c` 里不能用 C 注释举命令例子**：写 `/* ... L=730 */` 会提前终止注释，后面一整行变垃圾
    （`error: expected expression before ‘=’`）。帮助文本改放函数内的 `static const char *const kHelp[]`。
12. **网络类 `CONFIG_HC_*` 必须在所有构建里存在**（不能包在 `if HC_ENABLE_WIFI` 里）：`hc_cfg.c` 无条件读这些
    宏，包起来就 `'CONFIG_HC_WEB_PORT' undeclared`。无线电可以编译剔除，配置面不行。
13. **idf 覆盖配置的两个坑**：(a) 只传 `sdkconfig.wifi.defaults` 会丢 16 MB flash / 自定义分区表（造出 2 MB
    镜像）；(b) PowerShell 里 `-D SDKCONFIG_DEFAULTS="a;b"` 会被剔成 cmake 参数错误。⇒ 用 `host_test/idf.ps1`，
    它把 `sdkconfig.defaults;sdkconfig.wifi.defaults` 作为**单个** array 元素传给 cmake。
14. **IDF v6 的 Wi-Fi/lwIP API 与旧文档不同**：没有 `esp_netif_ipv4_aton()`（用 `esp_netif_str_to_ip4()`）、
    没有 `esp_wifi_get_ap_record()`（用 `esp_wifi_sta_get_ap_info()`）；不能在 Wi-Fi 事件循环里 `vTaskDelay`
    重试（会卡住其它 handler）⇒ 用 `esp_timer` 退避。
15. **Wi-Fi 关掉时 `hc_wifi.c` 也要参与编译**：它提供 no-op 降级实现，`hc_udp`/`hc_web`/`hc_cmd` 都调它；
    从 `main/CMakeLists.txt` 的 SRCS 里省掉它只会得到一串 `undefined reference`。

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
| `main/app_main.c` | 任务拓扑、状态日志（`PPS/TRACK/SOLVE/NAV/MAGHDG/ALIGN/SENS/NET/BUSY`）、传感器健康自动重配、任务栈高水位 |
| `main/hc_cmd.c/.h` | **传输无关的命令解释器**（`HELP ID STAT CFG GET SET SV IMU SENS NET CAL REINIT TLM WIFI LOG SAVE FACTORYRESET REBOOT`）；UDP / Web / GNSS-UART 旁路共用同一个 `hc_cmd_exec()` |
| `main/hc_tlm.c/.h` | 纯报文构造：`$HCLP1` 导航+解算 / `$HCLPI` 姿态 / `$HCLS` 卫星窗口 / `$HCLXB` 计数+RF+资源 |
| `main/hc_wifi.c/.h` | STA：事件组 + `esp_timer` 退避重连 + 运行时改凭据；`CONFIG_HC_ENABLE_WIFI=n` 时降级为 no-op（`NET` 命令会明说本构建没有无线电） |
| `main/hc_udp.c/.h` | 推送任务（用 `hc_wifi_connected()` 门禁，不刷 EHOSTUNREACH 日志）+ 命令服务器（回复回发送方源端口） |
| `main/hc_web.c/.h` | `esp_http_server`：`/`（单页：航向、解算质量、姿态、卫星表、命令框）、`/status.json`、`/cmd?c=` |
| `host_test/` | `hd_proto_test.c`、`solver_test.c`、`hc_tlm_test.c`、`hc_cmd_test.c`+`cmd_stubs.c`、`run_host_tests.sh`、`esp_stub/`（最小 IDF 桩）、`board_monitor.py`、`udp_tool.py`、`idf.ps1` |

主机测试覆盖：协议帧/checksum/rawx 布局拟合（含非 SPEC 的 2034 B 帧）、求解器（含 AR 确认门 `gate:`、
周跳剔星 `outlier:`、EKF 40 历元收敛、失效静音）、报文（XOR 校验、字段序、被抑制航向必须是 `nan`、
装不下时整句丢弃不截断）、命令（语法、参数夹取、`REINIT` 语义、回复不越缓冲区、`REBOOT` 先回 OK 再重启）、
以及**全部 14 个 `main/*.c` 的 `-fsyntax-only` 扇扫**（`hc_udp`/`hc_web`/`hc_wifi` 也已纳入，靠
`esp_stub/lwip/sockets.h`、`esp_stub/esp_http_server.h` 等桩头；MinGW 没有 `sys/socket.h`，真头不可用）。
新增 `CONFIG_HC_*` 时要同步 `host_test/esp_stub/sdkconfig.h`，否则扇扫会失败。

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
| `HC_ENABLE_WIFI` | **n** | 功耗红线（SPEC §2.3 的 500 mA）；不开则 Web/UDP 无 IP 通路，但命令服务器仍绑端口 |
| `HC_WEB_PORT` / `HC_UDP_TLM_PORT` / `HC_UDP_CMD_PORT` / `HC_UDP_TLM_RATE_HZ` | 80 / 18100 / 18101 / 5 | 均有 NVS 备份（`webp udpp cmdp udpr`），运行时 `SET` / `TLM` 可改，推送目标改完不必重启 |
| `HC_WIFI_SSID` / `HC_WIFI_PASSPHRASE` / `HC_WIFI_STATIC_IP` | 空 | **第一次必须编译期配 SSID**；连上之后换 AP 用 `WIFI SSID=… PASS=… ON`（存 NVS，不重烧） |
| `HC_CMD_ENABLE_UART` | n | 在 GNSS1/2 的 RX 线上发 `$STAT\r` 即可用；只吃以 `$` 开头且动词已知的行，不会误触接收机配置 |

## 5. 待办（按优先级）

1. **机械对准 + 磁校准**（用户侧）：固定位置 → 等 `baseline FIXED` → 看 `ALIGN:` → 转模块或设 `myaw` →
   长按 BOOT 校准（先让 `|B|` 回到 45–60 µT）→ 确认 `src=MAG` 并开始发 `$HEHDM`/PGN127250。
2. **联网调试层上机**（代码与主机测试都已完成，只差接上家里/办公室 AP）：确认电源能吃 Wi-Fi 突发
   → `idf.ps1 -Action flash -Overlay wifi -Port COM6` → 日志出现 `got IP` → `udp_tool.py listen` 看 `$HC...`
   → 浏览器看卫星表/姿态 → `TLM HOST=… ON`、`WIFI SSID=… ON` 之类都无需重烧。
   已知未测项：真实 AP 下的关联/掉线重连、`web` 多客户端、Wi-Fi 与双 UART+I2C+TWAI 同时跑的 CPU/堆余量。
3. **算法调优（用户要求：先把机械固定好再动）**：当前阳台两块独立钟的 `DD sigma ≈ 0.21 cyc` 不代表 PCBA
   性能，不要在台架上死调 AR 参数；先解决 `myaw`（`ALIGN` 行给值）与 `|B|=163 µT` 的干扰。
4. **PCBA 之后**：共钟前端下 `DD noise < 0.02 cyc` 验收、1PPS `skew` 验收、转台 15° 对标 UM982。

## 6. 联网配置 / 调试层（已实现，接口规范见 `PROTOCOL.md`）

- **分层**：`hc_cmd`（语法，纯 C，主机测试）+ `hc_tlm`（报文，纯 C，主机测试）是逻辑；
  `hc_udp` / `hc_web` / `hc_wifi` 只是载体，只从 `-fsyntax-only` 之外靠桩头做类型检查。
  **不要把语法或字段格式写进 socket/HTTP 文件里**，否则上位机测试就管不住它。
- **单一解释器**：UDP、Web `/cmd?c=`、GNSS UART 旁路都调 `hc_cmd_exec()`；三种通道行为、回复、
  参数夹取完全一致，测过一遍等于全测过。
- **安全边界**：命令只改输入量（基线、安装角、磁偏角、磁校准、推送目标、流重开），
  **没有任何命令能重新发布航向**；航向合法性只由 `solver.c` + `nav_out.c` 决定。
  报文里被抑制的航向一律是字面量 `nan`（`hc_tlm_test.c` 断言不许出现 `0.00`）。
- **“不重启就能重新初始化”**是这次的主要诉求：`REINIT SENS` 重扫 I2C 并重写 IMU/磁力计寄存器；
  `REINIT GNSS` 对两副天线各做“关流→120 ms→开流”重发 `0x02 0x57`/`0x01 0x30`；
  `TLM`/`WIFI` 改目标与凭据即时生效。TWAI 与 1PPS **故意**不给运行时 reinit（见 `PROTOCOL.md` §5）。
- **推送节奏**：每次 1 条 `$HCLP1`+`$HCLPI`，每 2 次加 `$HCLXB`，每 5 次加 `$HCLS`（卫星按窗口轮转，
  2 s 内全天空覆盖一次）；上限 1200 B/报，装不下的整句丢弃。
- **剩余未实现**：`logstore` 分区上的日志索引、BNO085 的 SH-2 驱动、Web 上的磁校准交互（目前只能
  长按 BOOT 或 `CAL START/STOP`）、NMEA2000 的 PG 接收侧（目前只发）。

## 7. 硬件/文档勘误（对外要一致）

- `HARDWARE_CHANGES.md` / 原理图把 `VIN_ADC` 接到 `GPIO38`：**ESP32-S3 的 GPIO38 没有 ADC 功能**。
  固件默认 `HC_VIN_ADC_GPIO=8`（ADC1_CH7），且启动时校验；PCBA 改版要挪分压抽头到 GPIO8。
- `FIRMWARE_SPEC.md` §3 已按实测更正 rawx 布局（可变头部、payload 上限、0.1 s 历元、64 通道）。
- 版本情况：`firmware/` 的 M1–M5 代码 + 主机测试 + IDF 补丁已在 commit `e22e53c`；联网调试层
  （`hc_cmd`/`hc_tlm`/`hc_wifi`/`hc_udp`/`hc_web` + `PROTOCOL.md` + `udp_tool.py`/`idf.ps1`）在其后单独提交。
