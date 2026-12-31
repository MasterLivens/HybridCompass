# 楼顶开阔地 GNSS 航向联合调试任务 — 2026-12-31

> **这是调试任务，不是单纯验收测试。**
> 新会话需要带设备到楼顶/开阔地，边测边调、定位根因、必要时修改固件/治具/脚本并
> OTA，最终把 GNSS Moving Base 航向、磁罗经和 IMU/EKF 的联调问题收敛掉。
> 参考：`test_jig/TEST_REPORT_HANDOFF_20261230.md`（含 §7 归零后复测）、
> `test_jig/TEST_REPORT_MAG_INDOOR_20261230.md`、`test_jig/TASK_ROOFTOP_GNSS_20261231.md`。
> 当前基线：罗经 `firmware` commit `38b75d0`（IMU 自恢复），治具 `5f01ce8`
> （QUIET 1.0°/s、GNSS fix 门控、CSV 加 `gnss_qual/gnss_bl_m/gnss_acc_deg`）。
> **2026-12-31 现场工作树注意**：`firmware/main/` 还有未提交修改（见 §1.5.1），
> 接手先核对 diff；治具 `5f01ce8` 已 OTA，但归零后尚未用它重跑完整 MAG baseline。

---

## 1. 调试目标（不是只看 PASS/FAIL）

1. **让 LC29H(EA) Moving Base 在室外稳定输出 RTK Fixed 真航向**
   - 目标：`$PQTMTAR qual=4` 持续、`src=GNSS`、`fix=true`、`bl` 与真实基线一致、
     `acc` 合理、`nsat`/PPS 正常；调不通就查串口数据、天线、主从级联、供电、
     模块配置/版本，直到可用。
2. **确认绝对航向与安装方向**
   - 用运动方向（航迹 COG/SOG）或已知参考/整机旋转确认 GNSS 真航向的定义；
   - 查清之前怀疑的 180° 安装反向：到底装反的是磁罗经板、基线/天线顺序，还是
     挡片/零点；`MYAW`（磁罗经 X 轴偏航）和 `HOF`（GNSS 基线到船头偏置）是
     两件事，不能只改一个；记录最终物理/配置结论。
3. **定位并改善磁罗经残差**
   - 室内已经知道：直读 `magcal_err` RMS≈5.8°、max≈11.3°（1/2 次谐波明显），
     `hdg_mag` 与 `magcalhd` 误差趋势一致 → 不是 EKF 滞后；
   - 在楼顶用 GNSS 真航向作绝对参考，逐航向采集 `magcalhd`、`hdg_true`（以及原始
     `$HCLPI` 的 mag xyz/roll/pitch），区分：硬磁/软铁校准模型残差、随转台/电机
     角度变化的外部磁场、转轴倾斜（roll/pitch 随角度变化 1–2°）等；
   - 需要时直接改 `firmware`（校准模型/参数）或 `test_jig`/PC 脚本，重新 OTA 并
     复测；不要只报告“误差大”。
4. **排查 IMU/EKF/QUIET 相关遗留问题**
   - 已知静止 `rot` 残余偏置约 0.44–0.63°/s，旧 0.5°/s QUIET 阈值导致 15 s
     超时（已改 1.0°/s）；若仍异常，查 EKF gyro bias 收敛/静止偏置/温度漂移，
     必要时改 solver 并跑宿主测试；
   - 确认 IMU 自恢复（`38b75d0`）在长时间/移动中不再 `imu=none`；出现掉线要
     看日志 `9-axis recovery:` 与硬件连接，并修到稳定。
5. **把调试方法/结果留成可复用资产**
   - 修复提交（firmware/test_jig/host_test）、原始 CSV、日志、可复现命令、
     新报告（建议 `test_jig/TEST_REPORT_GNSS_ROOFTOP_20261231.md`）和仍未解决
     的假设/风险。

---

## 1.5 已完成测试基线与当前现场状态（2026-12-31 补充，下一会话先看）

### 1.5.1 当前设备在线状态（实际抓取）

- 两台设备都已切到手机热点 **`LivensPhone`**，PC 也在同一热点：
  - **罗经 IP：`10.11.71.244`**（当前 `src=MAG`、`valid=true`、`fix=false` 室内；
    `hdg_mag≈325.8°`，`magcalhd≈331.1°`，`roll≈-0.31°`，`pitch≈-0.28°`，
    `rot≈0.15°/s`，`B≈44.4 µT`，`magcal=stored`，`slot=ota_0`）
  - **治具 IP：`10.11.71.104`**（`m_ok=true`，`m_pos≈0.01°`，`sensor DO=1 blocked`，
    `edges=50`，`COMPASS HOST=10.11.71.244` 已存 NVS，`slot=ota_0`）
- 两个工程的本地 overlay `sdkconfig.local.defaults` 已改为 `LivensPhone`
  （密码在本地 git-ignored 文件里，不在文档中）；换 IP 时：
  - 罗经/治具的旧地址 192.168.6.242 / 192.168.6.164 已失效（那是 LivensOffice2）；
  - 用 `python firmware/host_test/discover.py` 或治具 AP `HCjig` / `192.168.4.1`
    兜底；罗经若 Wi-Fi 掉线需现场热点/应急 USB。
- 当前工作树有未提交的 `firmware/main/` 修改（`hc_cfg.*/hc_cmd.c/hc_web.c/
  solver.c`）；下一会话先 `git status`/`git diff` 确认是否为现场参数调试改动，
  不要直接丢弃。

### 1.5.2 已完成的室内测试（背景基线，不代表楼顶结果）

| 测试 | 结果 | 数据文件 |
|---|---|---|
| 初始 MAG sweep (settle 0.35s, ratio6) | MAG RMS 8.78°/max 14.87° | `test_data/mag_sweep_indoor_20261230.csv` |
| SETTLE=4.0s | MAG RMS 6.40°/max 12.29° | `mag_sweep_indoor_settle4s_20261230.csv` |
| QUIET 改进版（QUIET=0.8, 旧 0.5°/s 门限） | MAG RMS 5.75°/max 11.42°，**MAGCAL RMS 5.41°/max 10.44°** | `mag_sweep_quiet_20261230.csv` |
| `MOTOR HOME` 后复测（2026-12-31 10:44） | **MAG RMS 6.89°/max 12.00°，MAGCAL RMS 5.83°/max 11.28°** | `mag_sweep_homed_20261231.csv` |

关键结论（下楼顶前必读）：
- **`magcal_err` 与 `mag_err` 逐点趋势一致、量级接近**（直读磁 5.4–5.8° vs 发布
  5.7–6.9° RMS）→ 剩余误差主要来自磁力计校准模型/随角度磁场/倾斜，不是 EKF 滞后；
- 2026-12-31 10:44 那次归零复测是在 `5f01ce8`（QUIET 改 1.0°/s）之前跑的吗？
  **注意**：该 CSV 的多数 `quiet_ms≈15xxx ms`（旧 0.5°/s 门限导致 15 s 超时），
  `5f01ce8` 已将阈值改 1.0°/s 并加 GNSS 门控；**归零后尚未用 5f01ce8 重新跑过
  一轮完整 MAG baseline**，楼顶前/后建议先补一轮干净数据。
- IMU 夹具振动基线：
  - 静止极静（roll/pitch p2p 0.005–0.013°，acc σ~0.005–0.007 m/s²）；
  - 30° 点动后停后仍有扭转振荡，紧固后 roll/pitch/加速度 p2p 明显下降
    （0.294→0.117°，0.354→0.116 m/s²），但 gyro Z p2p 仍 ~22.6°/s、约 4.4 s 衰减；
    `imu_move_tight_20261230.csv`、`imu_move_20261230_p0.csv`、`imu_static_20261230_p0.csv`；
  - 2026-12-31 紧固后曾出现 `STAT imu=none`（`src=NONE`），`REINIT SENS` 可恢复，
    `38b75d0` 已加 IMU 自恢复；楼顶仍需持续观察 `imu=`。
- `MOTOR HOME` 已由新治具固件实现并通过一次实测（上升沿停止 + `0A` 清零；需注意
  停止瞬间边沿可能抖动/过冲，稳定后确认 `sensor DO=1` 与 `m_pos≈0`）。

---

## 2. 权限与工作方式

- 可以修改 `firmware/`、`test_jig/`、`host_test/`；改完按仓库流程 build/OTA
  到设备（无 USB 依赖）：
  - 罗经：`host_test/idf.ps1 -Action build -Overlay local`，
    `curl -X POST --data-binary "@build_local/hybridcompass.bin" http://<IP>/ota`；
  - 治具：`test_jig/idf.ps1 -Action build -Overlay local`，
    `curl -X POST --data-binary "@build_local/test_jig.bin" http://<jigIP>/ota`。
- 改了 `firmware/main/*.c` 必须跑 `sh host_test/run_host_tests.sh`（宿主测试 +
  语法扫描）；治具改动至少 build 通过并确认网页/Command 可用。
- 网络设备地址可能变，用 `python host_test/discover.py` 找；**2026-12-31 当前已切到
  `LivensPhone` 热点**：
  - 罗经 `10.11.71.244`
  - 治具 `10.11.71.104`（AP 兜底 `HCjig` / `jig12345` / `192.168.4.1`）
  - 旧地址 `192.168.6.242` / `192.168.6.164`（LivensOffice2）已失效
- **Wi-Fi 警告**：两个工程的 `sdkconfig.local.defaults` 已本地改为 `LivensPhone`；
  罗经 NVS 已有 `LivensPhone` 凭据（当前在线）。若换热点/热点关闭，无 USB 时改网
  困难；建议带 USB-C 数据线作应急。
- 修改/OTA 前先记录当前状态（`status.json`、`STAT`、`/log`）；任何 NVS 参数
  变更（`MYAW`/`HOF`/校准等）记录原值、新值和依据，不要盲目覆盖现场校准。

---

## 3. 出发前 / 到楼顶后的检查

### 3.1 设备健康（必须先满足）

```bash
# 罗经
curl -s "http://<罗经IP>/status.json"
curl -s "http://<罗经IP>/cmd?c=STAT"
curl -s "http://<罗经IP>/log?since=0"

# 治具
curl -s "http://<治具IP>/status.json"
curl -s "http://<治具IP>/cmd?c=COMPASS%20STATUS"
curl -s "http://<治具IP>/cmd?c=COMPASS%20HOST%3D<罗经IP>"
```

- 罗经 `STAT`：`imu=LSM6DS3TR-C @0x6B who=0x6A`（或 ISM330）且 `mag=MMC5983MA`；
  `read errors imu=0 mag=0`；`magcal=stored`、`gate=gate ok`、`magcalhd` 有值。
  若 `imu=none`：看日志是否有 `9-axis recovery:`；不恢复就查 LSM6DS3TR-C 供电/
  I2C 焊点，并用 `REINIT SENS` 临时验证；必要时修硬件连接。
- 治具：`m_ok=true`，`MOTOR CFG` 应为 `steps=3200 ratio=6.0 invert=0`；
  `COMPASS HOST` 指向罗经当前 IP；`MOTOR STATUS` 正常。
- **归零**：确认 ITR9606 挡片存在（`SENSOR` 能看到边沿）。执行
  `MOTOR HOME` 应成功并 `MOTOR ZERO`（当前新固件 `MOTOR HOME [SPD= DIR= MAX=
  TIMEOUT=]` 已实现；没有边沿会超时报错且不写零）。若传感器暂无法装回零，
  至少手动对准后用 `MOTOR ZERO` 并记录归零基准。
- 气象/场地：楼顶开阔、远离金属护栏/空调/钢筋/电机磁场，天线朝上；
  建议用稳定供电（充满的充电宝/独立电源），避免中途掉电。

### 3.2 天线/移动基线安装（决定能否做旋转联调）

- 两颗同型号 GNSS 天线，基线长度与配置匹配（当前配置 ≈0.73 m；`$PQTMTAR`
  的 `bl` 应接近实际基线，Quectel 要求 ≥0.2 m），同一参考平面、刚性固定、
  无遮挡，两根馈线可靠。
- LC29H(EA) 主从级联（从模块不接 MCU）：
  - 主 UART1（Pin20 TXD1/Pin21 RXD1）↔ ESP32 GPIO10/9（WROOM 18/17）
  - 主 UART2 Pin18 TXD2 → 从 UART1 Pin21 RXD1；主 Pin19 RXD2 ← 从 Pin20 TXD1
  - 主 Pin17 RESET_CTL → 从 Pin8 RESET_N；两颗共地、3.3V 供电
- **如果要用 `TEST GNSS` 与转台角度对比，必须把罗经 + 两颗天线 + 基线一起装在
  转台上随转台刚性旋转**。只转罗经、天线固定时 GNSS 航向不会随转台变化，
  `TEST GNSS` 的 `true_err` 无意义（见 §5 备选）。
- 注意连续 360° 同向旋转线缆会缠绕：用 330° 步进后反向回起点，或确认有足够
  余量/滑环；不要盲目多圈。

---

## 4. 调试流程（建议顺序，允许循环迭代）

### 阶段 A：GNSS Moving Base 到 RTK Fixed

1. 接好两颗天线，放到开阔处；观察日志（网页 Logs 或 `/log?since=0`）：
   - `LC29H: ant1 $PQTMTAR qual=4 -> FIX | hdg=... pitch=... bl=... acc=... sv=...`
   - `/status.json`：`src=GNSS`、`valid=true`、`fix=true`、`qual=4`、
     `bl≈实际基线`、`acc`、`nsat`、`gnssage` 小、`PPS a1` 锁定。
2. 若不通，按层次排查并记录：
   - UART：`mod0`/`mod1` 版本、`a1 rx`/`nmea` 增长、`ckerr`、`drop`；
   - 天线/供电/级联线/模块位置（室内塔窗 vs 楼顶）；
   - `$PQTMTAR` 是否 `qual=4`；不够就继续等/换位置，不要用 `qual=0/5` 数据
     当 Fixed 参考。
3. 静态记录：连续抓 `status.json`/日志 30–60 s，保存快照；记录 `ALIGN:` 行
   （若出现）和 `hdg_true`/`magcalhd` 数学关系（`hdg_true` 真北，
   `magcalhd` 磁北；`hdg_mag` 在 `src=GNSS` 时是 GNSS 推导值，不是磁力计）。

### 阶段 B：绝对方向/安装方向核对（调试，不靠猜）

- 记录 `MYAW`、`HOF`、`DEC`（当前 dec=-3.0）及 `hdg_mag`/`magcalhd`/`hdg_true`。
- 若要验证 180° 装反/绝对基准：
  - 利用 GNSS 航迹 COG（移动时 >0.5–1 m/s，看 `RMC`/位置轨迹）与
    `$PQTMTAR` 航向对比；若恒差 180°，说明天线基线或船头定义反了；
  - 或用手动已知方向/磁罗盘基准；分别确认是磁罗经安装方向还是 GNSS 基线/
    天线方向；
  - 若装反：优先物理装回正确方向；确需配置补偿时，区分 `MYAW`（磁 X 轴）与
    `HOF`（基线→船头），记录最终理由；不要只用其中一项掩盖另一项。
- 在楼顶 360° 旋转中（若天线随转台），`true_err` 的常值偏置就是整体安装/方向
  偏置，一次/二次谐波才是转台轴倾斜/校准残差——用数据说话。

### 阶段 C：磁罗经 vs GNSS 联合采集与残差调试

- 若天线随转台：运行 `TEST GNSS`（严格 `src=GNSS && fix` 才采样）：
  ```bash
  curl -s "http://<治具IP>/cmd?c=TEST%20GNSS%20STEP=30%20DWELL=2%20SETTLE=0.5%20QUIET=0.8%20RPM=10"
  curl -s "http://<治具IP>/test.csv" -o test_jig/test_data/mag_sweep_gnss_rooftop_20261231.csv
  ```
  - 看 `true_err_deg`（GNSS vs 转台）与 `magcal_err_deg`（直读磁 vs 转台）；
    `gnss_qual` 应 4，`gnss_bl_m` 应≈实际基线，`gnss_acc_deg` 记录；
  - `mag_err_deg`/`mag_avg` 在 `src=GNSS` 时不要用于磁罗经评估（是 GNSS 推导）；
  - 同时可用 `udp_tool.py`/遥测采集 `$HCLPI` 原始 `mag xyz/roll/pitch`，或在
    `status.json`/新命令里补原始向量字段，便于离线拟合。
- 若天线不能随转台：见 §5，整机手动/船转 360° 采集；不要用 `TEST GNSS` 对
  转台角。
- 拿到数据后，先做离线分析（Python）：
  - 画 `magcal_err`/`true_err` vs 角度，分解 1/2 次谐波与常值；
  - 区分“磁校准模型残差 vs 角度磁场干扰 vs 转轴倾斜（roll/pitch 随角度）”；
  - 验证 360° 平均常值偏移（可作为 `MYAW` 候选）、周期项（需校准模型/软铁
    拟合）；不要直接把未验证系数写入 NVS。
  - 如决定升级算法：改 `mag_fit.py`/固件（完整 2D/3D 椭球、交叉轴软铁），
    先离线交叉验证，再 OTA；写回参数留旧值备份。
- 对比 `TEST INTEG`/`TEST MAG` 行为：GNSS 固定时 `src=GNSS`，`TEST MAG` 会报错，
  这是设计；磁罗经数据从 `TEST GNSS` 的 `magcal_err` 或室内 `src=MAG` 测试看。

### 阶段 D：IMU/EKF/QUIET 调试（按需）

- 查 `/status.json` 的 `roll/pitch/rot`、`errs`、日志 `9-axis recovery:`；
- 静止 `rot` 仍偏 0.4–0.6°/s 时：判断是 gyro 零偏未收敛还是噪声；当前测试
  阈值已改 1.0°/s；若影响诊断可修 solver 的 gyro bias 估计（先 host 回归）；
- `TEST` 期间 `quiet_ms` 若仍经常超时：记录 `rot/roll/pitch` 序列，按实测调整
  判据（不要只看常数阈值），记录到报告。

---

## 5. 备选方案：天线不能随转台旋转时

- **不要**用 `TEST GNSS` 与转台角对比（GNSS 航向不随转台变，`true_err` 无效）。
- 把罗经 + 两颗天线装在同一块非磁性刚性板/整机船体上，在开阔地缓慢手动旋转
  360°（或船慢转/绕圈），每停一个航向用 PC 轮询/脚本同时记录：
  `hdg_true, gnsshd, magcalhd, maghdg, roll, pitch, qual, bl, acc, src, fix`；
  停留数秒后转下一个航向，保存 CSV/日志。
- GNSS Fixed 时仍可用 `ALIGN:`/静态 `hdg_true` vs `magcalhd` 得到常值偏置；
  完整 360° 周期误差通过手动旋转数据离线拟合。

---

## 6. 故障对照

| 现象 | 调试处理 |
|---|---|
| `TEST GNSS` 报 `GNSS heading not fixed` | 等室外 RTK Fixed；查 `src=GNSS`、`fix=true`、`qual=4`；查天线/级联/供电；看日志 `$PQTMTAR`；不要用 `qual=0/5` |
| `LC29H: waiting for $PQTMTAR` | 查主模块 UART1 `a1 rx/nmea`、版本 `mod0`、从模块到主 UART2 级联；确认两颗天线/供电 |
| GNSS 航向不随转台变 | 天线没和罗经一起转；改 §3.2 安装或走 §5 手动整机旋转 |
| `STAT imu=none` / `src=NONE` | 看 `9-axis recovery` 日志；`38b75d0` 固件每 5 s 重探缺失半链；不恢复查 LSM6DS3TR-C 供电/I2C 焊点；`REINIT SENS` 兜底 |
| `MOTOR HOME` 失败/超时 | 查 ITR9606 挡片/传感器 `SENSOR` 边沿；手动对准后 `MOTOR ZERO`；不要把无挡片 HOME 当成功 |
| `quiet_ms` 常 15xxx | 阈值现已 1.0°/s；若仍超时看 `rot/roll/pitch` 抖动与 IMU 掉线；记录后按需调判据 |
| `TEST MAG` 被拒 | GNSS 固定时 `src=GNSS`、`hdg_mag` 是 GNSS 推导；用 `TEST GNSS`/`TEST INTEG` 并看 `magcal_err`；室内/无 GNSS 时才用 `TEST MAG` |
| `hdg_mag` 与 `magcalhd` 差很多 | `src=GNSS` 时 `hdg_mag` 不是磁力计输出；比较磁罗经看 `magcalhd` 和 `magcal_err`；检查 `DEC=-3` 与 `MYAW/HOF` |

---

## 7. 交付要求（调试结束）

1. **代码/配置**：所有改动（firmware/test_jig/脚本）提交并 push；固件已 OTA
   验证；`host_test/run_host_tests.sh` 通过（如改固件）；NVS 参数变更记录原值/
   新值/依据。
2. **数据与报告**：写 `test_jig/TEST_REPORT_GNSS_ROOFTOP_20261231.md`，包含：
   - 设备版本/提交、天线与基线安装方式、是否随转台旋转；
   - RTK Fixed 时间、`qual/bl/acc/nsat`、PPS 状态、失败/重试；
   - 静态 `ALIGN:`/`hdg_true` vs `magcalhd`；
   - 旋转/静态数据表：`true_err`、`magcal_err`（RMS/max/均值/谐波）、
     `gnss_qual/bl/acc`、`quiet_ms`、`roll/pitch/rot`；
   - 安装方向/180° 结论、`MYAW`/`HOF` 建议或修改记录；
   - IMU 自恢复/`MOTOR HOME`/QUIET 观察；
   - 未解决问题和下一步假设。
3. **原始文件**：CSV 放 `test_jig/test_data/`，命名含 `gnss_rooftop`/日期；
   保留相关 `/status.json`、日志片段（或保存到报告目录）。
4. **不要**用一次测试结果掩盖问题：没通就继续查，至少要给出根因/排除证据和
   下一轮可执行步骤，而不是只写“FAIL”。

---

## 8. 文件与命令索引

- 现任交接：`test_jig/TEST_REPORT_HANDOFF_20261230.md`（§7 最新复测）
- 历史详细报告：`test_jig/TEST_REPORT_MAG_INDOOR_20261230.md`
- 改进清单：`test_jig/TEST_PROGRAM_IMPROVEMENTS.md`
- 本任务：`test_jig/TASK_ROOFTOP_GNSS_20261231.md`
- 罗经/治具 OTA/构建脚本：`firmware/host_test/idf.ps1`、
  `test_jig/idf.ps1`；发现设备：`python host_test/discover.py`
- 设备状态：`curl http://<IP>/status.json`、`/cmd?c=STAT`、`/log?since=0`、
  `/test.csv`；网页 `http://<IP>/`
- 罗经固件基线：`38b75d0`；治具基线：`5f01ce8`
