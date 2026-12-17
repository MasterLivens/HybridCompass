# AGENT_STATUS — 给其它 Agent 会话的交接文件

> 本文件是**唯一权威进度快照**。改完固件请更新 §1/§2/§5。
> 最后更新：2026-12-16，工作目录 `firmware/`，分支 `main`。
> **⚠ 现状：台架已拔 USB 线——一切调试/烧写走网络，见 §0.5。不要试图打开 COM6。**
> 联网调试层的接口规范在 **`PROTOCOL.md`**；进度快照只看本文件。

## 0. 30 秒上手

```bash
# 主机测试（不需要 ESP-IDF，改了 main/*.c 必须跑）
cd firmware && sh host_test/run_host_tests.sh
# 期望最后三行：
#   udp_tool <-> hc_tlm agree: wire format ok
#   syntax sweep over 14 firmware sources: clean
#   same sources with CONFIG_HC_ENABLE_WIFI=n: clean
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
# 台架联网版（覆盖文件模板入库，真文件不入库：模板 cp 成 sdkconfig.local.defaults 再填密码）
cp sdkconfig.local.defaults.example sdkconfig.local.defaults   # 首次
powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action flash -Port COM6 -Overlay local
python host_test/net_check.py <设备IP> 8    # 一次自检命令服务/遥测/Web，全项 PASS 才算通
python host_test/udp_tool.py listen         # PC 端收 $HC... 遥测（校 XOR）；另有 cmd / mon / sky
./host_test/build/cmd_eval "WIFI MODE=AP ON"  # 不接设备也能试命令文法
# Wi-Fi 角色是运行时的，不必重编译：WIFI MODE=STA|AP|OFF、IP、SET UDPH/UDPR/TXP=...
# …而且不必联网就能改：在日志那个口（开发板 COM6）上敲命令
python host_test/serial_cmd.py COM6 "IP" "WIFI MODE=STA" "SET TXP=60" "IP"
```

**改了 `main/Kconfig.projbuild` 之后必须 `idf.py reconfigure`**，否则新 `CONFIG_HC_*` 宏不存在，编译报
`'CONFIG_HC_XXX' undeclared`（已踩过 3 次）。

## 0.5 免 USB 工作流（当前实际工作方式，USB 线已拔掉）

设备：`NAME stern`，mDNS `hybridcompass-3734.local`（自动带 MAC 后缀），
MAC `44:BD:8D:6F:37:34`，Wi-Fi STA 连热点（IP 会变，用 discover/mDNS 找）。
双槽 OTA（各 3 MB）+ 回滚已实装实测（commit `6a433e7`）。

```bash
# 0) 找设备（组播发现，代理 fake-ip 也挡不住）
"$IDF_TOOLS_PATH/python/v6.1/venv/Scripts/python.exe" host_test/discover.py

# 1) 编译（不接任何线；-Action build 只编不烧）
powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action build -Overlay local

# 2) 无线烧写 = OTA。写备用槽→重启→启动自检后自动确认；
#    起不来的新镜像下次复位自动回旧槽。NVS/配置不动。~9 s / 1 MB。
curl -s -m 120 -X POST --data-binary "@build_local/hybridcompass.bin" http://<IP>/ota
curl -s http://<IP>/status.json | grep -o '"ota":"[^"]*"'   # slot + PENDING 状态

# 3) 日志（设备内有 16 kB 环形镜像，ANSI 已剥）
curl "http://<IP>/log?since=0"                     # 网页日志面板同款
"$IDF.../python.exe" host_test/udp_tool.py cmd <IP> "LOG"

# 4) 命令：UDP 或 HTTP 同一个解释器（PROTOCOL.md §二）
host_test/udp_tool.py cmd <IP> "STAT net" ; host_test/udp_tool.py cmd <IP> "REBOOT"
curl "http://<IP>/cmd?c=STAT%20net"

# 5) 实时状态：网页（WS 20 Hz 推送，可选 1/2/5/10/20：WS HZ=n）或 curl status.json

# 6) 磁校准（转一次就够，样本落盘可反复离线再拟合）：
#    CAL START -> 60 s 全姿态 -> CAL STOP（设备当场存 NVS）
#    同步存档：CAL REC ON + python host_test/mag_record.py --udp <PC_IP>
#    事后：python host_test/mag_fit.py magcal/mag_xxx.csv [--apply <IP>]
#    回写用 CAL LOAD OFF=.. SC=.. FIELD=..（幅度有物理闸）；MAGSNAP 单发样本
```

注意：
- **USB `idf.py flash` 会写 ota_0 并断掉回滚链**；线已拔，别往回退。真要救砖：
  设备还有 AP 兜底（`WIFI MODE=AP` 192.168.4.1）和串口 REPL（如果线在）。
- 升级时浏览器页面会断十几秒，页面自动退回轮询并重连，不用管。**页面 JS 只在
  浏览器加载时取一次**：曾出现"修针已上机但用户标签页还跑旧代码"的假象。现在
  页面检测 `up` 回退（设备重启）会自动 `location.reload()`（commit `bc85fce`），
  但排查渲染问题时仍先确认浏览器跑的是新页：`curl http://<IP>/ | grep spin`。
- **网页瘫但 UDP 正常的老病根**：半死 WS 客户端卡死 esp_http_server 单线程。
  已修（commit `c7cca36`，推送 socket SO_SNDTIMEO=1.5 s）。再遇到
  "TCP 能连、0 字节响应"先查这个，别再怀疑内存泄漏（实测无泄漏：
  20 Hz WS×60 s 堆只动 244 B，300 次 HTTP 零泄漏）。
- 网页 HTML 是 `hc_web.c` 里的 `PAGE[]`（现 ~7 kB），防失控守卫在
  `host_test/web_page_check.py`（7500 B）。槽位还有 ~2 MB 余量，界面想变漂亮
  直接把守卫调到 30000 量级即可，路线见 README（gzip 进 rodata / logstore 资产区）。

## 1. 当前状态：能跑、能量到东西

| 子系统 | 状态 | 证据（真实板子日志） |
|---|---|---|
| 启动/烧录 | ✅ | `hybridcompass.bin`：默认（无 Wi-Fi）`0x690e0`，带射频 `0xeb680`（分区 2 MB，均 ≪ 80% 空）；无 `Guru Meditation` |
| XMC C 系列 flash | ✅ 需补丁 | `patches/idf-v6.1-xmc-c-flash-rdid-0x70.patch`（未打补丁会 `XMC flash startup fail` 死循环） |
| I2C 9 轴 | ✅ | `IMU: ISM330DHCX @0x6B who=0x6B \| MAG: MMC5983MA`，自动扫描/幽灵地址抑制/总线恢复/掉线重探 |
| MMC5983MA | ✅ | `PRODUCT_ID(0x2F)=0x30`，100 Hz 连续 + 芯片级周期 SET，`T=` 介质温度 |
| GNSS 链路 | ✅ | `MON-VER: 3.1509.dcaae6 HD8040D.00523ee4` ×2，`drop=0` |
| GNSS 串口带宽 | ✅ 实测有余量 | `GNSS bus: a1 4.1 kB/s = 36% of 115200 bps | a2 3.7 kB/s = 32%`（8N1 ⇒ baud/10 = 11.5 kB/s）；真正紧的是 0183 出口（4800 = 480 B/s）。模块不实现 CFG-UART：`HDSEND CLS=06 ID=00` 连 ACK 都不回 ⇒ 波特率无法从固件改 |
| rawx 解析 | ✅ | `rawx layout: header=540 B stride=48 B N=35 sane=35/35` |
| 观测量 | ✅ | `TRACK: a1 35 raw-ch / 24 sv \| a2 34 raw-ch / 20 sv \| best C/N0 48 / 43 dB-Hz` |
| 双差 + 固定解 | 🔴 **当前阻塞（已定位）** | 本次上电 `PAIR: … dt=+2200.0 ms -> receivers on different epochs (0 paired / 1090 refused)`：两台模块 rawx 历元基准各自自由计时（nav time 却完全同步），两路相位不是同一瞬间 → 双差无效。上一次能解算时 `baseline FIXED: heading 211.00 deg pitch 1.32 rms 0.0421 cyc`，且受 0.21 cyc DD 噪声限制 |
| 磁链 | ⏸ 未校准 | `magnetometer refused: NOT CALIBRATED`；`MAGHDG: 283.8 deg (NOT CALIBRATED)` |
| 1PPS | ⏸ 未接线 | `PPS: a1 free edges=0`（PCBA 才有） |
| VIN 遥测 | ⏸ 禁用 | 硬件勘误：原理图把 `VIN_ADC` 接 `GPIO38`，S3 上不是 ADC 脚；`CONFIG_HC_ENABLE_VIN_ADC=n` |
| NMEA2000 / NMEA0183 | ✅ 代码 | `N2K tx=1`；输出受安全门控制，无合法源时 `[OUTPUT SUPPRESSED]` |
| **位置（经纬度）** | ✅ **上机实测** | `STAT pos a1: 22.7096201N 114.3891640E ell 130.5 m MSL 131.7 m +-3.8/2.8 m 217 ms ago`；来自二进制 `01/02` POSLLH，不靠 NMEA |
| 0183 口当命令口 | ✅ **上机实测** | `COM5` 发 `STAT` → 同一个口回 10 行；`STAT bus … 0183 rx=6 cmd=1`；同时 `$GNGGA` 每秒一句 |
| Web 页面 | ✅ **上机实测** | `Cache-Control: no-store`、位置行、空表时给原因行、取数失败计数（浏览器缓存问过一轮） |
| 调试视图：原始角度分开显示 | ✅ **上机实测** | 页面 `Raw angles` 表逐传感器一行：GNSS 基线角（float 也显示）、搜索 rms/次优候选分离度、上次 AR 解、磁力计磁北/真北/磁偏角、`GNSS - 罗盘`、配对与时间基准；日志新增 `PAIR:` / `TIME:`；页面本身由 `web_page_check.py` + `web_dom_check.js` 在 node 里渲染断言 |
| 命令/遥测层（传输无关） | ✅ 代码 + 主机测试 | `hc_cmd`（语法/夹取/REINIT 语义）、`hc_tlm`（`$HCLP1/PI/LS/XB`）各有独立测试 |
| Wi-Fi STA | ✅ **上机实测通过** | 关联 `LivensOffice2` → `192.168.6.164`（DHCP）、RSSI ≈ −70 dBm；首次关联 reason 201 后 15 s 退避重试成功；`net_check.py` 全项 PASS（命令服务、SET/GET、遥测 121 句全过 XOR+布局、卫星分组重组、`/status.json` 与 UDP 航向一致） |
| Wi-Fi 软 AP（热点） | 🟡 代码完成、AP 已 up，**待笔记本连入验证** | `soft-AP up: ssid 'HCbench' ch 6, WPA2`、`NET: role=AP running=AP ip=192.168.4.1 ch=6`；但 `TXP=60/84` 会在射频启动后 ~1 ms brown-out 复位，`TXP=40`（10 dBm）才稳定；笔记本 `netsh` 扫描里还看不到该 SSID |
| 射频电源保护 | ✅ | 启动日志 `reset reason: BROWN-OUT: the supply sagged (9)`；连续 3 次“武装却 brown-out”只让**本次启动不武装射频**，角色留在 NVS（不再被写死成 OFF），计数器留 1、下次启动重试，`WIFI ON` 当场恢复 |
| 默认角色 = STA | ✅ **上机实测** | `sdkconfig.defaults` 与 Kconfig 都是 `HC_WIFI_BOOT_MODE_STA`；开机直接关联 → `NET: role=STA running=STA ip=192.168.6.164`，`net_check.py` 全项 PASS |
| 运行时改角色带动服务 | ✅ **上机实测** | `WIFI MODE=OFF` → `web server stopped`、`curl` 连不上；`WIFI MODE=STA ON` → `web server started on port 80`、HTTP 200；不必重启 |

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
13. **idf 覆盖配置的两个坑 + 一个后置坑**：(a) 只传 `sdkconfig.local.defaults` 会丢 16 MB flash /
    自定义分区表（造出 2 MB 镜像）；(b) PowerShell 里 `-D SDKCONFIG_DEFAULTS="a;b"` 会被剔成 cmake
    参数错误 ⇒ 用 `host_test/idf.ps1`，它把 `sdkconfig.defaults;sdkconfig.local.defaults` 作为**单个** array
    元素传给 cmake；(c) **`SDKCONFIG_DEFAULTS` 只填充缺失项**：改了 defaults（角色、TXP）必须删掉生成的
    `sdkconfig.local`，否则新值不生效（实测被坑：角色仍是 STA、TXP 仍是 84）。
14. **IDF v6 的 Wi-Fi/lwIP API 与旧文档不同**：没有 `esp_netif_ipv4_aton()`（用 `esp_netif_str_to_ip4()`）、
    没有 `esp_wifi_get_ap_record()`（用 `esp_wifi_sta_get_ap_info()`）；不能在 Wi-Fi 事件循环里 `vTaskDelay`
    重试（会卡住其它 handler）⇒ 用 `esp_timer` 退避。
15. **Wi-Fi 关掉时 `hc_wifi.c` 也要参与编译**：它提供 no-op 降级实现，`hc_udp`/`hc_web`/`hc_cmd` 都调它；
    从 `main/CMakeLists.txt` 的 SRCS 里省掉它只会得到一串 `undefined reference`。
16. **`CONFIG_HC_ENABLE_WIFI=n` 的 `#else` 分支自己会带 bug**：钔扫只看开 Wi-Fi 版本，一个多参的 `ok()`
    在 `hc_cmd.c` 里藏了一整个会话。⇒ `run_host_tests.sh` 把网络 5 个源文件在 `ENABLE_WIFI=0` 的桩下再扫一遍。
17. **`WIFI MODE=AP ... ON` 里的 `ON` 会覆盖 `MODE=`**（只在设备上出现：从 OFF 起步的主机测试采不到）：
    `ON` 取的是“尚未应用的旧角色”⇒ 实际回到 STA 却回答 `OK`。⇒ 只有 `want < 0` 时才让 `ON` 定角色，
    `hc_cmd_test.c` 里已加带尾 `ON` 的回归用例。
18. **brown-out 不是软件 bug**：软 AP 连续 beacon 无 modem sleep，开发板从 USB（含第二路 USB）取电时
    `TXP=84`（21 dBm）与 `TXP=60`（15 dBm）都在 `phy_init`/`esp_wifi_start` 后 ~1 ms 内复位；`TXP=40`（10 dBm）稳定。
    现象链：`soft-AP up` → `E BOD: Brownout detector was triggered` → 热点“不存在”。
    看启动日志的 `reset reason:` 一行就能区分 brown-out / panic / USB。
19. **brown-out 保护只能数“因 brown-out 复位的启动”**，不能数“射频武装过但没链接的启动”：
    空闲热点（没人连）是正常状态，把它当失败会在 3 次重启后把 AP 关掉（实测踩到）。
20. **贴补丁时丢掉 `*/`**：一条没闭合的行尾注释把后面 100 行变注释，编译器只在远处报
    `unknown type name 'TaskHandle_t'`。⇒ `host_test/src_hygiene.py` 现在检查未闭合 `/*`、注释里套 `/*`、
    字符串里的真换行。
21. **改了 Kconfig 必须 reconfigure**（同一个坑第 4 次）：新宏不存在时 `#if CONFIG_HC_CMD_ENABLE_CONSOLE`
    呯呯地当 0，功能仍“干净地”不在镜像里，编译不报错、主机钔扫也拦不住。⇒ `host_test/idf.ps1` 现在
    比较 `main/Kconfig.projbuild` / `sdkconfig*.defaults` 与生成的 `sdkconfig.<overlay>` 的时间戳，
    自动先 `idf.py reconfigure`。验证办法：`strings build_local/*.bin | grep "HC console"`。
22. **S3 原生 USB-Serial/JTAG 口（COM6，VID 303A:1001）只有一个数据通道**，但日志与命令共用它；
    而固件不轮询 stdin 时，Windows 的 `WriteFile` 会直接超时（设备不收 OUT 端点）——这就是“没有 REPL
    时这个口只能读不能写”。另：一个 COM 口同时只能一个进程占用；JTAG 与串口功能共享控制器，实际互斥。
23. **`WIFI RECONNECT` 会在已经连上时把链路掉掉**（reason 8 = leave）：连好了就别发它，只用于卡死时。
24. **不要指望接收机发 NMEA**：这台 HD8040D（fw `3.1509.dcaae6`）对**所有** class `0x0E` 的 `CFG-MSG`
    一律 ACK-NAK，`01/07`（NAV-PVT）也被 NAK。但它默认就按 1 Hz 发 `01/02`（POSLLH）——
    经纬度从那里拿（u-blox V3 布局，用真实字节反推并写成回归测试）。先探再写：
    `STAT msg a1` 列实际在发的 class/id，日志把每种的前 3 条 payload 倒成 hex。
25. **GGA 不能按 HDT 速率复读**：navout 是 10 Hz，而 `hc_nmea0183_tick()` 里无条件 `nmea_emit(s_gga)`
    会把同一个坐标每秒呰 10 遍，把航向句淹没（实测：`COM5` 上同一句连打 4–5 次）。
    ⇒ `s_gga_new` 脏标：定位刷新时只发一次。
26. **4800 bit/s 会饱和**（不是抱怨，是算术）：≈480 B/s，HDT/HDM/ROT@10 Hz + GGA@1 Hz 已经接近上限，
    700 B 的 `STAT` 回复要 1.5–2 s 才排完。⇒ `SET BAUD0183=`（现在 `uart_set_baudrate()` 立即生效，
    不用重启；测试阶段设 115200）。别按 baud 当字节率算：8N1 是 baud/10。
40. **两台接收机的 rawx 历元计数不能用来配对，1PPS 的边沿“计数”也不能跨机比较**。
    接上秒脉冲之后第一次跑，`PPS: a1 edges=45 | a2 edges=149`：a1 的飞线晚接了好几分钟，
    计数器天然落后 ~100。如果配对规则写成 “两台边沿计数相等”，就会永远拒配。
    ⇒ `hc_timebase.c` 用**捕获时刻**（`pps_edge_us`，绝对时间）判定同一秒，`edge_diff` 只当诊断量。
    回归测试专门有一条 “计数差 104 但脉冲只差 7 µs ⇒ 必须配对”。
41. **“历元配对成功”不等于“接收机的历元跟着自己的秒脉冲走”**。若某个模块的 rawx 时间基与它的
    1PPS 之间有漂移/跳变，那么“同一秒”就只是巧合。⇒ `hc_tb_note_block()` 每台独立检查
    `Δt_epoch == Δ(1PPS 边沿数)`（±5 ms），累计 ok/bad，连续合格（≥8 次且最近一次合格）才算锁上；
    没锁上就拒绝配对。实测 `epoch base a1 follows 1PPS 21 ok / 0 bad (resid +0.0 ms)`。
42. **配对容差是算出来的，不是拍的**：20 ms 采样差 → 最快卫星 ~800 m/s → 16 mm 路程 → 0.084 L1 周期，
    在 0.73 m 基线上远小于噪声底；而隔壁那一秒差 1000 ms，超容差 50 倍，不可能误配。
43. **接上秒脉冲后才会看到的那类电源问题**：射频一 arm 就 `E BOD: Brownout detector was triggered`，
    连累日志里只有 6–8 s 的开机片段，`PPS` 要 8 个周期才 LOCK，于是永远看不到 `PAIR: ok`。
    brown-out 保护在第 3 次连续 brown-out 后**只在这一轮不开射频**（角色仍存 NVS）；
    调试相位/载波时直接把角色设 OFF（`WIFI MODE=OFF`）既稳又干净，用 0183 或控制台读数据。
45. **`WIFI OFF` 曾经会把角色写进 NVS，于是“配置过的设备”重启后没有网络**。
    为省电或为载波相位做的一次关闭，变成了永久关闭：开机 `role=OFF`，没有 IP、没有 80 端口、
    UDP 也进不来，只能靠串口/0183 救回来。⇒ 语义改成：`WIFI MODE=STA|AP` 持久化；
    `WIFI OFF`（不带 SAVE）只设 `g_cfg.wifi_silenced`（RAM，永不写 NVS），存储角色不动；
    要持久关闭必须 `WIFI OFF SAVE`。所有读角色的地方走 `hc_cfg_wifi_role()`（存储角色 + 静音标）。
    上机验证：开机 `arming the radio (role=STA, brown-out streak 2/3)`（配置过就默认 ON）、
    `WIFI OFF` 回 `silenced for THIS boot; configured role stays STA and is still in NVS`、
    `WIFI STATUS` 行尾带 `<- silenced this boot ... 'WIFI ON' restores it`。
46. **加参数忘了加转换符 = 静默丢文案**：`WIFI STATUS` 的静音提示传了参数但格式串里没有 `%s`
    （`app()` 不是 printf 族，编译器不会警告）。⇒ 提示语必须有主机测试断言（`has("silenced this boot")`），
    不能只在设备上看一眼。

44. **飞线过程中会把 9 轴模块弄丢**：`sens: I2C bus empty (0 unstable ACKs)` + `bus idles high`，
    `sensor bring-up incomplete (ESP_ERR_NOT_FOUND)`。这不是代码问题（总线是高阻态），
    但会连带 `ALIGN: ... compass no magnetometer data`，看起来像算法问题。

37. **`SET BAUD0183=115200` 当场有效，重启后变成 49664**：`hc_cfg_t.nmea0183_baud` 是 `uint16_t`，
    115200 > 65535，写 NVS 前被截成 `115200 - 65536 = 49664`，而 49664 又落在 1200–115200 的合法区间里，
    所以没有任何一层报警。⇒ 字段改 `uint32_t`，命令层 `(uint32_t)v`，`hc_cfg_sanitize()` 补上**上下界**
    （以前只有下界，注释写着“uint16_t 所以不用查上界”——正是这句话把 bug 藏住了）。
    回归测试：`SET BAUD0183=115200` 之后断言 `g_cfg.nmea0183_baud == 115200u`。
    上机验证：`config from NVS: ... NMEA0183=115200 bit/s` + `navout: NMEA0183 (RS-422) up @ 115200 bps`。
38. **启动横幅里打印运行时配置会打 0**：那条横幅在 `hc_cfg_load()` **之前**，`g_cfg` 还没读出来，
    于是打出 `NMEA0183=0 baud`，一秒后同一串口跑在 115200。⇒ 横幅只打 Kconfig 默认并标明
    “(Kconfig defaults)”，`hc_cfg_load()` 之后单独一行 `config from NVS: ...` 打真正生效的值。
39. **`STAT bus` 的 `cmd=` 少 1**：计数器在 `hc_cmd_exec()` 之后才加，而回复正是在 `exec()` 里生成的，
    所以每条回复都少报一条命令。⇒ 先计数再生成回复。
27. **esptool 的 Python loader API 在 v6.1 自带的版本里变了**：`ESPLoader.detect_chip` 没了，于是
    `board_monitor.py COM6 25 reset` 静默降级成“不复位、只抓半段日志”，看起来像日志丢线。
    ⇒ 硬复位走 CLI（`python -m esptool --chip esp32s3 -p COMx --after hard-reset read_mac`）；
    `board_monitor.py` 与 `serial_cmd.py --reset` 都已改。
28. **经过 shell heredoc 写文件会把转义折叠**：`'\0'` / `'\r\n'` 到编译器眼里成了真 NUL / 真 CR 字节
    （`error: null character(s) preserved in literal`）。⇒ 要么用文件写入工具（不过 shell），要么用
    `bytes([92, 48])` 这种不写反斜杠的写法；`host_test/src_hygiene.py` 就是拿来看这个的。
29. **带可选 key 的命令解析器很容易把 NULL 递进去**：`HDSEND CLS=06 ID=01 PAY=012101`（没写 `ANT=`）
    在旧写法下把 `NULL` 送进 `kv()` → `LoadProhibited`（核 0）。⇒ 改成按空格分词、key 任意顺序、
    未知 key 直接报错；`hc_cmd_test.c` 专门盖“缺可选 key / 换顺序 / 乱 key”三种。
30. **rawx 的 `t_epoch` 不是 GPS 历元，而是每台接收机自己的自由计时**：实测两台模块的导航时间
    （POSLLH iTOW）差 `0.000 s`，rawx 历元却差恒定 `+2.200 s`（= 两台模块上电时刻之差）。
    ⇒ 按 `t_epoch` 配对只在“两台同时上电”时凑巧成立；单独重启一台，整条载波链路会**静默**失效。
    正确做法是接 1PPS（SPEC 本意）；绝不能改成“按到达顺序配对”——那等于把相隔 2 s 的观测相减。
    现在日志用 `PAIR:` / `TIME:` 两行直接把这个事实说出来。
31. **诊断结构体零初始化会撒谎**：`s_diag` 是静态零，未解算时 `best_heading_deg=0.0` 是一个完全
    合理的艏向值，Web 上看不出任何异常（实测得到过 `hdgdiff=84.9` 这种凭空算出的数）。
    ⇒ `hc_solver_diag()` 根据“是否真的测过”把角度/rms 置 NaN；`solver_test.c` 的第一条断言就就查这个。
32. **`hc_web.c` 编译不进主机测试**（依赖 `esp_http_server`），所以页面 JS 以往只能上机用肉眼验。
    ⇒ `web_page_check.py` 把 `PAGE[]` 原样抽出（并拒 C 字面量里有真换行），`web_dom_check.js` 用假 DOM
    在 node 里渲染，断言每个面板真被填上：JSON 改键名、面板 id 打错、某行默默消失都会在此失败。
33. **`esp_event_loop_create_default()` 不幂等**：`hc_udp_start()` 开机就建了默认事件循环（没无线电
    也要跑 lwIP），之后 `ensure_driver()` 再调一次拿到 `ESP_ERR_INVALID_STATE`，当成致命错误就把
    整个 `WIFI MODE=STA ON` 带死——偏偏只有“开机时角色 OFF”的设备才走这条路，而那正是电源保护
    之后唯一的恢复手段。⇒ `ESP_ERR_INVALID_STATE` 当 OK 处理；实测 `auth -> assoc -> run` 不再重启。
34. **只有一条路径拉起 httpd，服务就会与无线电脱同**：开机角色 OFF、事后用命令武装的设备
    有 IP、有链路，但 `http://…` 连不上，`NET` 里只是 `web=down port=80`——看起来像服务器坏了。
    ⇒ `WIFI MODE=` 成功之后同步 `hc_web_start()`/`hc_web_stop()`；`hc_cmd_test.c` 用带计数器的
    web 桩断言“ON 起、OFF 关”（主机测试看不到 socket，但能看到这笔账有没有算）。
35. **`heading_mag_deg` 是派生量，不是磁传感器读数**：它等于融合航向去掉磁偏角，不受门限时会把
    自由积分的陀螺状态（本次上电 `28.8°`）当成“磁航向”发到诊断里，而同一时刻原始倾角补偿磁角是
    `277.9°`——差 249° 没人看得懂。⇒ 与 `heading_true_deg` 同受 `true_ok` 门限（抑制时 NaN），
    诊断页上只留 `maghdg`（原始带龄期）；`net_check.py` 现在要求 Web 与 UDP **要么同时发布、
    要么同时抑制**，一边有数一边没数算 FAIL。
36. **日志格式串与参数数量差一个，整行数据右移**：新加 `GNSS bus:` 时多传了一个 baud 参数，
    于是 `rx=115200 B`（那其实是波特率）、`raw=102388`、`a2 rx=0`——编译不报错、主机测试也看不出来。
    ⇒ 改日志行时把 `%%` 排除后**数一遇**转换与参数；同时记住 `baud` 是 **bit/s**，8N1 要 `/10`
    才是字节率（第一次算出 3%，实际 36%）。

## 3. 代码地图

| 文件 | 责任 |
|---|---|
| `main/hd_proto.c/.h` | `F1 D9` 帧、Fletcher-8、rawx 布局拟合（`hd_rawx_fit`）、`0x01 0x30` 解析、**`hd_parse_posllh()`位**置解码、**`hd_build_gga()`** 由位置造 GGA（两者都是纯函数，主机测试用真实字节） |
| `main/gnss_rx.c/.h` | 双 UART 接收、开流（含 `01/02` POSLLH 使能帧）、历元配对、通道/几何快照、诊断（`ch funnel`、`sky table`）；**消息可观测性**：`STAT msg a1` 列实际在发的 class/id + 长度，日志倒出每种前 3 条 payload；**`hc_gnss_send_raw()`/`hc_gnss_wait_ack()`**（给 `HDSEND`）、**`hc_gnss_position()`/`hc_gnss_gga()`**、**`hc_gnss_pair_diag()`**（配对为何失败：无 rawx / 历元过期 / 历元不同） |
| `main/solver.c/.h` | EKF(航向,陀螺零偏)、mod-1 基线搜索（`search_best`）、残差剔星、AR 确认门、安全发布 `nav_publish()`；**`hc_solver_diag()`** 输出原始角度（float 候选、次优 rms 与分离度）+ 各传感器样本龄期，未测过的量一律 NaN 而不是 0 |
| `main/imu_mag.c/.h` | LSM6DS3TR-C/ISM330DHCX + MMC5983MA 驱动、I2C 扫描/恢复/重探 |
| `main/hc_cfg.c/.h` | NVS 参数：`bl hofs myaw mroff mpoff dec mogx.. mscx.. magcal` |
| `main/hc_bsp.c/.h` | 引脚审计、LED、BOOT 键、VIN ADC（含勘误处理） |
| `main/hc_pps.c/.h` | 1PPS：MCPWM 捕获（首选）/ GPIO ISR + esp_timer（备用） |
| `main/nav_out.c/.h` | NMEA2000(TWAI) + NMEA0183；真航向安全门；**`hc_nmea0183_poll()`** 排空 0183 RX 并把命令送进同一个解释器（`CONFIG_HC_CMD_ENABLE_0183`）；GGA 只在刷新时发一次 |
| `main/app_main.c` | 任务拓扑、状态日志（`PPS/TRACK/SOLVE/PAIR/TIME/NAV/MAGHDG/ALIGN/SENS/NET/BUSY/POS`）、**0183 口 GGA 供号（接收机自己的 NMEA → 没有就用 POSLLH 现搭）**、传感器健康自动重配、任务栈高水位 |
| `main/hc_cmd.c/.h` | **传输无关的命令解释器**（`HELP ID STAT CFG GET SET SV IMU SENS NET CAL REINIT TLM WIFI HDSEND LOG SAVE FACTORYRESET REBOOT`）；UDP / Web / USB 控台 / GNSS-UART 旁路 / NMEA0183 共用同一个 `hc_cmd_exec()` |
| `main/hc_tlm.c/.h` | 纯报文构造：`$HCLP1` 导航+解算 / `$HCLPI` 姿态 / `$HCLS` 卫星窗口 / `$HCLXB` 计数+RF+资源 |
| `main/hc_wifi.c/.h` | STA：事件组 + `esp_timer` 退避重连 + 运行时改凭据；`CONFIG_HC_ENABLE_WIFI=n` 时降级为 no-op（`NET` 命令会明说本构建没有无线电） |
| `main/hc_udp.c/.h` | 推送任务（用 `hc_wifi_connected()` 门禁，不刷 EHOSTUNREACH 日志）+ 命令服务器（回复回发送方源端口） |
| `main/hc_web.c/.h` | `esp_http_server`：`/`（单页：发布艏向、**原始角度表（每传感器一行）**、**位置行**、解算质量、姿态、卫星表、命令框）、`/status.json`、`/cmd?c=`；`/` 与 JSON 都带 `Cache-Control: no-store`；空表/取数失败都有原因行 |
| `host_test/` | `hd_proto_test.c`、`solver_test.c`、`hc_tlm_test.c`、`hc_cmd_test.c`+`cmd_stubs.c`、`cmd_eval.c`、`web_dom_check.js`+`web_page_check.py`（把页面的 `PAGE[]` 在 node 里渲染）、`run_host_tests.sh`、`esp_stub/`（最小 IDF 桩）、`board_monitor.py`、`udp_tool.py`、`serial_cmd.py`、`0183_listen.py`、`net_check.py`、`ap_join.ps1`、`idf.ps1` |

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
1. **热点（软 AP）连入验证**（用户侧：笔记本接网线 + 同时连设备热点）。
   设备侧已确认：`soft-AP up: ssid 'HCbench' ch 6, WPA2` + `NET: role=AP running=AP ip=192.168.4.1 ch=6 ap_cli=0`，
   `TXP=40`（10 dBm）下不 brown-out。未确认：笔记本 `netsh wlan show networks` 里看不到该 SSID。
   判定顺序：先用**手机**看热点列表——手机也看不到 ⇒ 设备侧发射问题（换信道 1/11、供电够了再
   `SET TXP=60`、确认开发板天线/外置天线座）；手机看得到 ⇒ 网卡/驱动问题（手动按 SSID 加入）。
   连上后设备会打 `sta ... associated, AID n`，`IP` 会列出站点 IP/MAC/RSSI；AP 角色下没设 `TLM HOST=`
   就自动推遥测给第一个站点；笔记本浏览器 `http://192.168.4.1/`，再 `python host_test/net_check.py 192.168.4.1 8`。
2. **STA 联网已完成**（2026-12-03 实测：`192.168.6.164`，`net_check.py` 命令/遥测/Web 全项 PASS）。
   仍未测：Web 多客户端、Wi-Fi 与双 UART+I2C+TWAI 同跑的 CPU/堆余量、长时间掉线重连。
3. **机械对准 + 磁校准**（用户侧）：固定位置 → 等 `baseline FIXED` → 看 `ALIGN:` → 转模块或设 `myaw` →
   长按 BOOT 校准（先让 `|B|` 回到 45–60 µT）→ 确认 `src=MAG` 并开始发 `$HEHDM`/PGN127250。
4. **算法调优（用户要求：先把机械固定好再动）**：当前阳台两块独立钟的 `DD sigma ≈ 0.21 cyc` 不代表 PCBA
   性能，不要在台架上死调 AR 参数；先解决 `myaw`（`ALIGN` 行给值）与 `|B|=163 µT` 的干扰。
5. **PCBA 之后**：共钟前端下 `DD noise < 0.02 cyc` 验收、1PPS `skew` 验收、转台 15° 对标 UM982。
6. **位置链上还剩的硬骨头**（都不是拦路石，但对外得说清）：
   * `HDOP` 在 GGA 里是**空的**：`01/21` 按 1 Hz 在发但解不出 u-blox DOP 结构（两次采样逐字相同）。
     要填它只两条路：真去逆解 `01/21`，或者用自己拿高度角/方位角算 GDOP（卫星表已有这些数据）。
   * 跳秒是常量 `HD_GPS_LEAP_MS=18000`：`NAV-UTC`（`01/09`）被 NAK，读不到真值。将来多一秒就得改这一行。
   * 速度/航迹（`$GPVTG`）没做：`01/22` 看着像速度（静止时 int32 字段在 ±0.3 m/s 飘）但未确认布局。
   * 姿态基线的艏向（两天线 POSLLH 差）**不能**当航向用：1.7 m 的量级差异 ≫ 730 mm 基线，这就是载波相位
     存在的理由；不要把 POSLLH 差往 `hdg_true` 里接。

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
- **角色是运行时的**：`CONFIG_HC_ENABLE_WIFI=y` 只把射频驱动编进来（默认构建已是），角色默认 OFF；
  `WIFI MODE=STA|AP|OFF`、`SSID/PASS/APSSID/APPASS/APCH/TXP`、`SET UDPH/UDPP/UDPR/WEBP/CMDP` 全部存 NVS，
  不必重编译。`IP` 命令回答“配置角色 / 实际在跑的角色 / IP / 掩码 / 网关 / MAC / 信道 / RSSI / AP 站点列表”。
- **AP 角色的可发现性**：没连入者时 AP 没有“自己的 IP 可告知”，所以 `IP`/`WIFI STATUS`/`NET:` 会主动把
  SSID、安全类型、Web 地址、命令端口和“等第一个站点”的提示打出来；AP 角色下未设 `TLM HOST=` 就自动
  推给第一个连入站点（NVS 里存的办公网旧地址会被忽略并打 WARN）。
- **实测（2026-12-03）**：STA 模式 `net_check.py` 全项 PASS（命令服务、`SET/GET` 往返与越界拒绍、
  遥测 XOR+字段布局、四种报文齐全、卫星分组重组、序号递增、`/status.json` 与 UDP 航向一致）；
  软 AP 在 `TXP=40`（10 dBm）下稳定 up，`TXP=60/84` 会 brown-out 复位（见坑 18）。
- **剩余未实现**：`logstore` 分区上的日志索引、BNO085 的 SH-2 驱动、Web 上的磁校准交互（目前只能
  长按 BOOT 或 `CAL START/STOP`）、NMEA2000 的 PG 接收侧（目前只发）。

### 6.1 0183 命令口 + 位置输出（2026-12-04 实测）

- **`CONFIG_HC_CMD_ENABLE_0183=y`**（台架 overlay 开，出厂默认关）：`hc_nmea0183_poll()` 排空 0183 RX，
  动词开头的行走 `hc_cmd_exec()`，回复从同一个口回。实测：`COM5` 发 `STAT` → 10 行回复；
  `STAT bus … 0183 tx=80 rx=16 cmd=2`（`cmd` 与导航输出分开数）。
- **位置从二进制拿**（用户明确要求，而且实测只有这条路）：`01/02` POSLLH → `hd_parse_posllh()` →
  `STAT pos a1|a2` / `POS:` 日志行 / Web 位置行 / 0183 `$GNGGA`。
  两副天线各自独立报定位（实测 `22.70962N 114.38916E`，`hAcc` 3.8–6.4 m，龄期 <300 ms）。
- **`HDSEND`**（`HDSEND ANT=1 CLS=06 ID=01 PAY=0E0001` / `HDSEND LIST`）：直发原始帧并读 ACK-OK/NAK，
  用于探接收机支持哪些消息；配套的是消息直方图（`STAT msg a1`）与每种前 3 条 payload 的 hex 日志。
  本轮就是靠它确定：NMEA 开不了（`0E xx` 全 NAK），但 POSLLH 本来就在发。
- **Web 页面**：`/` 加 `Cache-Control: no-store`（不重刷页面看不到新字段，实测坑过）、位置行、
  卫星表空时给原因行、轮询失败计数 + 提示查链路（现在 RSSI −74…−80 dBm，会随机失败）。
  验证方法（不需要浏览器）：把页面的 JS 用 node 跑真实 `status.json`，六个面板都必须非空。
- **新参数**：`SET BAUD0183=`（NVS `nmbd`，1200–115200）**立即生效**：`hc_nmea0183_set_baud()` 先
  `uart_wait_tx_done(500ms)` + `uart_flush()` 再 `uart_set_baudrate()`；`GET BAUD0183` 回的是 NVS 值，
  命令回复里额外打印驱动当前真实速率。测试阶段 115200（实测 `STAT` 回复 0.4 s 内到齐）。
- **网页显示两台模块各自的定位**（`posa`/`posb`：lat、lon、hMSL、hEll、hAcc、vAcc、age）+ `f2f`
  两个 fix 之间的距离/方位，页面上明写它是「两次独立 code 级定位的差，不是基线」：0.73 m 基线上
  两个 fix 差 2–5 m，这正是必须用载波相位的原因。`net_check.py` 断言这些键存在。
## 秒脉冲接上之后：载波相位历元配对打通（实测）

飞线把两台模块的 1PPS 接到 `GPIO11` / `GPIO14`。新增 `main/hc_timebase.c/.h`（纯 C、可主机测）
把“这两块观测是不是同一个物理瞬间”这个问题单独拎出来，判据有两条，缺一不可：

1. 两块观测必须挂在**同一次本地捕获的 1PPS 边沿**上（按捕获时刻比，容差 20 ms）；
2. 每台接收机的 rawx 时间基必须被证明跟着**自己的**秒脉冲走（`Δt_epoch == Δ边沿数`，±5 ms）。

实测（日志）：

```text
PPS:  a1 LOCK edges=12 jit=595 ns | a2 LOCK edges=12 jit=396 ns | skew=4000 ns
TB:   key=1PPS | a1 pulse #22 (block +248 ms after it) | a2 pulse #22 (+200 ms) | dpps=+0.005 ms edge_diff=0
TB:   epoch base a1 follows 1PPS 21 ok / 0 bad (resid +0.0 ms) | a2 follows 1PPS 21 ok / 0 bad (resid +0.0 ms)
PAIR: a1 t=68999.100 ch=36 | a2 t=68998.400 ch=35 | dt_epoch=+700.0 ms -> ok (638 paired / 432 refused)
SOLVE: nsat=20 ndd=19 rms=0.1354 cyc (2nd 0.1625 @ 124 deg) -> float
       baseline search: hdg=229.20 pitch=3.00 (1992 evals)
       funnel: 36 raw -> 27 snr/lock -> 24 paired -> 20 look-angle -> 20 above mask -> 20 inlier (0 dropped), worst residual 0.435 cyc
DD noise sigma = 0.2057 cycle (zero-baseline target < 0.020) over 264 samples
NAV:   hdg_true=nan src=NONE  [OUTPUT SUPPRESSED]
ALIGN: waiting for both headings (GNSS ok, compass no magnetometer data)
```

要点：`dt_epoch=+700 ms` 依然在（每台自己的计数上电点不同），但**它不再挡路**——配对用的是脉冲捕获
时刻 `dpps=+0.005 ms`。漏斗终于过了 `paired` 这一格（24 paired → 20 进解算 → 19 个双差），
GNSS 原始角有了（`hdg=229.20 deg`）。仍不发布航向是对的：解算还只是 float（最优 0.135 cyc 与次优
0.163 cyc 只差 20%，且次优在 124 deg 之外），模糊度没固定。

新的可观测面：`TB:` 日志两行、`STAT time`（走 0183 也能读）、`status.json` 的
`pairkey/pairpps/pairedge/pairlock/pairlok/pairlbad/pairresid/pairemit`，网页原始角度面板
多了“pairing key / 1PPS edge offset / epoch base follows its 1PPS”两行。
主机测试新增 `host_test/hc_timebase_test.c`（5 个测试二进制，语法扫描 15 个源文件）。

- 顺带修：`STAT bus` 里 `cmd=` 少 1（计数器在生成回复之后才加，于是每条回复都少报一条命令）；
  `hc_cfg_t.nmea0183_baud` 由 `uint16_t` 改 `uint32_t`（见坑 37，115200 会被截成 49664）；
  启动横幅与 `config from NVS:` 分开（见坑 38）。
- 上机复验（全部实测，非推断）：
  ```text
  config from NVS: baseline=730 mm  N2K SA=4  NMEA0183=115200 bit/s  declination=-3.0 deg
  navout: NMEA0183 (RS-422) up @ 115200 bps on GPIO40/GPIO39
  COM5 @ 115200:  BAUD0183=115200 (driver currently at 115200 bit/s)
                  STAT bus ... 0183 tx=1 rx=24 cmd=2        (两条命令都计到了)
  net_check: JSON carries both modules' positions and the UART load  PASS
             positions: a1 5.9 m(h) | a2 6.3 m(h) | fix-to-fix 1.9 m @ 229.1 deg (code-level, not the baseline)
             receiver UART load: [4.1, 3.5] kB/s = [35, 30]%  -> ALL CHECKS PASSED
  ```
- 工具：`host_test/0183_listen.py [--baud=NN] COM5 <秒> ["命令"…]`；`board_monitor.py`/`serial_cmd.py`
  的硬复位改走 esptool CLI（见坑 27）。

## 评审整改：P0→P1→P2（`REVIEW_AND_FIX_PLAN.md`，commit `ec64921` + `f498f43`）

装配体转不动，没法做机械标定，所以这一轮只做"不需要转台"的整改：先把评审的四条 P0
全部修掉并加回归测试，再用新增的诊断把 P1 的两个猜想**在真实数据上证伪或证实**。

### P0（全部完成，全部有夹具证明修前坏、修后对）

1. **波长**。`HC_LAMBDA_L5` 写的是 L5 的"频率移位" `1176456000/1e10 = 0.11767`，
   比真值小 **2.165 倍**；BDS B1I（1561.098 MHz）与 GPS L1（1575.42 MHz）差 0.9%，
   之前共用 L1 波长。L5 通道的几何项因此错几十周：浮点永不收敛，而错的最小值落在
   随机方向上——正是 `gnsshd` 在 0..360 乱跳的样子。现在按 `c/f` 写死，并区分
   `0x0020`/`0x0021`（B1I MEO/IGSO 与 GEO）。`hd_sig_is_b1i(0x0420)` 会把 B2a 认成
   B1I，被新测试当场抓住。
2. **按信号分组做双差**（`hd_sig_group()`，组内各选参考星，`ndd = Σ(成员-1)`，
   `MIN_DD_FOR_FIX=4`）。评审"GPS L1 参考与 B1I 卫星组成假双差、残差 15..23 周被剔除"
   的机理用 500 ns 钟差 + 0.35 周 ISB 的多星座夹具复现：修前完全解不出，修后误差
   **0.000 周**。
   顺带纠正评审的一处推断：两套模块各自的链路偏差（夹具里 B2a 差 0.35 周）在组内
   双差里**自己抵消**，不需要"每信号 ISB 状态"；不会抵消的是随频率缩放的**钟差**项，
   而那正是分组要解决的问题。夹具按这个结论写死，防止以后去修错的那一项。
3. **加权 RMS 与备选解同口径**。`eval_cost()` 一并返回参与权重之和，RMS 用
   `sqrt(代价/权重和)`；原来除以双差个数，等于让低信噪比通道把 RMS 虚低 `sqrt(w)`
   （w 下限 0.2 → 虚低 4.5 倍），`FIX_RMS_CYCLES` 形同失效。粗搜格点 5°→3°，
   备选解取"距最好解 20° 以外"的第二小，并且**两个候选都细化到 0.2°**——只细化
   最好解会把 3° 格点量化当成 30 倍的判别力。
4. **`sigma_dd` 定义**。旧 statistic 取单差的历元间差；卫星钟在单差里已经抵消，剩下的是
   两台独立晶振的钟漂。评审看到的 0.2058 cyc 与均匀白噪声 0.2042 的"巧合"就是它。
   现在按 (星,信号) 保存上一历元的**双差**再取差（参考星换了就跳过）。
   夹具：晶振每秒漂 20 ns（单差跳 0.32 周）→ 修后 `sigma_dd = 0.0030 cyc`，与注入的
   0.003 cyc 相位噪声一致。

### P1

- **磁（P1-1）— 评审的软件解释被实测推翻**。`hc_mag_set_reset()` 改成完整的
  SET→采样→RESET→采样→SET，拆出 `field=(M_set-M_reset)/2`（随桥极性反转 = 真磁场）
  与 `bridge=(M_set+M_reset)/2`（不反转 = 电桥零偏，自动扣除）。差分期间临时关
  `AUTO_SR_EN`（开着时芯片自己在每次测量前后加 SET/RESET，拆出来的量没有意义）；
  结束留在 SET 态（停在 RESET 态会一路反号到下一次周期 SET，航向差 180° 且不报错）；
  连续模式下 `T_OUT` 每次测量都刷新，温度不再冻在开机值。
  台架实测：
  ```text
  MAG SET/RESET: field +41.0/+118.5/+86.5 uT | bridge offset -4.2/+8.8/-0.1 uT
  ```
  电桥零偏只有约 10 uT，**150 uT 在桥极性反转后原样留着** → 那是芯片旁边真实存在的
  磁场（本地地磁约 45 uT：X=+41 相符，Y=+118、Z=+87 不符）。下一步是机械的：沿
  模块的 +Y/+Z 方向找镀镍排针/屏蔽罩/钢螺钉/buck 电感/阳台栏杆；**不能**用 CAL 吸收。
- **卫星编号（P1-2）**。求解器内联的 "svid 相等且 sig 相等" 换成纯函数
  `hd_chan_pair()`：按 `(hd_sv_key, 信号组)` 配对，重复键取强的那份，并报告未匹配
  通道的 sv 范围。台架实测 `32 matched | 2 only in a1 (sv 31..34) | no look angle: 0`
  → 漏斗里 paired→look-angle 的丢星已经不是编号映射问题（评审看到的 21→15 来自旧判据
  本身）。Galileo(300+PRN)/QZSS 的 rawx 编号约定这次**没有证据可断言**（当前未匹配范围
  里没有 300+），但一旦两套接收机编号不一致，sv 范围会立刻分成两段——采集手段已就位。
  观察项：某次 a2 报了 `sv=58596` 的通道（远超 400），rawx 合法性过滤可能要收紧。

### P2

- 配对计数只在"任一侧快照变新"时累加（`task_solver` 50 Hz、接收机 1 Hz，之前同一
  历元每秒计 50 次：130 s → 5455）。实测改后每秒 +1；文案改为 `epoch pairs / refused`。
- sky table 的 Az 说明改为"ENU 下相对**真北**的天球方位"；`web_page_check.py` 断言
  页面不得再出现 `body frame` 且必须写明 `true north`。

### 这一轮在台架上看到的 net effect

```text
sigma_dd 0.033..0.045 cyc                 (修前 0.2058，而那其实是钟漂)
DD groups (5): GPS-L1CA x2 | QZS-L1CA x2 | BDS-B1I x3 | QZS-L5 x2 | GPS-L5 x2
ALIGN: GNSS 275.0 deg true  vs  罗盘 283.2 deg true  → 差 -8.2 度   (修前 +124.8 度)
SOLVE: nsat=18 ndd=10 rms=0.149 cyc (2nd 0.176 @ 150 deg) -> float
```

GNSS 搜索角第一次和独立罗盘对上（8° 内，考虑未标定磁 + 未知安装角属合理量级），
这是 P0-1/P0-2 生效的直接证据。仍未 `FIX`：`rms 0.15 cyc` 而 `sigma_dd 0.04 cyc`，
说明残差是**有结构的**（阳台半穹顶多路径；730 mm 是天线外壳距离而非相位心距离），
判别比只有 1.1..1.2 —— 在这种环境下不固定是诚实的结果。

## 7. 硬件/文档勘误（对外要一致）

- `HARDWARE_CHANGES.md` / 原理图把 `VIN_ADC` 接到 `GPIO38`：**ESP32-S3 的 GPIO38 没有 ADC 功能**。
  固件默认 `HC_VIN_ADC_GPIO=8`（ADC1_CH7），且启动时校验；PCBA 改版要挪分压抽头到 GPIO8。
- `FIRMWARE_SPEC.md` §3 已按实测更正 rawx 布局（可变头部、payload 上限、0.1 s 历元、64 通道）。
- 版本情况：`firmware/` 的 M1–M5 代码 + 主机测试 + IDF 补丁已在 commit `e22e53c`；联网调试层
  （`hc_cmd`/`hc_tlm`/`hc_wifi`/`hc_udp`/`hc_web` + `PROTOCOL.md` + `udp_tool.py`/`idf.ps1`）在其后单独提交。
