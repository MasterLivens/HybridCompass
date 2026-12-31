# 2026-12-31 下午楼顶测试总结与改进项（交接报告）

> 本报告汇总 2026-12-31 下午在楼顶开阔地完成的全部测试，并把需要下一会话
> 做的改进项整理成可执行清单。原始数据/前序报告均在 `test_jig/` 下；
> 本文件不包含大段设备日志。

---

## 1. 一句话摘要

- 下午完成了 **T3（双向/回差）、T5（多速度双向多圈动态）、T7（四角度静态 60s）、
  T5 100°/s × 每方向 5 圈**，以及首轮楼顶 GNSS RTK Fixed 联测。
- GNSS Fixed 正常时：**GNSS 真航向 RMS 0.93° / max 2.03°**，室外直读磁航向
  （`magcalhd`）RMS 2.11° / max 3.63°，两者静态总体一致（`magcalhd+DEC` 与
  GNSS 真航向平均差 −0.48°、RMS 1.59°）。
- 主要发现的问题：
  1. **100°/s 下 LC29H Moving Base 失去 RTK Fixed**（`$PQTMTAR qual=5`，
     位置仍定位正常；停转后长时间没自动恢复）；
  2. **高速 100°/s 下发布/EKF 航向少积分约 2–3.4%、动态残差 9–13° RMS**，
     而直读磁航向速率比 ~0.999；这能解释网页快速转动时红/青针差约 20°；
  3. **网页在 GNSS 未固定时仍用暗红针画 `$PQTMTAR` Float 原始航向**，导致
     红针/图例乱跳（截图：红 64.8°、青 279.1°、发布 276.6°）；
  4. 缺少“用 IMU（陀螺+加速度计）对 GNSS/磁航向突跳做可靠度判定”的门控；
     极端情况下 GNSS 单帧异常跳变会直接把 EKF 航向对齐过去；
  5. T7 存在约 **−0.3~−0.7°/min** 慢漂移和少量瞬时扰动/离群点；
  6. 四周有墙壁，屋顶多径/反射会明显增加移动基线浮点概率。

---

## 2. 现场与设备（最后可用抓取）

- 罗经：`10.11.71.244`（`LivensPhone`），`firmware` 基线 `38b75d0` 系列 +
  另一会话未提交修改；配置 `L=1.100 m`、`MYAW=99.30°`、`HOF=0.0°`、
  `DEC=-3.0°`、`magcal=stored`；IMU `LSM6DS3TR-C @0x6B who=0x6A`、
  `MMC5983MA`。按 WMM2025 在最后坐标 22.70976°N, 114.38919°E、
  2026-12-31 计算磁差约 **−3.42°**（西偏，理论磁场 H≈37.6 µT、
  F≈45.7 µT）；当前 `DEC=-3.0°` 约残留 +0.42° 偏差，建议 `SET DEC=-3.42`。
- 治具：`10.11.71.104`（`LivensPhone`），`test_jig` 基线 `5f01ce8` 系列；
  `steps=3200 / ratio=6.0 / invert=0`；`COMPASS HOST=10.11.71.244`。
- 采集/分析脚本：
  - `test_jig/host_test/rooftop_tests.py`（T3/T5/T7 采集）
  - `test_jig/host_test/rooftop_analyze.py`（离线分析）
  - `test_jig/host_test/imu_vibe_check.py`（IMU 振动采集）
- 注意：**当前工作树有未提交的 `firmware/main/` 与 `test_jig/main/` 修改**
  （`hc_cfg.*`、`hc_cmd.c`、`hc_web.c`、`solver.c`、`jig_compass.*`、
  `jig_test.c`），下一会话先 `git status`/`git diff` 确认再叠加改动，不要覆盖。

---

## 3. 下午测试结果汇总

### 3.1 首轮楼顶 GNSS + 磁联测（报告 `TEST_REPORT_GNSS_ROOFTOP_20261231.md`）

- 命令：`TEST GNSS STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10`
- 结果：`TRUE RMS=0.93° max=2.03°`，`MAGCAL RMS=2.11° max=3.63°`
- `gnss_qual=4`（4.0–4.125），`bl=1.101–1.177 m`（配置 1.100），
  `acc=0.37–1.12°`，`nsat=33–35`，`PPS a1 LOCK`。
- 回程末段曾短暂掉到 `qual=5/src=MAG`，随后恢复 Fixed。
- 原始数据：`test_data/mag_sweep_gnss_rooftop_20261231.csv`。

### 3.2 T3 双向接近/回差（报告 `TEST_REPORT_T3_T5_T7_20261231.md`）

- 4 个目标角 0/90/180/270°，从 `target−30°`（CW）和 `target+30°`（CCW）慢速进近，
  到位后 3 s 稳定、2.5 s 采样。
- **磁罗经迟滞**：RMS **0.49°**，max **0.75°**（4 点全部有效）。
- **电机位置迟滞**：RMS **0.048°**，max **0.060°**（机械/闭环无明显回差）。
- GNSS 真航向迟滞：
  - 270° 点出现 **−4.18°**（CW≈186.6° vs CCW≈182.4°，同一电机位置 282.5°；
    磁航向几乎完全相同 → 不是机械/磁回差，是 GNSS 绝对航向时间漂移/多径）；
  - 90° 点当时 GNSS 短暂 `qual=5`，无有效 `hdg_true`。
- 原始数据：`test_data/t3_backlash_samples_20261231.csv`。

### 3.3 T5 动态 10/20/30°/s（双向、多圈）

- 每个速度 2 循环、每循环 CW 360° → CCW 360°（净转角零）；
  10/20/30 RPM = 转台 10/20/30°/s（6:1）。
- GNSS 真航向：速率比均值 **0.9964–0.9983**，残差 RMS **1.93–2.36°**，
  最大残差 10–17°（少数瞬态/离群），估计滞后约 **0.22–0.29 s**。
- 直读磁航向 `magcalhd`（HTTP ~3–5 Hz）：速率比均值 **0.9929–0.9952**，
  残差 RMS **1.64–2.38°**，估计滞后约 −0.09 s（采样对齐偏差，仅参考）。
- 原始数据：`test_data/t5_dynamic_20261231.csv`、
  `t5_segments_20261231.csv`、`t5_compass_http_20261231.csv`。

### 3.4 T5 100°/s × 每方向 5 圈（报告 `TEST_REPORT_T5_100DPS_5TURN_20261231.md`）

- CW 连续 5 圈（1800°，18 s）→ CCW 连续 5 圈（18 s），`speed=100 RPM`
  （转台 100°/s），`acc=0x96`；UDP `$HCLP1` + `$HCLPI` 原始量 412 行。
- **GNSS：全程 `src=MAG`、`fix=false`、`qual=5`**，无有效 GNSS Fixed 采样。
  此前 3×1 圈同速测试中第一段只维持前 19 帧 Fixed 即掉 Float，之后长时间未恢复。
- **直接校准磁航向（`$HCLPI` 离线计算）**：

| 方向 | 样本 | 磁航向速率 | 转台速率 | 速率比 | 残差 RMS | 残差 max |
|---|---:|---:|---:|---:|---:|---:|
| CW 5 圈 | 192 | 99.91°/s | 100.06°/s | **0.9986** | 5.72° | 20.55° |
| CCW 5 圈 | 185 | −99.79°/s | −99.93°/s | **0.9996** | 6.72° | 21.15° |

  残差大主要受治具位置 HTTP 约 5 Hz 插值影响（100°/s 下每拍约 20°），
  速率比仍可靠；方向偏置估算滞后约 0.11 s（参考）。

- **发布/EKF 航向（`hdg_true`，此时 `src=MAG`）**：

| 方向 | 发布航向速率 | 速率比 | 残差 RMS | 残差 max |
|---|---:|---:|---:|---:|
| CW 5 圈 | 98.05°/s | **0.9800** | 9.28° | 25.48° |
| CCW 5 圈 | −96.44°/s | **0.9661** | 12.72° | 34.25° |

  → 高速 100°/s 下发布/EKF 比直读磁少积分 **2–3.4%**，动态残差显著；
  这解释了网页快速转动时红针（发布）与青针（直读磁）差约 20° 的现象。
- 原始数据：`test_data/t5_dynamic_100dps5t_20261231.csv`、
  `t5_segments_100dps5t_20261231.csv`、`t5_compass_http_100dps5t_20261231.csv`、
  `t5_cal_100dps5t_20261231.json`。

### 3.5 T7 静态 60 s（4 个角度）

- 0/90/180/270°，每点 60 s（分析跳过前 5 s，剔除偏离中值 >2.5° 的扰动点）：

| 目标 | GNSS n(out) | true σ / p2p / 漂移 | 磁 σ / p2p / 漂移 |
|---:|---:|---|---|
| 0° | 284(0) | 0.277° / 1.75° / −0.33°/min | 0.683° / 2.91° / −0.03°/min |
| 90° | 250(1) | 0.185° / 0.96° / −0.41°/min | 0.364° / 1.89° / −0.47°/min |
| 180° | 230(2) | 0.298° / 2.42° / −0.68°/min | 0.725° / 3.65° / −0.26°/min |
| 270° | 238(0) | 0.209° / 1.01° / −0.33°/min | 0.304° / 1.45° / +0.05°/min |

- GNSS 静态 1σ 约 0.18–0.30°，磁直读 0.30–0.73°；存在 −0.3~−0.7°/min 慢漂移
  和少量瞬时离群/扰动（90° 有 rot 尖峰 −11.8°/s，180° 有两个 GNSS 离群）。
- 原始数据：`test_data/t7_static_samples_20261231.csv`。

### 3.6 现场异常/网页现象

- 100°/s 测试后 GNSS 停在 `src=MAG / fix=false / qual=5`，位置仍正常
  （`pos a1 ±1.5/2.2 m`，35–36 星）；`bl` 0.8–1.3 m 抖动、`acc` 4–15°。
- 网页截图：大号 `276.6° compass · published`（磁/EKF），青针 MAG 279.1°，
  红针/图例 **GNSS 64.8°** 且暗红（未发布诊断值），原因是 `gnsshd` 仍填了
  `$PQTMTAR` Float 的 `heading_deg`（`solver.c` 中 `best_heading_deg = valid ?
  heading_deg : NAN`，`valid` 未区分 `fixed`），页面在 `src!=GNSS` 时仍用暗红针显示。
- 之前另一张截图红≈195°、青≈215°（差约 20°）发生在快速转动/瞬态，和
  动态滞后/EKF 少积分/快速旋转下的瞬态偏差一致（见 §3.4 / §3.3）。
- 四周围墙/多径对移动基线影响见 §4 P1-4。

---

## 4. 下一会话改进项（按优先级）

### P0-1：IMU（陀螺+加速度计）可靠度门控，禁止 GNSS 突跳直接带走输出

当前代码位置：`firmware/main/solver.c` 的 `hc_solver_ext_heading()` /
`nav_publish()` / `hc_solver_mag()`：

- 现状问题：
  - `best_heading_deg` 对 `$PQTMTAR` 只要 `valid` 就更新，未区分 `fixed`，
    Float 原始值会进入 `gnsshd`/网页诊断针；
  - `hc_solver_ext_heading()` 在 `fabsf(innov) > 10° || !was_fix` 时直接
    `s_psi = meas` **重新对齐 EKF**，单帧 GNSS 跳变/错误 Fixed 会瞬间拉走输出。
- 改进：
  1. **GNSS 可靠性评分/门控**：只有 `qual==4 && fix`、age 新鲜、`bl` 接近
     配置基线（如 ±10–15%）、`acc` 小于阈值（如 2–3°）才作为候选；
  2. **陀螺一致性**：用 `ψ_pred = ψ + (gz - bias)·dt` 预测；
     `innov = wrap180(ψ_gnss - ψ_pred)`；超过门限（建议初始 3–5° 或 `k·sqrt(P)`）
     时**拒绝该帧，不要直接对齐**；真实快速转动需陀螺积分方向/幅度一致；
  3. **连续确认**：大幅改向（例如 >10–20°）或失锁后重固定，要求连续
     2–3 帧一致才允许对齐；单帧突跳拒绝并计数；
  4. **加速度计检查**：`|acc|` 接近 9.81 m/s²（如 9.0–10.8）、
     roll/pitch 变化与陀螺一致；检测到冲击/强振动时临时提高测量方差或
     暂停接受 GNSS/磁更新，防止振动期间乱跳；
  5. **磁航向也走同一评分**：校准/新鲜/`gate ok`/`|B|` 范围/与陀螺预测一致；
     不可信时降权/拒绝；
  6. 诊断字段建议新增：`gnss_score`、`mag_score`、`imu_ok`、`innov_deg`、
     `gnss_fixed`、`gnss_acc_ok`、`acc_shock`，并在 `status.json` / 网页诊断区显示；
  7. 补 host 单元测试：正常转动（陀螺支持）允许大改向；单帧 20° GNSS 突跳 +
     陀螺静止 → 拒绝且航向不被拉走；加速度冲击 → 降权。

### P0-2：补位（罗经+IMU）与 EKF 动态修正

- 输出优先级保持（并确保文案/网页一致）：
  **GNSS（Fixed 且通过 P0-1 门控）→ MAG（已校准、门控通过、DEC 已设置）→
  IMU hold（仅历史有真实 Fix、≤60 s、IMU 无冲击）→ NONE（fail-silent）**。
- 当前 `src=MAG` 已能在 GNSS 掉 Fixed 时补位（现场截图大号航向来自磁/EKF），
  但高速动态质量差：
  - 100°/s 发布/EKF 速率比 0.980/0.966，直读磁 0.9986/0.9996；
  - 需检查 `task_sensors` 固定 `dt=10 ms` 与实际周期/I2C 耗时（是否少积分）、
    EKF 磁更新 `sq(15°*DEG2RAD)` 是否过松；建议在有可靠门控后改为自适应 R
    （例如 3–5° 或按 `mag_score/innov`），并保持磁/IMU 权重随可靠性调整；
  - 修改后跑 `host_test/run_host_tests.sh`（含 EKF 回归），并复测 T5 100°/s。

### P0-3：GNSS 失 Fixed 的软件恢复

- 现状：`REINIT GNSS` 只重发 `$PQTMTAR`/NMEA 使能命令，不重置 RTK/移动基线；
  100°/s 掉 Float 后软件目前不能自动恢复。
- 建议：
  - 增加 `GNSS RECOVER` / 自动检测：`qual!=4` 且位置固定、静止持续例如 20–30 s 时，
    重发初始化命令；若模块支持软复位（需实测确认 `$PAIR023`/`$PQTMSRR` 等），
    做一次软复位后重新下发 init 命令并等待观察；最多重试 1–2 次，失败则标记
    GNSS 航向故障并保持 fail-silent，不要无限重启；
  - 注意硬件：当前 ESP32 没有直接控制 LC29H 主/从的 `RESET_N`/供电，
    只有主 `RESET_CTL → 从 RESET_N`；如需可靠冷复位，建议硬件将复位/电源使能
    接到空闲 GPIO（下一会话若可改硬件一起做）；
  - 若原地重启后仍 `qual=5`，说明是环境/多径/屋顶反射（见 P1-4），软件无法强行恢复。

### P1-4：墙壁/多径环境与诊断

- 四周围墙/金属反射会造成移动基线多径/NLOS/相位污染，表现为位置正常但
  `$PQTMTAR` Float 或偶发跳变；100°/s 快速转动更易失锁；
- 现场建议：天线架高远离女儿墙/金属面、保持开阔天空和共同地平面；换位置对比
  `qual/bl/acc/nsat`/C/N0；
- 软件：诊断区显示每颗天线 C/N0、`qual/bl/acc` 和固定状态历史；GNSS 固定质量差时
  自动标注“多径/环境可疑”。

### P1-5：网页显示与状态区分

- `src!=GNSS` / `fix=false` 或 `qual!=4` 时：**不要用暗红针画跳动的 `gnsshd`**；
  隐藏红针、或固定显示“GNSS 未固定（Float）/无数据”；并保留诊断字段供查看；
- 大号发布航向旁明确显示来源（`GNSS/Compass/EKF hold/NONE`）及可靠性；
- 更新 `host_test/web_dom_check.js` / `web_page_check.py` 覆盖未 Fixed 场景；
- 避免用户把未固定原始 GNSS 值误当成导航输出。

### P1-6：磁差（DEC）与地区适配

- 当前 `DEC=-3.0°` 为本地值（`true = magnetic + DEC`，东正西负），手动设置
  `SET DEC=<deg>` 写 NVS；按 WMM2025 本位置/日期应为 **−3.42°**，当前约残差
  +0.42°，建议改为 `SET DEC=-3.42`；换地区必须按 WMM/NOAA 更新（否则所有磁航向固定偏移）；
  可选实现：根据 GNSS 经纬度查 WMM 自动建议/计算 DEC（保留手动覆盖），
  或者至少在 CFG/报告中提示当前 DEC 与经纬度是否明显不符；
- 不要把 `DEC` 与 `MYAW`（磁安装偏航）、`HOF`（GNSS 基线偏航）混淆。

### P1-7：测试程序/数据采集改进

- 100°/s 动态残差受治具位置 HTTP 轮询约 5 Hz 限制（每拍约 20°）；若要更精确
  分析高速动态，需要提高位置/时间同步采样率（固件内部记录或 UDP 流 ≥20 Hz）；
- T3/T7 增加自动质量判定：要求 `qual=4` 才计 GNSS 迟滞/静态统计，
  Float/离群点单独记录；T7 增加 roll/rot 扰动超阈值标记；
- 5 圈/方向对馈线有机械风险（虽净转角为零），后续大圈数测试前确认滑环/线缆余量；
- 可选：磁校准模型升级为完整 3×3 软铁/椭球拟合（当前 `CAL STATUS` 已有
  `CAL MAT` 字段；确认交叉轴项/离线拟合流程，先离线验证再写 NVS）。

---

## 5. 建议复测与验收顺序（下一会话）

1. 先核对工作树未提交改动，然后实现 P0-1/P0-2；运行
   `sh host_test/run_host_tests.sh`（必须全过）并 build/OTA 罗经；网页同步改 P1-5。
2. 室外（尽量远离墙壁/多径）恢复 GNSS Fixed（必要时软复位/断电重启），确认
   `src=GNSS/fix=true/qual=4/bl≈1.10–1.18 m/acc<1°`。
3. 复测 T5：10/20/30°/s 和 100°/s（每方向 5 圈）；验收目标建议：
   - 正常速度下 GNSS 真航向速率比 ≥0.99、残差 RMS ≤1–2°；
   - 100°/s 下发布/EKF 速率比 ≥0.99（接近直读磁 ~0.999），且 GNSS 异常突跳
     不会拉走发布航向；IMU/磁补位连续、无跳变；
   - GNSS qual!=4 时网页红针隐藏/冻结且诊断分数可见。
4. 复测 T3（磁迟滞 ≤1°、电机回差 <0.1°）、T7（静态 1σ/漂移与扰动点）和
   多径/墙壁位置对比；写新报告与 CSV 到 `test_jig/test_data/`。

---

## 6. 文件与提交索引

- 报告：
  - `TEST_REPORT_AFTERNOON_20261231.md`（本文件，总交接）
  - `TEST_REPORT_T3_T5_T7_20261231.md`
  - `TEST_REPORT_T5_100DPS_5TURN_20261231.md`
  - `TEST_REPORT_GNSS_ROOFTOP_20261231.md`
  - `TEST_REPORT_HANDOFF_20261230.md`
- 脚本：
  - `host_test/rooftop_tests.py`
  - `host_test/rooftop_analyze.py`
  - `host_test/imu_vibe_check.py`
- 原始数据（`test_data/`）：
  - `t3_backlash_samples_20261231.csv`
  - `t5_dynamic_20261231.csv` / `t5_segments_20261231.csv` /
    `t5_compass_http_20261231.csv`
  - `t5_dynamic_100dps5t_20261231.csv` / `t5_segments_100dps5t_20261231.csv` /
    `t5_compass_http_100dps5t_20261231.csv` / `t5_cal_100dps5t_20261231.json`
  - `t7_static_samples_20261231.csv`
  - `mag_sweep_gnss_rooftop_20261231.csv`
  - 分析汇总：`t3_t5_t7_analysis_20261231.txt`
- 相关提交：
  - `81a9f0d` 完成 T3/T5/T7 采集与分析
  - `12b3fb8` 100°/s ×5 圈采集与分析
  - `c6a1e82` 首轮楼顶 GNSS 联测报告
  - `ea42e82` 任务文件现场地址/基线补充
  - `38b75d0` IMU 自恢复 + MOTOR HOME；`5f01ce8` QUIET 1.0°/s + GNSS 门控
- 当前工作树注意：另有未提交的 `firmware/main/` 与 `test_jig/main/` 修改，
  接手先 diff 确认。
