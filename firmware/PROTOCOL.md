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
| UDP 遥测推送 | 设备 → PC | `CONFIG_HC_UDP_TLM_HOST:CONFIG_HC_UDP_TLM_PORT`（默认 `18100`） | `TLM ON` 且已配 host 且 Wi-Fi 已连上 |
| UDP 命令服务 | PC → 设备 | `udp/CONFIG_HC_UDP_CMD_PORT`（默认 `18101`） | 端口 ≠ 0（`0` = 关闭） |
| Web UI | 浏览器 → 设备 | `http://<设备IP>:CONFIG_HC_WEB_PORT/`（默认 `80`） | `CONFIG_HC_ENABLE_WIFI=y` 且已配 SSID |
| GNSS UART 旁路 | 串口 → 设备 | 在 GNSS1/GNSS2 的 RX 线上发 `$<命令>` + CR | `CONFIG_HC_CMD_ENABLE_UART=y`（默认 n） |

- **命令的回复回到发送方源端口**，所以 PC 端只要绑定 `18100`，同一个 socket 既收遥测又收命令回复
  （`host_test/udp_tool.py` 就是这么做的）。
- 默认构建 `CONFIG_HC_ENABLE_WIFI=n`：命令服务器仍会启动（lwIP 在，但没有 IP 通路），
  遥测推送因链路不通而暂停，状态见日志 `NET:` 行。
- Wi-Fi 打开方式见 §6。

### 1.1 报文帧格式（设备 → PC）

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

---

## 二、命令接口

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
| `ID` | 固件版本、IDF 版本、基线、N2K SA、复位原因、内部堆 | — |
| `STAT` | 一行一条：解算/漏斗/传感器/GNSS 计数/PPS/总线/网络 | — |
| `CFG` | 全部参数及可直接复制的 `SET` 行 | — |
| `GET <K>` | 读单个参数 | — |
| `SET <K>=<V>` | 写参数（下表），并立即存 NVS | 下一次测量 |
| `SV [ant]` | 当前历元的卫星几何表（El/Az/C/N0/SNR/lock/sigId/相位小数） | — |
| `IMU` | 姿态、角速度、加速度、磁力原始值 | — |
| `SENS` | 九轴型号/地址/温度/读错误计数/SET-RESET 次数 | — |
| `NET` | Wi-Fi/IP/RSSI、Web、UDP 推送与命令端口 | — |
| `CAL START \| STOP \| STATUS` | 3-D 磁校准（等价于长按 BOOT） | 立即开始/结束 |
| `REINIT SENS \| GNSS \| ALL` | 见 §5 | 立即 |
| `TLM [HOST= PORT= RATE= ON \| OFF \| STATUS]` | 推送目标与速率 | 立即（并持久化） |
| `WIFI [SSID= PASS= SIP= ON \| OFF \| RECONNECT \| STATUS]` | 见 §6 | 立即（并持久化） |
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
| `SSID` / `WPASS` / `SIP` | 文本 | Wi-Fi 名/密码/静态 IP（空=不配/DHCP） | `ssid`/`wpass`/`sip` | 截断到字段长 |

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

## 六、启用 Wi-Fi / Web / UDP（第一次必须编译期配 SSID）

```bash
# 1) 把 SSID/密码写进 sdkconfig.wifi.defaults（或直接 menuconfig）
# 2) 用独立的 sdkconfig + 独立 build 目录，避免污染默认（关 Wi-Fi）构建：
powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action flash -Port COM6 -Overlay wifi
# 3) 看日志里的 "got IP ... the Web UI is on http://<IP>/", 然后浏览器打开该地址
```

- 覆盖文件是**追加**式：`-D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.wifi.defaults"`。
  只传覆盖文件会丢掉 16 MB flash 与自定义分区表，`idf.py` 会造出 2 MB 镜像——`idf.ps1` 已避免这个坑。
- 连上之后，换 AP 不必重烧：`WIFI SSID=新名 PASS=新密码 ON`（存 NVS）。
- **功耗红线**（SPEC §2.3）：Wi-Fi 发射突发 480–560 mA。开发板从 USB 取电时，
  若关联质量差（RSSI 低）导致发射占空比升高，可能把板子拉复位；
  出现「关联成功日志之后开始复位」就是这个问题——把 AP 拉近或换 ≥1 A 供电。

---

## 七、参数持久化对照（NVS）

| NVS 键 | 内容 | 谁写 |
|---|---|---|
| `bl hofs myaw mroff mpoff dec` | 几何/安装/磁偏角 | `SET`、长按 BOOT 校准流程 |
| `mogx mogy mogz mscx mscy mscz mcal` | 磁校准偏置/标度/有效标志 | `CAL STOP` |
| `n2ksa nmbd` | N2K 源地址、NMEA0183 波特率 | 编译期默认（运行时改需重启） |
| `ssid wpass sip wfe` | Wi-Fi 凭据、静态 IP、启用标志 | `WIFI` / `SET` |
| `udph udpp udpr udpe cmdp webp` | 推送目标/端口/速率/使能、命令端口、Web 端口 | `TLM` / `SET` |

`FACTORYRESET` 擦掉以上全部，回到 Kconfig/`sdkconfig.defaults` 的编译期值。
