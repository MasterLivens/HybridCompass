# test_jig — 独立 ESP32-S3 罗经测试治具控制器（第一阶段：远程 Web 调试）

这是与罗经主固件 `firmware/` 完全独立的第二个 ESP32-S3 工程，用于驱动 ZDT X42S
闭环步进电机 + ITR9606 归零传感器。**USB 只需烧写一次**，之后通过 Wi-Fi / 网页
完成全部调试和固件升级（OTA）。

> 当前阶段只做了“远程调试底座”：电机 TTL 读写/控制、传感器状态、命令行、日志、
> Web UI、Wi-Fi（STA + 兜底 AP）、OTA。回零状态机、多测试用例是下一阶段内容。

---

## 1. 接线

| 器件 | 引脚 | 接 ESP32-S3 控制器 |
|---|---|---|
| ZDT X42S 电机（TTL 版，Emm 固件默认） | 电机 RX (R) | **GPIO17** (UART1 TX) |
| | 电机 TX (T) | **GPIO18** (UART1 RX) |
| | GND | GND（与控制器共地） |
| | 电源 8–48 V | 独立电机电源，**不要**从 ESP32 取电 |
| ITR9606 模块（窄槽版） | VCC | **3.3 V**（不要接 5 V，DO 会灌进 ESP32 引脚） |
| | GND | GND（共地） |
| | DO | **GPIO16**（输入 + 内部下拉，中断 AnyEdge） |
| | AO | 不接 |

- 电机串口默认 **115200 8N1、地址 1、校验字节 `0x6B`、Emm 固件**。
- 传感器输出：**遮挡 = 高电平 / 无遮挡 = 低电平**；内部下拉使断线时读低（回零会超时
  报错而不是假装触发）。挡片用非磁性材料，远离磁力计/电机磁体。
- 引脚可用 `idf.py menuconfig` → **ESP32-S3 Test Jig controller** 修改
  （`CONFIG_JIG_MOTOR_*` / `CONFIG_JIG_SENSOR_GPIO`）。
- GPIO35/36/37 是 Octal PSRAM 专用脚，禁止占用；17/18/16 不在其中。

---

## 2. Wi-Fi

本工程当前默认连接办公室 Wi-Fi **LivensOffice2**（密码在 git-ignored 的
`sdkconfig.local.defaults` 里，不入库）：

- STA 连上后从 DHCP 获取 IP，网页 `http://<sta-ip>/`。
- **同时常开兜底软 AP**：SSID `HCjig`，密码 `jig12345`，地址固定
  `http://192.168.4.1/`。即使办公室 Wi-Fi 改密码/重启，也能连 AP 改配置。
- Web 页面里可以直接改 Wi-Fi：`WIFI SSID=<ssid> PASS=<pass>`（存 NVS，立即重连，
  AP 不变）。这也意味着以后改网络不需要串口。
- 首次配网：手机/电脑连 `HCjig` → 打开 `http://192.168.4.1/` → 填 SSID/PASS →
  SAVE+CONNECT。

---

## 3. 第一次（也是唯一一次）USB 烧写

准备本地 overlay（若仓库里没有）：

```bash
cd D:/Work/LowPriceCompass/test_jig
cp sdkconfig.local.defaults.example sdkconfig.local.defaults
# 编辑 sdkconfig.local.defaults 填 CONFIG_JIG_WIFI_SSID/PASS
```

编译 + 烧写（Windows PowerShell，ESP-IDF v6.1，同为 Windows + Git Bash 下使用）：

```powershell
cd D:\Work\LowPriceCompass\test_jig
powershell.exe -ExecutionPolicy Bypass -File idf.ps1 -Action build -Overlay local
powershell.exe -ExecutionPolicy Bypass -File idf.ps1 -Action flash -Port COMx -Overlay local
```

- 生成固件：`build_local/test_jig.bin`（约 925 KB，双 OTA 槽各 1.8 MB）。
- 分区表按 4 MB 兼容布局；4/8/16 MB 的 ESP32-S3 模块都可烧。
- 烧完以后**不需要再插 USB**；后续用 Web OTA 页面升级：
  `idf.ps1 -Action build -Overlay local` 生成新 `test_jig.bin`，网页 OTA 上传。

---

## 4. 网页调试功能

打开 `http://<sta-ip>/` 或 `http://192.168.4.1/`（AP）：

- **Motor**：实时角度（table deg / 原始位置）、在线/状态位、版本、最后错误、最后
  原始回包；按钮：`ENABLE` / `DISABLE` / `STOP` / `ZERO` / `POS` / `STATUS` / `VER`；
  `MOVE` 绝对角度 0..360°、`JOG ±` 相对、`RAW` 发任意 hex 帧看原始回包。
- **Sensor**：DO 当前高/低、边沿计数、最近边沿时间。
- **Wi-Fi**：STA 状态/IP/RSSI、AP IP、堆内存；页面可修改 SSID/密码。
- **Command**：任意文本命令（等同串口控制台）；`/cmd?c=...` 也能被脚本直接调。
- **Logs**：设备内 16 KB esp_log 镜像，自动滚动（1 s 拉一次 `/log?since=`）。
- **OTA**：选 `.bin` 上传 → 写备用槽 → 重启 → 启动自检通过自动确认；失败/中断
  不影响当前固件，无法启动的新镜像会自动回滚。

HTTP 接口：

| 路径 | 用途 |
|---|---|
| `GET /` | 调试页面 |
| `GET /status.json` | 实时 JSON |
| `GET /cmd?c=<urlencoded>` | 执行一条文本命令，返回纯文本 |
| `GET /log?since=<seq>` | 日志增量，首行 `#<next> <dropped>` |
| `POST /ota` | 上传 `test_jig.bin`（raw body，≤1.8 MB） |

---

## 5. 命令一览（`/cmd?c=`、页面 Command 框、串口通用）

```
HELP | STAT | IP | OTA | REBOOT
MOTOR                        状态摘要
MOTOR POS | STATUS | VER
MOTOR ENABLE | DISABLE | STOP | ZERO
MOTOR MOVE <deg 0..360> [SPD=rpm ACC=n]     绝对位置（Emm mode 01）
MOTOR JOG <deg> [SPD=rpm ACC=n]             相对位置（Emm mode 02）
MOTOR HOME [SPD=rpm DIR=1|-1 MAX=deg TIMEOUT=s]  传感器边沿回零并 MOTOR ZERO
MOTOR CFG [STEPS=n RATIO=f INVERT=0|1 SPD=rpm ACC=n]  存 NVS
MOTOR RAW <hex>              直接发原始帧并显示回包，如 MOTOR RAW 01 36 6B
SENSOR | SENSOR CLEAR
WIFI STATUS | WIFI SSID=<ssid> PASS=<pass> | WIFI RECONNECT
LOG | LOG CLEAR
```

`STAT` 一行看板：STA/AP IP、电机在线/角度/状态、传感器、堆内存。

---

## 6. 上电后先做的协议探针（用 `MOTOR RAW` 就行）

不同批次/固件版本或细分设置可能有差异，先用页面 `RAW` 或命令确认：

| 目的 | 发送 hex | 期望 |
|---|---|---|
| 读版本 | `01 1F 6B` | `01 1F <fw><series><type><hw> 6B`（7 字节） |
| 读状态 | `01 3A 6B` | `01 3A <flags> 6B` |
| 使能 | `01 F3 AB 01 00 6B` | `01 F3 02 6B` |
| 读位置 | `01 36 6B` | `01 36 <sign><4B> 6B`（8 字节） |
| 小步测试 | 页面 `MOVE 10` 或 `MOTOR RAW 01 FD 00 00 0A 00 00 00 00 8C 02 00 6B` | 归零后看角度变化与方向 |
| 急停 | `01 FE 98 00 6B` | `01 FE 02 6B` |

确认点：
1. `36` 返回的是 Emm 单圈 `0..65535 ↔ 0..360°` 还是多圈、符号字节含义；
2. `dir 00 = CW / 01 = CCW` 与转台实际方向、后续罗经航向是否一致（不一致用
   `MOTOR CFG INVERT=1` 或在机械侧换线）；
3. 细分（默认 16 → 3200 脉冲/圈；改细分用 `MOTOR CFG STEPS=...`）和是否有减速比
   （`RATIO=` 电机转数/转台转数）；
4. 位置模式 `01` 绝对/`02` 相对当前；本固件 `MOVE` 用 01，`JOG` 用 02。

---

## 7. 代码结构

```
test_jig/
├── CMakeLists.txt / partitions.csv / sdkconfig.defaults
├── sdkconfig.local.defaults(.example)   # Wi-Fi 密码本地 overlay（真文件 gitignore）
├── idf.ps1                              # 编译/烧写辅助（PowerShell 加载 IDF 环境）
└── main/
    ├── main.c          启动 + 周期状态日志
    ├── jig_cfg.[ch]    NVS 配置（Wi-Fi、steps/rev、gear ratio、方向、默认速度/加速度）
    ├── jig_wifi.[ch]   STA(LivensOffice2) + 常开兜底 AP 192.168.4.1
    ├── jig_motor.[ch]  ZDT TTL 协议 + 后台 5 Hz 位置/状态轮询 + 互斥队列
    ├── jig_sensor.[ch] ITR9606 GPIO 中断/消抖/边沿计数
    ├── jig_cmd.[ch]    文本命令解释器（传输无关）
    ├── jig_web.[ch]    HTTP 页面 /status.json /cmd /log /ota
    ├── jig_log.[ch]    esp_log RAM 环形镜像（Web Logs）
    └── jig_ota.[ch]    双槽 OTA + 回滚确认
```

## 8. 自动磁航向测试（已在室内跑通）

- 机械减速比：本治具为 **6:1**（20T:60T 同步带 × 15T:30T 伞齿），
  固件默认 `gear_ratio=6.0`；`MOTOR MOVE/JOG` 的角度参数均为**转台输出角**。
- 控制器通过 Wi-Fi 轮询罗经 `http://<compass-ip>/status.json`（5 Hz），
  读取 `hdg_mag`（磁航向）和 `hdg_true`（真航向）；`COMPASS HOST=<ip>` 可改。
- 测试命令（推荐）：`TEST MAG STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10`
  （`QUIET` = 到位后等待 IMU 稳定的连续秒数，0=关闭；`SETTLE` 仍兼容）。
  转台按步进旋转，每点稳定后采样，最终自动回到起点；结果在 `/test.csv`，网页
  Compass/auto test 卡显示进度与 RMS/max。`TEST GNSS ...` 用于以后室外单独测
  卫星航向；`TEST INTEG ...` 用于最终整合测试。
- `test.csv` 列：旧列在前（`idx..kind` 保持兼容），后追加
  `magcal_avg_deg,magcal_delta_deg,magcal_err_deg,n_magcal,magraw_avg_deg,raw_err_deg,
  rot_avg_dps,rot_std_dps,roll_avg_deg,roll_std_deg,pitch_avg_deg,pitch_std_deg,
  b_avg_uT,b_std_uT,quiet_ms`。
  追加 GNSS 元数据列（末尾）：`gnss_qual,gnss_bl_m,gnss_acc_deg`。
  `TEST GNSS`/`INTEG` 只接受 `src=GNSS && fix=true`（`$PQTMTAR qual=4`）；
  `QUIET` 的 `|rot|` 门限已放宽到 1.0°/s（当前陀螺残余偏置约 0.45~0.65°/s）。
- 每个点至少采集 3 个有效罗经样本，丢包时自动延长采样窗口（防止单点样本
  过少把误差算偏）。
- 测试用例：`MAG`（室内，当前 `src=MAG`）、`GNSS`（需室外 RTK，`hdg_true`），
  `INTEG`（整合）；三种共用同一测试引擎，先分别验证再整合。

## 9. 下一阶段（尚未实现）

1. 回零（利用传感器边沿 + `0A` 清零）、软限位、急停/故障状态机；
2. 更多测试用例（回差/回零重复性/动态跟随/异常安全）；
3. 结果曲线展示、历史保存。
