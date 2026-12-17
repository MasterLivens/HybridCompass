# HybridCompass 调试与配置协议（PROTOCOL.md）

> **本文是固件 `hc_cmd.c` / `hc_tlm.c` / `hc_udp.c` / `hc_web.c` 的对外接口规范。**
> 改这些模块时必须同步改本文，并跑 `sh host_test/run_host_tests.sh`
> （其中 `hc_tlm_test.c` 逐字段锁死报文格式，`hc_cmd_test.c` 锁死命令语法与安全边界）。
>
> 设计目标：开发台上**不用重新编译**就能改参数、看卫星几何、看姿态、看解算健康度；
> 同时保证任何命令都**不能**让设备输出一个不合法的航向（见 §2.1）。

---

## 一、传输层

| 通道 | 方向 | 地址 | 启用条件 |
|---|---|---|---|
| **控制台 REPL** | 双向 | 日志那个口（默认是 S3 原生 USB-Serial/JTAG，`COM6`）敲一行 + 回车 | `CONFIG_HC_CMD_ENABLE_CONSOLE=y`（默认 y） |
| UDP 遥测推送 | 设备 → PC | `CONFIG_HC_UDP_TLM_HOST:CONFIG_HC_UDP_TLM_PORT`（默认 `18100`） | `TLM ON` 且已配 host 且 Wi-Fi 已连上 |
| UDP 命令服务 | PC → 设备 | `udp/CONFIG_HC_UDP_CMD_PORT`（默认 `18101`） | 端口 ≠ 0（`0` = 关闭） |
| Web UI | 浏览器 → 设备 | `http://<设备IP>:CONFIG_HC_WEB_PORT/`（默认 `80`） | `CONFIG_HC_ENABLE_WIFI=y` 且已配 SSID |
| GNSS UART 旁路 | 串口 → 设备 | 在 GNSS1/GNSS2 的 RX 线上发 `$<命令>` + CR | `CONFIG_HC_CMD_ENABLE_UART=y`（默认 n） |
| **NMEA0183（RS-422）口** | 双向 | `GPIO40` TX / `GPIO39` RX，默认 `4800 8N1`（`SET BAUD0183=` 立即生效，不用重启）；台架上就是那个 USB↔TTL 适配器（`COM5`） | 输出侧由 `CONFIG_HC_ENABLE_NMEA0183` 决定；命令侧 `CONFIG_HC_CMD_ENABLE_0183=y`（台架 overlay 打开，出厂默认 n） |

- **控制台是唯一不依赖网络的通道**，也就是“设备走投无路时的把手”：软 AP 角色下设备不在办公网里，
  udp/18101 不可达，这时只有 USB 可谈。`WIFI MODE=STA|AP|OFF`、`SET TXP=`、`TLM HOST=` 全部能在
  `HC>` 提示符下改（存 NVS），不必重编译。**为什么不能靠重编译改角色**：角色存在 NVS，而 NVS 的值
  赢过 `sdkconfig.defaults`，新镜像并不会改回来（实测踩过）。
- 上位机可用 `host_test/serial_cmd.py COM6 "IP" "NET"` 脚本化地敲命令（同一个口，日志与回复混在一起）。
  注意一个现象：**固件不轮询 stdin 时，Windows 往该口 `write` 会超时**（设备不收 OUT 端点，主机会阻塞），
  所以 REPL 关掉时这个口只能读不能写。
- 一个 COM 口同时只能被一个进程占用（`idf.py monitor` / `board_monitor.py` / `serial_cmd.py` 互斥）；
  JTAG（OpenOCD）与这个串口子功能共享同一个控制器，实际使用互斥。想要真正的第二串口：用板上专用 UART
  （NMEA0183 `GPIO40/39`、N2K `GPIO42/41`、GNSS `9/10`、`12/13`）或把 USB↔TTL 接到 `U0TXD/U0RXD`（`GPIO43/44`）。

- **命令的回复回到发送方源端口**，所以 PC 端只要绑定 `18100`，同一个 socket 既收遥测又收命令回复
  （`host_test/udp_tool.py` 就是这么做的）。
- 默认构建把射频驱动编入（`CONFIG_HC_ENABLE_WIFI=y`）且**角色默认 STA**（开机就加入站点网络，
  这样 IP / Web / UDP 这三条调试路径才存在）；若 `CONFIG_HC_WIFI_SSID=""` 则没得加入，
  `NET:` 行显示 `role=STA running=down` 并退避重试。命令服务器总会启动（lwIP 在）。
  需要 RF 干净 / 严格限流的场合用 `CONFIG_HC_WIFI_BOOT_MODE_OFF`（或 `WIFI MODE=OFF`）。
- Wi-Fi 打开方式见 §6。

报文帧格式（设备 → PC）

```
$HC<SET><字段,...>*<2位十六进制XOR校验>\r\n
```

- `SET` = 报文集标识 + 版本数字：`P1`（导航+解算）、`PI`（IMU/磁力计）、
  `LS`（卫星表）、`XB`（总线/RF/资源计数）。
- 校验：`$` 与 `*` 之间所有字节的 XOR（标准 NMEA 算法），因此普通 NMEA 工具能分帧。
- **`nan` 是显式语义**：被安全门抑制的航向、未接的 VIN、未测的温度一律输出字面量
  `nan`，**绝不会**输出看起来合法的 `0.00`。上位机必须把 `nan` 当缺失处理。
- 字段顺序在一个 SET 内**永不移动**；新增字段只能追加在句尾（`$HCLXB` 尾部的
  6 个 RF 字段就是这样加的）。
- 一条 UDP 数据报最多 `HC_TLM_DATAGRAM_MAX = 1200` 字节；装不下时整句**整句丢弃**，
  不会截断成半个字段（`hc_tlm_test.c` 有断言）。
- 数值精度固定：角度 2 位小数、角度速率 3 位、cycle 4 位、距离 1 位小数。

### 1.2 NMEA0183（RS-422）口：既是输出，也是命令通道

这个口平时是**导航输出**（`$HEHDT` / `$HEHDM` / `$HEROT` / `$GNGGA`），但台架上它可以同时当命令行用：
`CONFIG_HC_CMD_ENABLE_0183=y` 时，固件持续排空该口的 RX 环形缓冲，凡是**以已知动词开头**的行都送进
同一个 `hc_cmd_exec()`，回复直接从同一个口的 TX 发回。判据用 `hc_cmd_looks_like_command()`，所以
正常的 NMEA 输入（`$GNGGA,...`）不会被误当命令，别人的 0183 数据流不会意外改配置。

- 接线（台架，裸 TTL）：板 `GPIO40`(TX) → 适配器 `RXD`，板 `GPIO39`(RX) ← 适配器 `TXD`，共地。
  **PCBA 上这两个脚已经接到 `SP490EEN` RS-422 收发器**，别把 TTL 直接怼到 A/B 端子上。
- 为什么需要它：这是除 USB 之外唯一不依赖 Wi-Fi 的双向通道，同时顺手验证 0183 收发两个方向都通。
- 观测计数器：`STAT bus ... | 0183 tx=<导航句> rx=<收到字节> cmd=<已执行命令行>`。
  `cmd` 与 `tx` 分开计数，命令回复不算导航输出。
- 脚本化用法：`python host_test/0183_listen.py COM5 9 "STAT"`（先听几句，再发命令，把收到的每一行打出来）。
- 实测（`COM5` ↔ `GPIO39/40`）：`COM5` 发 `STAT` → 同一口返回 10 行 `STAT ...`（`rx=6 cmd=1`），
  同时 `tx` 计数每秒增加约 21（10 Hz HDT/HDM/ROT + 1 Hz GGA）。
- **4800 会饱和，这不是估计而是算术**：4800 bit/s ≈ 480 B/s，而 HDT/HDM/ROT@10 Hz + GGA@1 Hz
  已经接近上限，一条 700 B 的 `STAT` 回复要 1.5–2 s 才排完（实测行间隔 0.3 s）。
  `SET BAUD0183=` 现在**立即生效**（`uart_set_baudrate()`，先 `uart_wait_tx_done` 再改，避免半字节
  被重新计时打乱），不需要 `REBOOT`：

  ```text
  SET BAUD0183=115200
  I (58850) navout: NMEA0183 line rate set to 115200 bit/s (no reboot needed)
  OK 0183 baud = 115200 applied on the fly, no reboot (line now running at 115200 bit/s)
  ```

  测试阶段台架就设在 **115200**：同一条 `STAT` 回复在 0.4 s 内分块到齐（4800 下要 1.5–2 s），
  `0183_listen.py COM5 12 "STAT pos a1" --baud=115200` 同时看到 `$GNGGA` 与命令回复。
  **出厂默认仍是 4800**（海事标准，船上接到海图机就是它），不要用 115200 去写用户手册。
- **带宽瓶颈不在 GNSS 串口，改接收机波特率也改不了它**。实测（日志 `GNSS bus:`）：

  ```text
  GNSS bus: a1 4.1 kB/s = 36% of 115200 bps | a2 3.7 kB/s = 32% of 115200 bps
  ```

  115200 8N1 的实际字节率是 **baud/10 = 11.5 kB/s**，两台模块各自 3.6–4.3 kB/s，
  占 31–37%，`drop=0 ckerr=0`——还有 ~3 倍余量。而 0183 出口只有 480 B/s，两者差 24 倍。
- **这台接收机不实现 CFG-UART**：`HDSEND ANT=1 CLS=06 ID=00`（CFG-UART 查询）连 ACK 都不回
  （既不是 ACK-OK 也不是 ACK-NAK），所以它的波特率**无法从固件改**。要改只能用 PC 工具对着
  模块改，并同时设 `CONFIG_HC_GNSS_BAUD`（两侧必须同步，否则只会变成 ckerr 计数）。

---

## 二点三、网络里多台设备如何区分

1. **mDNS 主机名自动带 MAC 后缀**：每台出厂即 `hybridcompass-<mac4>.local`；
   `SET HOST=stern` 可钉成 `stern.local`（HOST 允许纯数字开头，mDNS 标签合法），
   `SET HOST=AUTO` 恢复自动。
2. **NAME = 人类标签**：出现在 mDNS 实例名、`status.json` 的 `name`、`ID`、
   `discover.py` 表格里。UDP 遥测流里若多台同网段共用监听端口，用 `status.json`
   的 `mac` 对齐身份（HDT 本身不带源 ID，N2K 侧靠不同 `SET N2KSA=n` 区分）。
3. **发现**：`python host_test/discover.py`（zeroconf 走组播，不受代理 fake-ip
   影响）列出 NAME / mDNS / MAC / IP / 当前航向。

一条 ASCII 行，`\r\n` 结尾（换行可省），大小写不敏感；回复是纯文本行。
**同一个解释器**同时服务 UDP、Web 表单和 GNSS UART 旁路，所以语法只有一处定义。

### 2.1 安全模型（不可动摇）

1. 命令**只改输入量**（基线、安装角、磁偏角、磁校准、推送目标、流重开），
   **不会**重新发布任何航向。航向合法性只由 `solver.c` + `nav_out.c` 决定。
2. 所有 `SET` 先过 `hc_cfg_sanitize()` 再存 NVS：超出物理范围的数值被夹到边界
   （基线 0.02–2.00 m、角度 ±180°、推送速率 ≤20 Hz、`web_port == cmd_port` 自动错开）。
   语法错的值（`SET L=abc`）直接 `ERR`，不会夹带进算法。
3. `SET DEC=` 会把 `declination_set=true`——这是**用户显式承诺**该磁偏角合法，
   是真航向 `HDT`/PGN 127250 Reference=true 的合法前提之一；若不设，真航向继续被抑制。
4. `REBOOT` / `FACTORYRESET` 先回 `OK` 再动作（300 ms 延迟），操作者看到的是确认而不是掉线。

### 2.2 命令总表

| 命令 | 作用 | 生效时机 |
|---|---|---|
| `HELP` | 命令一览 | — |
| `ID` | 固件版本、IDF 版本、基线、N2K SA、复位原因、内部堆、OTA 槽位 | — |
| `CAL REC ON|OFF` | 把原始磁力样本 `$HCMAG,seq,ms,x,y,z` 随遥测流外推到 PC（`mag_record.py` 落盘 `magcal/`） | 运行时开关 |
| `CAL LOAD OFF=x,y,z SC=a,b,c FIELD=n` | 离线拟合结果回写 NVS（幅度有物理合理性闸） | 立即 |
| `MAGSNAP` | 单发一行 `$HCMAG`（轮询式记录用，HTTP 也通） | 立即 |
| `NAME [文本] [HOST=标签]` | 多设备身份：mDNS 名默认 = 编译默认 + MAC 后两字节（`hybridcompass-3734.local`），永不冲突；`NAME 艉机` 设显示名，`HOST=AUTO` 回自动 | 名字即刻进 `status.json`/`ID`；mDNS 实例名重启后刷新（主机名启动即带 MAC，无需重启） |
| `STAT` | 一行一条：解算/漏斗/传感器/GNSS 计数/PPS/总线/网络 | — |
| `CFG` | 全部参数及可直接复制的 `SET` 行 | — |
| `GET <K>` | 读单个参数 | — |
| `SET <K>=<V>` | 写参数（下表），并立即存 NVS | 下一次测量 |
| `SV [ant]` | 当前历元的卫星几何表（El/Az/C/N0/SNR/lock/sigId/相位小数） | — |
| `IMU` | 姿态、角速度、加速度、磁力原始值 | — |
| `SENS` | 九轴型号/地址/温度/读错误计数/SET-RESET 次数 | — |
| `NET` | Wi-Fi 角色/IP/RSSI/信道、Web、UDP 推送与命令端口 | — |
| `LOG [CLEAR]` | 读设备 RAM 日志环（开机起的全部 ESP_LOG），或清空 | — |
| `WS [HZ=n]` | 网页 WebSocket 推送速率 0/1/2/5/10/20 Hz | 立即 |
| `IP` | 同 `WIFI STATUS`：角色、实际在跑的角色、IP/掩码/网关/MAC/信道/RSSI、AP 已连入的站点 | — |
| `CAL START \| STOP \| STATUS` | 3-D 磁校准（等价于长按 BOOT） | 立即开始/结束 |
| `REINIT SENS \| GNSS \| ALL` | 见 §5 | 立即 |
| `TLM [HOST= PORT= RATE= ON \| OFF \| STATUS]` | 推送目标与速率 | 立即（并持久化） |
| `WIFI [MODE=STA\|AP\|OFF SSID= PASS= SIP= APSSID= APPASS= APCH= TXP= ON \| OFF \| RECONNECT \| STATUS]` | 见 §六：角色与凭据都是运行时的 | 立即（并持久化） |
| `LOG LEVEL=<none\|error\|warn\|info\|debug\|verbose>` | 日志等级 | 立即 |
| `SAVE` | 把当前 RAM 里的参数写 NVS | — |
| `FACTORYRESET` | 擦 NVS + 重启（回到编译期默认值） | 立即 |
| `REBOOT` | 重启 | 立即 |

### 2.3 参数键（`SET` / `GET` / `CFG`）

| 键 | 单位 | 含义 | NVS 键 | 边界 |
|---|---|---|---|---|
| `L` | mm | 双天线相位中心基线长 | `bl` | 20–2000（夹取） |
| `HOF` | deg | 基线→船艏方向的安装零偏（正=基线在参考方向左/负=右） | `hofs` | ±180 |
| `MYAW` | deg | 磁力计 X 轴与参考方向的偏航安装角 | `myaw` | ±180 |
| `MRR` | deg | IMU 板安装横滚零偏 | `mroff` | ±30 |
| `MRP` | deg | IMU 板安装俯仰零偏 | `mpoff` | ±30 |
| `DEC` | deg | 磁偏角（东正西负；武汉约 `-3.0`） | `dec` | ±180 |
| `SSID` / `WPASS` / `SIP` | 文本 | STA 角色：要加入的名/密码/静态 IP（空=不配/DHCP） | `ssid`/`wpass`/`sip` | 截断到字段长 |
| `APSSID` / `APPASS` / `APCH` | 文本 / 信道 | 软 AP 角色：名/密码（空=开放，仅台架）/信道 | `apssid`/`appass`/`apch` | `APPASS` 空或 ≥8；`APCH` 1–13 |
| `UDPH` | 文本 | 遥测目标 IP（空=AP 角色下自动选第一个连入站点） | `udph` | 40 字符 |
| `UDPP` / `WEBP` / `CMDP` | 端口 | 推送端口 / Web 端口 / 命令端口 | `udpp`/`webp`/`cmdp` | 1–65535；`WEBP==CMDP` 会被挪开 |
| `UDPR` | Hz | 推送速率 | `udpr` | 1–20（立即生效） |
| `TXP` | 0.25 dBm 档 | 射频最大发射功率（0=驱动默认） | `wtxp` | 8–84（立即生效） |
| `BAUD0183` | bit/s | NMEA0183（RS-422）口波特率 | `nmbd` | 1200–115200；**立即生效**（`uart_set_baudrate`） |

端口类参数（`UDPP`/`WEBP`/`CMDP`）改动会写 NVS，但要 **`REBOOT`** 才生效（socket 已经绑定）；
速率（`UDPR`、`BAUD0183`）与发射功率是立即生效。`GET BAUD0183` 会同时回 NVS 值和**驱动当前真实速率**，
因为这两者曾经不一致（`uint16_t` 把 115200 截成 49664）：

```text
GET BAUD0183
BAUD0183=115200 (driver currently at 115200 bit/s)
```

启动日志也分两行：横幅只说 Kconfig 默认，`hc_cfg_load()` 之后一行说本次真正生效的值——
```text
I (6587) app:  baseline=730 mm  N2K SA=4  NMEA0183=4800 bit/s (Kconfig defaults)
I (6630) app:  config from NVS: baseline=730 mm  N2K SA=4  NMEA0183=115200 bit/s  declination=-3.0 deg
I (6794) navout: NMEA0183 (RS-422) up @ 115200 bps on GPIO40/GPIO39
```
`GET` 不会把密码吐出来：`GET WPASS` / `GET APPASS` 只回 `set (not echoed)`。

数值文法：`-?数字(.数字)?`，**值里不能有空格**；`SET L = 730`（空格在 `=` 两边）是错的，
`SET  L=730`（`SET` 与键之间多个空格）可以。

### 2.4 回复格式

- `OK <改了什么>` / `ERR <原因>` / 查询类直接是数据行。
- 回复长度上限 `HC_CMD_REPLY_MAX = 1200` 字节（保证一报一发）；
  装不下时尾部追加 ` [trunc]`，且**永远** NUL 结尾（`hc_cmd_test.c` 在 1..64 字节缓冲区上逐一验证）。
- 未知命令 → `ERR unknown command - send HELP`。

### 2.5 PC 端用法（推荐 `host_test/udp_tool.py`）

```bash
# 1) 看遥测（绑定 18100，自动校验 XOR）
python host_test/udp_tool.py listen

# 2) 发命令并立刻看效果
python host_test/udp_tool.py cmd 192.168.1.55 STAT
python host_test/udp_tool.py cmd 192.168.1.55 SET MYAW=69.8
python host_test/udp_tool.py cmd 192.168.1.55 "TLM HOST=192.168.1.20 PORT=18100 RATE=5 ON"

# 3) 边看边发
python host_test/udp_tool.py mon 192.168.1.55

# 4) 只看卫星表 + 导航行
python host_test/udp_tool.py sky 192.168.1.55
```

无 Python 时可用 `netcat`：

```bash
echo 'STAT' | nc -u -w1 192.168.1.55 18101
```

---

## 二点四、磁校准只转一次：样本落盘 + 离线再拟合

60 秒全姿态旋转是体力活，转一次的原始样本必须留在 PC：

```
设备端 CAL REC ON  →  PC: python host_test/mag_record.py --udp <PC_IP>
                     （或零配置：--http http://<IP>/ 以 10 Hz 拉 MAGSNAP）
设备端 CAL START … 转 … CAL STOP   ← 设备当场照常拟合存 NVS
事后任意时刻：      python host_test/mag_fit.py magcal/mag_xxx.csv [--apply <IP>]
```

`mag_fit.py` 用与固件完全相同的 min/max 椭球数学（`hc_cfg.c`），可反复重新拟合、
对比质量，`--apply` 或粘 `CAL LOAD ...` 一行回写设备 NVS。
样本文件在 `host_test/../magcal/`（已 gitignore）。

## 三、遥测报文（设备 → PC，默认 5 Hz）

推送节奏：每次 1 条 `$HCLP1` + 1 条 `$HCLPI`；每 2 次加 1 条 `$HCLXB`；
每 5 次加卫星表 `$HCLS`（≈1 Hz；一个报装不下 20 多行，所以每次只推**天空的一半**，
窗口轮转，2 s 内所有 SV 都会出现一次；每句 4 行）。

### 3.1 `$HCLP1` — 导航 + 解算质量（28 字段）

| # | 字段 | 说明 |
|---|---|---|
| 1 | `seq` | 推送计数（同时是 `$HCLS` 的分组 id） |
| 2 | `t_ms` | 开机至今毫秒 |
| 3 | `valid` | 航向是否已发布（安全门结论） |
| 4 | `fix` | 载波相位是否 FIXED |
| 5 | `magvalid` | 磁链是否合法（校准+干扰+姿态） |
| 6 | `decset` | 磁偏角是否已显式设定 |
| 7 | `src` | 航向来源枚举（0 无 / GNSS / MAG / EKF 保持） |
| 8 | `hdg_true` | 真航向 deg（被抑制时 `nan`） |
| 9 | `hdg_mag` | 磁航向 deg |
| 10 | `rot` | 角速率 deg/s |
| 11 | `roll` | 横滚 deg（含 `MRR` 修正） |
| 12 | `pitch` | 俯仰 deg（含 `MRP` 修正） |
| 13 | `rms` | 固定解残差 RMS cycle |
| 14 | `dd_sigma` | 双差相位噪声 sigma cycle（开发台两独立钟约 0.20） |
| 15 | `worst` | 残差剔除后最差残差 cycle |
| 16 | `nsat` | 参与解算卫星数 |
| 17 | `ndd` | 双差观测量数 |
| 18 | `nchan` | 本历元原始通道数 |
| 19 | `nin` | 残差剔除后内点数 |
| 20 | `nout` | 被剔除的离群通道数 |
| 21 | `maghdg` | 磁力计倾角补偿后航向 deg（诊断用，未过安全门也照发） |
| 22 | `B` | 磁场模 uT（武汉量级应 45–60） |
| 23 | `magT` | 磁力计结温 °C |
| 24–28 | `ch funnel` | `raw → snr/lock → paired → look-angle → above mask` 计数 |

### 3.2 `$HCLPI` — 姿态与传感器原始量（11 字段）

`roll,pitch, gyro[0..2](rad/s 内部量纲), acc[0..2], mag[0..2](uT)`
（用于在 PC 上离线复算倾角补偿，判断是不是安装角问题。）

### 3.3 `$HCLS` — 卫星几何（每句最多 6 行、实际用 4 行；行与行之间用 `;` 分隔）

```
$HCLS,<seq>,<group>,<nsv>,<sv>,<el>,<az>,<cno>,<snr>,<lock>,<sigId>,<carr_frac>,<pr_km>[;<下一行 9 列>]*<CS>
```

- **切分顺序**：先去掉 `$HCLS,seq,group,nsv,` 这 3 个头字段，**再按 `;` 分行**，行内按 `,` 分 9 列。
  先按 `,` 切全文会破坏行结构（`udp_tool.py` 曾经这么错过，现由
  `host_test/tlm_roundtrip_test.py` 抓）。
- `;` 只在行**之间**出现，最后一行后不带 `;`（带了会被读成一个空行）。
- `el`/`az`：来自 `0x01 0x30`，**天线体坐标系**（`az` 是相对天线艏向 ±180°，不是真方位）。
- `cno`：`0x01 0x30` 的 C/N0；`snr`：`0x02 0x57` 的载噪比（`255/0` 类哨兵已过滤）。
- `lock`：锁定计数器（solver 对 `>127` 的通道不信任）。
- `carr_frac`：载波相位小数部分（cycle），是判断相位质量最直观的量。
- `nsv` 是本窗口总星数，`group` 是窗口序号（同一 `seq` 内递增，2 s 内全天空轮完）。

### 3.4 `$HCLXB` — 总线 / RF / 资源（28 字段）

`rx_bytes[2], raw_epochs[2], ckerr[2], drop[2], n2k_tx, n2k_err, nmea0183_tx,
imu_err, mag_err, pps_edges[2], pps_jitter_ns[2], pps_skew_ns, vin_V,
stack_free_words, wifi_rssi, web_clients, n_chan[2], best_cno[2], best_snr[2]`

- `vin_V = nan` 表示船电采样未启用（开发台默认如此）。
- `stack_free_words`：三个核心任务里最小的栈高水位（字）。
- `best_cno` / `best_snr`：两副天线各自的最佳 C/N0 与 SNR——**先判断 RF 再判断算法**。

---

## 四、Web UI

| 路径 | 内容 |
|---|---|
| `GET /` | 单页 UI：航向、解算质量、姿态/传感器、卫星表、命令输入框 |
| `GET /status.json` | 上述数据的 JSON（缺字段一律 `null`，不是 `0`） |
| `GET /cmd?c=<URL 编码的一行命令>` | 执行一条命令，回 `text/plain`（与 UDP 完全同一解释器） |

页面每 1 s 轮询 `status.json`；无 WebSocket、无服务端推送，RAM 代价可忽略。
打开页面**不能**让设备发布它本来会抑制的航向（见 §2.1 第 1 条）。

### 4.1 两台模块各自的定位（debug）

`posa` / `posb` 是两台 GNSS 模块各自的 `NAV-POSLLH` fix：
`[lat, lon, hMSL, hEll, hAcc, vAcc, age_ms]`；缺 fix 时是 `null`，绝不填一个看着像的 0。
`f2f = [距离 m, 方位 deg]` 是这两个 fix 之间的差 —— **它是诊断量，不是基线**：730 mm 基线上两次独立
code 级定位差 1.9–5 m（实测 `1.9 m @ 229.1 deg`），这正是航向必须来自载波相位、而不是坐标相减的原因。
页面上这句话是写出来的，不是靠读文档才知道。

- `GET /` 与 `GET /status.json` 都带 `Cache-Control: no-store`。**这条不是装饰**：固件刷完之后，
  浏览器如果拿的还是旧页面，新字段（卫星表、位置行）永远不会出现，实测浪费过一轮排查。
- 位置行（`#pos`）来自接收机自己的定位（§七）：`position 22.709614, 114.389175 ± 5.4 m, alt 132.1 m MSL, 516 ms old`；
  没有定位时明确写 `no position fix from the aft antenna (the 0183 port stays silent)`。
- 卫星表为空时不是留白，而是给出原因行：`no rows: the receiver sent no look angles` + 当时的 `raw=/geo=` 计数。
- 取数失败时页顶显示失败次数和检查方向：`no data from the device (N fetch failed - check the radio link: NET)`
  （台架 Wi-Fi 只有 −76 dBm 左右，轮询会随机失败，所以这一行必须自己说清楚）。
- `status.json` 里与位置相关的字段：`lat`、`lon`、`alt`(MSL)、`acc`(水平)、`posage`(ms，`-1`=无)。
  注意卫星表里的方位角是**天线体系（body frame）**的，不是真北方位角。

### 4.1.1 历元配对的判据：1PPS，而不是接收机自己的历元计数

两台模块的 1PPS 已飞线到 `GPIO11` / `GPIO14`。配对判据在 `main/hc_timebase.c`（纯 C，主机可测），
两条都必须成立：

1. 两块 raw 观测挂在**同一次本地捕获的 1PPS 边沿**上：按**捕获时刻**比，容差 20 ms
   （800 m/s 的最快卫星 × 20 ms = 16 mm = 0.084 L1 周期；隔壁那一秒差 1000 ms，超容差 50 倍）；
2. 每台的 rawx 时间基被证明跟着**自己的**秒脉冲走：`Δt_epoch == Δ(边沿数)`，容差 5 ms，
   累计 ok/bad，≥8 次且最近一次合格才算锁上。

`STAT` 里新增两行（0183 口也能读，控制台不在时就用它）：

```text
STAT time pair=ok key=1PPS dt_1pps=+0.005 ms edge_diff=0 dt_epoch=+700.0 ms (63 epoch pairs / 4 refused)
STAT time epoch-base a1 follows its 1PPS (21 ok / 0 bad, resid +0.0 ms, block +248 ms after pulse)
              a2 follows its 1PPS (21 ok / 0 bad, resid +0.0 ms, block +200 ms after pulse)
```

两个计数是**历元次数**，不是调用次数：`task_solver` 跑 50 Hz 而接收机只出 1 Hz，之前同一个
历元每秒被计 50 次（130 s 跑出 5455“配对”，`paired/refused` 比值因此毫无意义）。现在只在
任一侧的快照变新时累加；名字也从 `paired` 改成 `epoch pairs`，真正的**通道数**在 solver 的
`channel pairing: N matched` 一行里。

`status.json` 相应键：`pairkey`、`pairpps`、`pairedge`、`pairlock[]`、`pairlok[]`、`pairlbad[]`、
`pairresid[]`、`pairemit[]`。`edge_diff` 是诊断量：两台的上电时刻不同，计数差 100 完全正常
（实测过 a1 45 vs a2 149），**不能**用它判同一秒。

### 4.2 原始角度面板（调试用，每个传感器一行）

页面上半部是**发布结果**（`HDG`，经过 §2.1 安全门），紧接着是 **Raw angles** 表：
每个传感器**自己测到的角**，不门限、不融合、不加安装偏移。它们**不是输出**，
但它们是台上用来回答"卫星测的角是多少、磁罗经测的角是多少、两者差多少"的地方。

| 字段 | 含义 |
|---|---|
| `gnsshd` / `gnsspt` | 载波相位基线搜索的**最佳候选**方位/倾角（真北系）。**解算只是 float 时它也有值** —— 这正是它与罗盘对比的意义 |
| `fix` | 该候选是否已通过 AR 确认（`FIXED` / `float`） |
| `rms` | 最佳候选的 mod-1 残差 rms（周） |
| `gnss2rms` / `gnss2sep` | 次优候选的 rms、以及它离最佳候选多少度 —— **分离度小而 rms 差别小 = 模糊度未定，角度不可信** |
| `gnssar` | 最近一次通过 AR+确认门的艏向（`null` = 从未） |
| `gnssbasis` | `hdgdiff` 是根据 `accepted fix` 还是 `best candidate` 算的 |
| `gnssage` / `magage` / `imuage` | 各自样本的龄期 ms（`-1` = 从未收到） |
| `maghdg` | 磁力计倾角补偿后的**磁北**原始艏（未校准也给） |
| `magdec` / `maghdgtrue` | 磁偏角、以及换算后的真北艏（仅诊断） |
| `hdgdiff` | `GNSS - 罗盘`，与日志 `ALIGN:` 同一个数（安装偏差就是一个数） |
| `pairwhy` / `pairdt` / `pairage1/2` / `pairch` / `paircnt` | 配对为何成功/失败（日志 `PAIR:` 同一组数） |
| `itowdiff` | 两台接收机导航时间的差（日志 `TIME:`）—— 与 `pairdt` 对比就能区分
  "时间没同步"和"rawx 历元基准各自自由" |

**NaN 规则**：没测过就是 `null`/`nan`，绝不会给一个看上去合理的 `0.00`（`hc_solver_diag()` 将未测
字段置 NaN，`solver_test.c` 直接断言）。一次上电后的前几十秒里 `gnsshd=nan` 而`maghdg` 有值，
这是如实报告，不是零度艏向。

---

## 五、初始化 / 重新初始化语义

| 命令 | 做什么 | 明确不做 |
|---|---|---|
| `REINIT SENS` | 重新扫描 I2C、重新探测 IMU/磁力计、重新写寄存器 | 不清除磁校准结果 |
| `REINIT GNSS` | 对两副天线各发一次「关流→120 ms→开流」，重发 `0x02 0x57` / `0x01 0x30` 配置帧 | 不改 UART 引脚/波特率 |
| `REINIT`（裸）或 `REINIT ALL` | 上面两者都做 | — |
| `TLM ...` | 立即改推送目标；推送任务重开 socket（无需重启） | 不改 Wi-Fi |
| `WIFI ...` | 存凭据 + `esp_wifi_set_config` + 重连（无需重启） | — |

TWAI（NMEA2000）与 1PPS 捕获**故意不提供运行时 reinit**：它们的失败模式是
「根本起不来」，重启是最诚实的恢复路径，避免在航行中途出现半初始化的总线。

---

## 六、Wi-Fi 角色：运行时切换（STA / 软 AP / 关闭），不必重编译

**默认规则（先记住这一条）**：配置过网络（NVS 里有 `wmd`/`wpass`）的设备，开机就是 ON，
角色取 NVS，缺省是 STA。`WIFI OFF` **默认只静音本次开机**，不写 NVS；要让“关机后也不开射频”
成立必须写 `WIFI OFF SAVE`。这样任何一次为省电/为 RF 干净而做的关闭，都不会把设备变成
“重启之后没有 IP、没有 80 端口、UDP 也连不上”的哑巴。

```text
WIFI OFF                      本次开机静音；NVS 角色保持（实测）
OK radio silenced for THIS boot; configured role stays STA and is still in NVS -
a reboot brings the network back. 'WIFI ON' now, or 'WIFI OFF SAVE' to make it stick
WIFI STATUS                   role=OFF running=OFF ... ap_clients=0
      <- silenced this boot ('WIFI OFF'): the configured role is still stored, 'WIFI ON' restores it
WIFI ON                       解除静音（角色不变）
WIFI MODE=OFF SAVE            真的要持久关闭时才用
```

代码里 `g_cfg.wifi_mode` 是**存储角色**（总是写 NVS），`g_cfg.wifi_silenced` 是**本次开机的静音标**
（永远不写 NVS）；两者合成 `hc_cfg_wifi_role()`，所有读“现在该跑什么角色”的地方都用后者。

编译期只需要 `CONFIG_HC_ENABLE_WIFI=y`（默认构建已经编入射频驱动，且**角色默认 STA**；
RF 干净 / 功耗严格时用 `CONFIG_HC_WIFI_BOOT_MODE_OFF`）；角色、SSID、AP 名/密码/信道、发射功率
全部是运行时参数，改完存 NVS：

```text
WIFI MODE=STA SSID=LivensOffice2 PASS=xxxx        # 加入路由器，IP 交给 DHCP
WIFI MODE=AP APSSID=HCbench APPASS=bench1234 APCH=6   # 设备自建网络（台架最常用）
WIFI MODE=OFF                                    # 关射频（RF 干净测量 / 功耗）
IP                                              # 角色 + 实际在跑的角色 + IP/掩码/网关/MAC/信道/RSSI/AP 站点
```

要点：

- **`MODE=` 比句尾的 `ON` 优先**。曾经 `WIFI MODE=AP ... ON` 里的 `ON` 会把角色打回“上一个角色”
  并回答 `OK`——只在设备上暴露、主机测试没发现（因为测试从 OFF 起步）。现在 `ON` 只在不与
  `MODE=` 同句时用来“保持已有角色”。
- 软 AP 角色下设备固定 `192.168.4.1`：Web 是 `http://192.168.4.1:80/`，命令仍是 udp/18101，
  `IP` / `WIFI STATUS` 会列出已连入的站点（IP/MAC/RSSI）——笔记本连上之后没有别的办法找到自己的地址。
- AP 角色且没设 `TLM HOST=` 时，遥测自动推给**第一个连入设备 AP 的站点**；
  若 NVS 里存着当 STA 时记下的办公网地址，AP 角色下会自动忽略它并打一条 WARN（`TLM HOST=` 清空）。
- `CONFIG_HC_WIFI_BOOT_MODE_{STA,AP,OFF}` 只是**出厂角色**；一旦 `WIFI MODE=` 写过，NVS 里的值赢。
  改编译期角色要同时删掉生成的 `sdkconfig.local`（`SDKCONFIG_DEFAULTS` 只填充缺失项，不会覆盖已有项）。

实测（开发板 + 双 USB 供电，阳台，2.4 GHz）：

| 场景 | 结果 |
|---|---|
| STA 加入 2.4 GHz 路由器（DHCP） | 关联成功，`192.168.6.164`，RSSI ≈ −70 dBm；Web + UDP 命令 + 遥测全部通过（见下） |
| 首次关联返回 reason 201 | 15 s 退避后自动重试成功 |
| `TXP=84`（21 dBm）软 AP | 射频启动后 ~1 ms 内 **brown-out** 复位 |
| `TXP=60`（15 dBm）软 AP | 同样 brown-out：AP 是连续 beacon 且无 modem sleep，平均电流比突发式 STA 高 |
| `TXP=40`（10 dBm）软 AP | 稳定：`NET: role=AP running=AP ip=192.168.4.1 ch=6` 持续无复位 |

- **brown-out 自动保护**：连续 3 次“射频已武装却因 brown-out 复位”→ 本次启动**不武装射频**，
  日志写清原因与恢复办法。**角色不会被清空**（早期版本会存成 OFF，结果一次瞬时供电问题
  就变成了“设备把网络忘掉了”，而 STA 本应是常配置）——保护靠的是连续复位的计数，不是角色。
  计数器留在 1，下一次启动会自动再试一次；`WIFI ON` 当场就能重新武装。
  判据是启动日志里的 `reset reason: BROWN-OUT: the supply sagged (9)`，不是“普通重启”——
  空闲的热点/没人连的 AP 不会被计成失败。
- **运行时改角色会把背下的 IP 服务一起带上/带下**：`WIFI MODE=STA … ON` 会顺带
  `hc_web_start()`（回 `web server started on port 80`），`WIFI MODE=OFF` 会 `hc_web_stop()`。
  早期版本只在启动路径里拉起 httpd，于是“开机角色 OFF → 事后用命令武装”的设备有 IP、有链路，
  但 `http://…` 连不上，`NET` 里只是 `web=down port=80`，看起来像服务器坏了而不是没起。
  现在两条都实测过：`OFF` 后 `curl` 连不上、`STA ON` 后 HTTP 200。
- **台架网络自检**：`python host_test/net_check.py <设备IP> 8` 一次跑完命令服务、遥测（校验和+字段布局）、
  卫星分组重组、Web `/status.json`、`/cmd`、404，并核对 Web 与 UDP 的航向一致——而且要求两边
  **要么同时发布、同时抑制**（JSON `null` / UDP `nan`），一边有数一边没数算 FAIL；
  原始角度那组键（`gnsshd maghdg maghdgtrue hdgdiff pairwhy pairdt itowdiff …`）必须始终存在。
- **仍未确认**：笔记本 `netsh wlan show networks` 里看不到 `HCbench`，而设备侧确认 AP 已 up、ch=6、SSID 正确、
  无复位。下一步用手机的热点列表做第三方验证：手机也看不到 → 设备侧发射问题；手机看得到 → 该网卡/驱动过滤。

---

## 七、接收机位置：从二进制 NAV-POSLLH 拿，不靠 NMEA

HD8040D（实测固件 `3.1509.dcaae6`）**不接受**打开 NMEA 输出：所有 `CFG-MSG`（class `0x0E`）都是 ACK-NAK。
但它本来就按 1 Hz 输出自己的定位，所以经纬度走二进制：

| class/id | 长度 | 内容（实测） |
|---|---|---|
| `01/02` | 28 B | **NAV-POSLLH**：`iTOW(u32 ms)`、`lon(i32,1e-7°)`、`lat(i32,1e-7°)`、`height(i32,mm)`、`hMSL(i32,mm)`、`hAcc(u32,mm)`、`vAcc(u32,mm)` |
| `01/01` | 20 B | NAV-POSECEF（ECEF，mm） |
| `01/30` | ~600 B | NAV-SVINFO（伪距 + 高度角/方位角，卫星表就是它） |
| `02/57` | ~2300 B | RXM-RAWX（载波相位原始观测量） |
| `0A/04` | 32 B | MON-VER（版本串，`CFG-VER` 的回复） |

- 解码在 `hd_parse_posllh()`（纯函数，主机测试用真实字节）。
  **为什么知道布局是对的**：这两副天线的字节解出来是 `22.70961°N 114.38917°E`、椭球高 130 m、
  `hAcc` 6 m，与阳台位置和已知大致坐标一致；`01/01` 的 ECEF 也自洽。
- 范围检查不是装饰：全零（无定位）和越界（单 bit 翻转能把纬度推到 210°）一律拒绝，
  主机测试里有这两种断言。
- 使能帧在 `hc_gnss_enable_stream()` 里（`0x01 0x02` @1 Hz）与 RAWX/SVINFO 一起发。
  接收机的默认消息集里本来就有它，但这套配置只存在接收机 RAM 里，掉电会丢，所以每次开机都发。
- 出口：
  * 日志 `POS: a1 ... | a2 ...`（每 10 s，两边各自的新鲜度 `ms`）；
  * 命令 `STAT pos a1|a2`（椭球高 / MSL / `hAcc`/`vAcc` / 龄期）；
  * Web 位置行 + `status.json` 字段；
  * **0183 口的 `$GNGGA`**：由 `hd_build_gga()` 现搭（见下）。
- `GGA` 字段是诚实的：`quality=1`（单点定位——这套消息里没有任何字段能证明它是差分或 RTK，
  所以不敢报 4/5）；**`HDOP` 留空**（`01/21` 虽然按 1 Hz 在发，但字节解不出 u-blox DOP 结构，
  没有可验证的值就不填一个看起来合理的），设备自己的 `hAcc` 改在 Web/命令里报；
  时间字段用 `iTOW − 18 s`（2017-01-01 起的 GPS−UTC 跳秒；这台接收机的 `NAV-UTC`（`01/09`）被 NAK，
  读不到真跳秒，所以它是常量，写在 `HD_GPS_LEAP_MS`，将来多一秒就改这一行）。
- GGA 只在**定位刷新时发一次**（1 Hz），不按 HDT 的 10 Hz 复读：同一个坐标每秒贴 10 遍会把航向句淹没
  （实测踩过，`s_gga_new` 就是为此存在）。
- 位置**不受航向安全门约束**：经纬度不是航向。但“没有定位就没有 GGA”仍然成立——陈旧坐标比缺失更坏。

---

## 八、参数持久化对照（NVS）

| NVS 键 | 内容 | 谁写 |
|---|---|---|
| `bl hofs myaw mroff mpoff dec` | 几何/安装/磁偏角 | `SET`、长按 BOOT 校准流程 |
| `mogx mogy mogz mscx mscy mscz mcal` | 磁校准偏置/标度/有效标志 | `CAL STOP` |
| `n2ksa nmbd` | N2K 源地址、NMEA0183 波特率 | 编译期默认（运行时改需重启） |
| `ssid wpass sip wfe` | STA 凭据、静态 IP、Web 使能 | `WIFI` / `SET` |
| `wmd apssid appass apch wtxp wtri` | Wi-Fi 角色（0=关 1=STA 2=AP）、软 AP 名/密码/信道、最大发射功率、brown-out 连续计数 | `WIFI MODE=` / `SET` / 启动保护 |
| `udph udpp udpr udpe cmdp webp` | 推送目标/端口/速率/使能、命令端口、Web 端口 | `TLM` / `SET` |

`FACTORYRESET` 擦掉以上全部，回到 Kconfig/`sdkconfig.defaults` 的编译期值。

### 2.3 免 USB 的三条网络调试路

1. **mDNS**：设备固定宣告 `http://hybridcompass.local/`（`_http._tcp`），
   换热点/换 IP 都不用重新发现。（注意：手机热点常拦 mDNS 组播；
   跑 Clash 等代理的电脑会把 `.local` 解析成 fake-ip——把 `*.local`
   加进 fake-ip-filter 或直连设备 IP。）
2. **`GET /log?since=<seq>`**（Web）或 `LOG`（任意命令通道）：
   设备把每条 ESP_LOG 镜像进 16 kB RAM 环（`HC_LOG_RING_KB`），
   溢出丢最旧并计数。网页 Logs/follow 面板直接滚动看。
3. **`/cmd?c=...`**（Web）+ UDP 18101：与控制台同一解释器同一语法。
