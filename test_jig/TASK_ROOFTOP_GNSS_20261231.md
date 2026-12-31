# 楼顶开阔地 GNSS 航向联合测试任务 — 2026-12-31

> 给新会话的独立任务文件：带设备到楼顶/开阔地，等 LC29H(EA) Moving Base 进入
> RTK Fixed，用 `$PQTMTAR` 真北航向与罗经/转台联合测试。
> 历史状态见 `test_jig/TEST_REPORT_HANDOFF_20261230.md` 第 7 节；
> 当前固件/治具提交：罗经 `38b75d0`（IMU 自恢复），治具 `5f01ce8`
> （QUIET 阈值 1.0°/s、GNSS 固定门控、CSV 加 `gnss_qual/gnss_bl_m/gnss_acc_deg`）。
> 两个设备都已通过网页 OTA 上机。

---

## 1. 目标

1. 确认 LC29H(EA) Moving Base 在室外能稳定进入 **RTK Fixed 航向**
   （`$PQTMTAR qual=4`、`bl` 与真实基线一致、`acc` 可用、`src=GNSS`、`fix=true`）。
2. 用转台角度作为机械基准，记录 **GNSS 真航向**、**直读校准磁航向 `magcalhd`**
   与 **发布真航向** 的对比数据。
3. 采集 360° 数据，量化：
   - GNSS 航向 vs 转台角误差（`true_err`，RMS/max）；
   - 磁罗经校准残差（`magcal_err`，RMS/max）与随角度变化规律；
   - 两者之间的常值偏置（`MYAW`/安装方向）及一次/二次谐波残差，供后续
     GNSS 辅助校准/纠偏评估。
4. 复核 IMU 自恢复、`MOTOR HOME` 归零与绝对航向语义，并写明是否仍存在 180°
   安装方向问题（不靠猜，记录证据）。

---

## 2. 出发前 / 到楼顶后的硬性检查

### 2.1 软件与网络

- 罗经当前默认地址例子：`192.168.6.242`（旧 DHCP 地址；楼顶热点若变化用
  `python host_test/discover.py` 或看日志 `station got IP ...`）。
- 治具地址例子：`192.168.6.164`；治具仍有兜底 AP `HCjig` / `jig12345` /
  `192.168.4.1`。
- **重要**：罗经 Wi-Fi SSID/密码来自编译配置/ NVS，当前是 `LivensOffice2`。
  楼顶请用同名同密码的热点/路由（或出发前确认罗经 NVS 已保存目标热点凭据），
  否则罗经上电后可能 `ip=0.0.0.0` 且无 USB 时无法下发改网命令。建议随身带
  USB-C 数据线作为应急。
- 两个设备都要能网页/OTA 访问；不需要串口。

### 2.2 出发前确认固件与传感器

```bash
curl -s "http://<罗经IP>/status.json"
curl -s "http://<罗经IP>/cmd?c=STAT"
curl -s "http://<治具IP>/status.json"
curl -s "http://<治具IP>/cmd?c=COMPASS%20STATUS"
```

必须满足：

- 罗经 `STAT`：`imu=LSM6DS3TR-C @0x6B who=0x6A`（或 `ISM330DHCX`），
  `mag=MMC5983MA`，`read errors imu=0 mag=0`；当前应看到 `src=MAG valid=1`（未
  GNSS 修复前）或 `src=GNSS`（已固定）。若又出现 `imu=none`，先看日志中
  `9-axis recovery:` 是否自动恢复（`38b75d0` 固件已支持每 5 s 重探缺失的一半，
  同时检查 LSM6DS3TR-C 模块供电/I2C 焊点；`REINIT SENS` 仍可作为手动兜底）。
- 罗经 `magcal=stored`、`gate=gate ok`、`magcalhd` 有数值；`myaw`/`hofs` 当前
  记录值（如仍为 0 也先记录不动）。
- 治具：`m_ok=true`、`MOTOR CFG` 为 `steps=3200 ratio=6.0 invert=0`；
  `COMPASS HOST` 指向罗经当前 IP；`s_lvl/s_edges` 正常（见归零）。
- **归零**：把 ITR9606 挡片/传感器装好（`SENSOR` 能看到边沿）。执行
  `curl "http://<治具IP>/cmd?c=MOTOR%20HOME"` 应输出 `OK HOME edge found ...
  counter zeroed, pos≈0.0 deg` 且之后 `s_lvl=1(blocked)`；若没有挡片/边沿会
  超时报错且**不会写零**，此时手动对准后用 `MOTOR ZERO`。
- 出发前记录罗经安装方向/挡片/X 轴朝向；如果怀疑 180° 装反，先确认再决定
  物理装回或配置补偿（`MYAW` 是磁罗经 X 轴偏航偏置，`HOF` 是 GNSS 基线到船头
  偏置，两者不是同一件事，不能只改一个）。相对转角扫描不受 180° 常值偏置影响，
  但绝对航向/输出必须确认。

### 2.3 天线安装（最关键）

- 两颗同型号、支持 LC29H(EA) 的 GNSS 天线，基线长度与配置一致（当前
  `CONFIG_HC_BASELINE_MM=730`，实际测得的 `bl` 应在 ~0.73 m 附近，偏差过大要查；
  Quectel 要求基线 ≥0.2 m，两者同一参考平面、刚性固定、开阔无遮挡）。
- 主/从模块 cascade 已按 Moving Base 接好：主模块 UART1 ↔ ESP32 GPIO9/10；
  主 UART2 Pin18/19 ↔ 从 UART1 Pin21/20；主 Pin17 RESET_CTL ↔ 从 Pin8 RESET_N；
  从模块不接 ESP32。从模块供电和共地。
- **要跑 `TEST GNSS` 与转台角度对比，必须让两颗 GNSS 天线及其基线随转台/罗经
  一起刚性旋转**（同一个小平台/木板上固定：罗经 + 两颗天线，基线方向与罗经 X/
  船头对齐）。如果天线固定在地面而只转罗经，`$PQTMTAR` 航向不会随转台变化，
  `TEST GNSS` 的 `true_err` 无意义——那种情况只能做静态/整机手动旋转测试，
  见 §4 备选方案。

---

## 3. 楼顶测试步骤

### 步骤 A：静态等待 RTK Fixed 并确认航向

1. 接电源（USB/充电宝/船电源均可），打开 Wi-Fi，确认两设备在线。
2. 把整个组件放到楼顶开阔处，天线朝上、远离金属护栏/空调/钢筋，等待收星。
3. 观察罗经日志（网页 Logs，或 `curl "http://<IP>/log?since=0"`）或直接查
   `/status.json`：
   - 期望日志出现 `LC29H: ant1 $PQTMTAR qual=4 -> FIX | hdg=... pitch=... bl=0.7xx m acc=... sv=...`；
   - `/status.json` 关键字段：
     ```
     "src":"GNSS", "valid":true, "fix":true, "qual":4,
     "bl":0.7xx, "acc":..., "nsat":..., "hdg_true":..., "gnsshd":...,
     "magcalhd":..., "magdec":-3.0, "myaw":..., "hofs":...
     ```
   - `gnssage` 应很小且持续刷新；`PPS` 至少 a1 锁定；`STAT time` 显示
     `LC29H(EA) $PQTMTAR RTK-FIXED`。
   - 注意：`src=GNSS` 时发布的 `hdg_mag` 是 GNSS 真航向减去磁偏角推导的，
     **不是**磁力计直读；比较磁罗经请用 `magcalhd`（磁北）与 `hdg_true`（真北）
     加磁偏角关系，不要用 `hdg_mag` 当磁力计。
4. 记录静态状态快照：`status.json`、`/log` 片段、`ALIGN:` 行（若出现）、
   `hdg_true`、`magcalhd`、`qual/bl/acc/nsat/pps`。

### 步骤 B：360° 转台 GNSS+磁罗经联合扫描（主测试）

前提：**罗经 + 两颗 GNSS 天线 + 基线一起装在转台上随转台旋转**，且室外
`qual=4` 已固定。

```bash
# 治具命令；TEST GNSS 已严格门控：必须 src=GNSS && fix=true 才启动
curl -s "http://<治具IP>/cmd?c=TEST%20GNSS%20STEP=30%20DWELL=2%20SETTLE=0.5%20QUIET=0.8%20RPM=10"

# 看进度（12 点，约几十秒；若某点等不到固定样本会自动重试最多 3 s）
curl -s "http://<治具IP>/status.json"

# 完成后下载 CSV
curl -s http://<治具IP>/test.csv -o test_jig/test_data/mag_sweep_gnss_rooftop_20261231.csv
```

- `TEST GNSS` 与 `TEST INTEG` 现在都要求 `src=GNSS && fix=true`；启动时若
  GNSS 未固定会返回：
  `ERR compass GNSS heading not fixed (valid=.. src=.. fix=.. qual=..)`，
  等 RTK Fixed 后重试。
- CSV 新列（末尾）：`gnss_qual,gnss_bl_m,gnss_acc_deg`。
  - `true_err_deg`：GNSS 真航向相对转台角（期望接近 0；若整体 180° 装反则
    常值偏置 180°，记录即可）；
  - `magcal_err_deg`：**直读校准磁航向**相对转台角（磁罗经误差，当前室内约
    5~6° RMS 系统残差；本轮记录它的角度曲线）；
  - `mag_avg/mag_err` 在 `src=GNSS` 时是 GNSS 推导值，**不要用它评估磁力计**；
  - `n_true` 只统计 `src=GNSS && fix=true` 的样本；`n_magcal` 统计直读样本；
  - `quiet_ms`：`QUIET` 门限已从 0.5 放宽到 1.0°/s（旧报告静止 rot 残余
    偏置 0.44~0.63°/s；新固件实测 `rot` 见下表）。应不再每点等满 15 s。
- 如果 `TEST GNSS` 中途某点 `n_true<3`，可能该点 RTK 闪断/失锁；看
  `gnss_qual/gnss_bl_m` 和罗经日志 `$PQTMTAR`；不要用失锁段拟合。
- `TEST MAG` 在 GNSS 已固定时会被拒绝（因为 `src=GNSS`，`hdg_mag` 不是磁测
  量）；这是预期行为，用 `TEST GNSS`/`TEST INTEG` 的 `magcal_err` 列即可。

### 步骤 C（可选）：不同基线/静态重复性

- 在 0°/90°/180°/270° 分别静止 10 s，记录 `hdg_true`、`magcalhd`、
  `bl/acc/qual/nsat` 的均值/标准差；对比 4 个方向的 GNSS 航向是否随转台正确变化。
- 若测试过程中出现 `qual=5`（Float）或 `qual=0`，记录时间戳与原因，不计入
  固定航向统计。

### 步骤 D：保存与报告

- 原始 CSV：`test_jig/test_data/mag_sweep_gnss_rooftop_20261231.csv`
- 同时保存静态 `/status.json` 快照和日志片段（建议新报告
  `test_jig/TEST_REPORT_GNSS_ROOFTOP_20261231.md`）。
- 报告至少包含：
  1. RTK Fixed 时间、`qual`、`bl`、`acc`、`nsat`、PPS 状态；
  2. `true_err` RMS/max（GNSS vs 转台）；`magcal_err` RMS/max（磁罗经直读）；
  3. `true` 与 `magcal` 的逐点差（含常值、1/2 次谐波趋势）；
  4. 安装方向/`MYAW`/`HOF` 结论（仅当有 360° 数据和方向证据后提出具体值）；
  5. `quiet_ms`、`roll/pitch/rot` 范围、是否有 IMU 恢复日志、归零点是否稳定；
  6. 发现的问题和下一步建议。

---

## 4. 备选：天线不能随转台旋转时怎么做

如果楼顶无法把两颗天线固定在转台上一起转：

- **不要**运行 `TEST GNSS`/`TEST MAG` 与转台角度对比——GNSS 航向不会随转台
  变化，`true_err` 会人为巨大，数据无效。
- 改为 **整机手动旋转测试**：把罗经 + 两颗天线装在同一块非磁性刚性板上（或船
  上），在开阔地手动/用船缓慢转 360°，用简单的 PC 轮询脚本或网页日志记录
  同一时刻的 `hdg_true`、`gnsshd`、`magcalhd`、`maghdg`、`roll/pitch`、
  `qual/bl/acc`；每次停在不同航向停留几秒。再与方位角/手动磁罗盘/参考方向
  对比，或仅收集数据用于后续 GNSS 辅助校准拟合。
- 仍可检验：GNSS Fixed 是否稳定、`bl` 是否合理、静态 `ALIGN:` 行、
  `MYAW` 常值偏置；但完整的 360° 数学误差曲线不在该轮内完成。

---

## 5. 常见故障对照

| 现象 | 处理 |
|---|---|
| `TEST GNSS` 返回 `GNSS heading not fixed` | 等室外 RTK Fixed；看 `/status.json` 的 `src=GNSS`、`fix=true`、`qual=4`；检查两颗天线/级联线/供电；看日志 `$PQTMTAR` 是否 `qual=4` |
| 日志 `LC29H: waiting for $PQTMTAR` | 等星/检查天线；确认 `mod0` 有版本回复、`a1 rx>0 nmea` 增长；从模块必须接主模块 UART2，不接 MCU |
| GNSS 航向不随转台变化 | 天线没有和罗经一起转；按 §2.3/§4 处理 |
| `STAT imu=none` / `src=NONE` | 看日志 `9-axis recovery`；`38b75d0` 固件每 5s 重探缺失 IMU；若一直不恢复查 LSM6DS3TR-C 供电/I2C 焊点；可 `REINIT SENS` 兜底 |
| `MOTOR HOME` 超时 | 检查 ITR9606 挡片/传感器（`SENSOR` 应有边沿）；手动对准后 `MOTOR ZERO`；不要把没挡片的 `HOME` 当成功 |
| `quiet_ms=15xxx` 超时 | 当前门限已 1.0°/s；若仍超时看 `/status.json` 的 `rot/roll/pitch` 是否抖动/IMU 异常，报告记录 `rot_avg/rot_std` |
| `TEST MAG` 被拒绝 | 户外 GNSS 固定时 `src=GNSS`，`hdg_mag` 是 GNSS 推导值；用 `TEST GNSS`/`TEST INTEG` 并看 `magcal_err` 列；室内/无 GNSS 时再用 `TEST MAG` |

---

## 6. 本文件对应代码/文档索引

- 本任务：`test_jig/TASK_ROOFTOP_GNSS_20261231.md`
- 最近交接：`test_jig/TEST_REPORT_HANDOFF_20261230.md`（§7 归零后复测）
- 历史详细报告：`test_jig/TEST_REPORT_MAG_INDOOR_20261230.md`
- 测试程序改进清单：`test_jig/TEST_PROGRAM_IMPROVEMENTS.md`
- 固件（罗经）：commit `38b75d0`（IMU 自恢复）+ 更早 `2c0cc69`/`6d20ad7`；
  `/status.json` 含 `roll,pitch,rot`、`magcalhd`、`gnsshd`、`qual`、`bl`、`acc`。
- 治具：commit `5f01ce8`（QUIET 1.0°/s、GNSS fix 门控、`gnss_qual/bl/acc` 列）；
  `MOTOR HOME` 已在 `38b75d0`/`test_jig` 中实现并 OTA。
- 设备管理全部走网页/OTA；罗经无 USB 也能用（保持同一 Wi-Fi 热点）。
