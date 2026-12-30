# 测试程序改进清单 — 给下一会话执行

> 来源：`test_jig/TEST_REPORT_MAG_INDOOR_20261230.md`、三份 CSV、`test_jig/host_test/imu_vibe_check.py`，
> 以及对 CSV 的重新统计/正弦拟合。
> 当前基线：`test_jig` commit `eec6711`（固件 `test_jig 0.1.0`，罗经 `firmware/`）。
> 目标：让 `TEST MAG` 能区分「磁校准/环境误差」「EKF 动态滞回」「治具机械抖动」，
> 并把机械晃动、轮询样本数、遥测速率等测试质量问题收敛掉。

---

## 0. 已确认的数据事实（改代码前先看）

- **IMU 本体正常、静止很稳**：静止 10 s（114 样本）roll/pitch 峰峰 0.007°/0.013°，
  加速度噪声 ~0.5 mg，陀螺噪声 0.02°/s，`|B|` std 0.08 µT；I2C 无错。
- **静态陀螺偏置**（不是抖动）：X +1.09°/s、Y −3.13°/s、Z −0.334°/s。
- **转台停后存在明显弹性振荡**：电机编码器已 `reached` 停止后，陀螺 Z 仍有 ±10~31°/s
  衰减振荡约 4~6 s，roll 同步摆 ±0.7°；`SETTLE` 0.35→4.0 s 后 sweep RMS 从
  **8.78°→6.40°**，说明机械晃动是误差来源之一。
- **sweep 误差是系统周期误差，不是噪声**：
  - settle 0.35 s CSV：均值 −7.35°，1 次谐波 6.49°，2 次谐波 1.66°，拟合残差 0.76° RMS；
  - settle 4.0 s CSV：均值 −3.98°，1 次谐波 **6.69°**，2 次谐波 **2.26°**，残差 **0.30° RMS**。
  - 这种形状典型指向：磁力计校准残差（硬磁/软磁模型或环境角度相关干扰）与/或 EKF
    磁修正过慢；必须先把「直读校准磁航向 `magcalhd`」和「发布 `hdg_mag`」分开记录。
- **校准说明**：校准是在同一 39 µT 环境做的，不要按“旧环境校准”处理；但当前固件校准
  仍是逐轴 min/max + 缩放（当前 `CAL STATUS`: offsets=(1.9,-10.9,-1.4) µT，
  scales=(0.987,0.948,1.074)），没有交叉轴软铁项；且治具电机/金属件可能产生随角度
  变化的磁场干扰（静态校准吸收不掉）。
- **CSV 目前只记 `hdg_mag`（EKF 发布）**，没记 `magcalhd`（直接校准磁航向）——这是
  下一步最关键的区分手段。
- 治具 `/status.json` 已有 `m_pos/m_motor/m_reached/m_en` 等；`jig_compass.c` 已解析
  `magcalhd/maghdg/roll/pitch`，但 `jig_test.c` 没用进结果。
- UDP `$HCLPI` 配置 20 Hz 但实测只有约 11–12 Hz（`hc_udp.c` 用 `vTaskDelay()` 而不是
  `vTaskDelayUntil()`，工作耗时吃掉周期）；振动分析时注意采样率/混叠。

---

## 1. P0：`test_jig/main/jig_test.c` 增加直读磁航向等列

### 1.1 记录字段

在 `test_row_t` / `sample_t` 增加并在 CSV 末尾**追加**列（保持原有列顺序不变，
避免破坏既有分析脚本）：

```
idx,target_deg,motor_pos_deg,motor_delta_deg,mag_avg_deg,mag_delta_deg,mag_err_deg,
true_avg_deg,true_delta_deg,true_err_deg,n_mag,n_true,valid,kind,
magcal_avg_deg,magcal_delta_deg,magcal_err_deg,n_magcal,
magraw_avg_deg,raw_err_deg,
rot_avg_dps,rot_std_dps,roll_avg_deg,roll_std_deg,pitch_avg_deg,pitch_std_deg,
b_avg_uT,b_std_uT,quiet_ms
```

最小必须实现：`magcal_avg_deg,magcal_delta_deg,magcal_err_deg,n_magcal` 和
`magraw_avg_deg`；有条件的字段可后续加，但建议一次把 `roll/pitch/rot/B` 的均值/标准差
一起记上，便于定位机械晃动和 IMU 静音判定。

### 1.2 采样逻辑

- `sample_dwell()` 现在只对 `c.valid` 下的 `c.hdg_mag` 做圆周平均；增加：
  - 校准后直读磁航向：`c.has_cal && isfinite(c.magcalhd)` 时做圆周平均，计 `n_magcal`；
    **不要用 `c.valid` 门控 `magcalhd`**（它是直接磁测角，与航向来源无关，只要新鲜且
    校准有效即可；`jig_compass.c` 已经解析到 `has_cal/magcalhd`）。
  - 原始诊断角：`c.has_raw` 时同样做圆周平均，记 `magraw_avg_deg`（仅供诊断）。
  - 线性量 `roll_deg/pitch_deg`（`jig_compass.c` 已解析，当前 compass `/status.json`
    可能缺字段，见 §4）计算均值和标准差；`rot` 若 compass 暴露则均值/标准差；否则从
    `magcalhd` 相邻样本差分估计稳定度。
- 每点参考值在 index 0 记录（`ref_magcal`），计算：
  - `magcal_delta = wrap180(mean_magcal - ref_magcal)`
  - `magcal_err = wrap180(magcal_delta - motor_delta)`
  - 同样算 `raw_err`；`magcal_err` 纳入 RMS/max 统计（可同时保留现有 `mag_err`）。
- `run_test()` 的 DONE 统计行建议同时输出：
  `MAG RMS=... max=... | MAGCAL RMS=... max=...`，并在 `jig_test_status_t` 增加
  `rms_magcal/max_magcal/have_magcal_stats`（供 `/status.json` 和 `jig_cmd.c` 的
  `TEST STATUS` 输出）。

### 1.3 采样点数 / 轮询周期

- `jig_compass.c` 的轮询循环现在是 `vTaskDelay(200 ms)` + HTTP 耗时，`sample_dwell`
  每 1.5 s 只得到 4~6 个独立样本（靠 `ts_us` 去重）。建议：
  - 把 compass 轮询周期降到 100 ms（`COMPASS` 任务周期可加配置；HTTP LAN 本机够快），
    或在 `TEST MAG` 时临时切到更快轮询；
  - `sample_dwell` 的最小样本数保持 ≥3，DWELL 默认≥2 s 更稳；记录实际 `n_magcal`。

---

## 2. P0：增加「等待 IMU 安静」而不是只靠固定 `SETTLE`

### 2.1 目标

脉冲点动后机械振荡持续 4~6 s；固定 `SETTLE=4.0` 仍可能残留。新增可选的安静等待：

```
TEST MAG STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10
```

- `QUIET=<秒>`：到位后等待条件满足的最短连续稳定时间；`0` = 关闭（兼容旧命令）。
  缺省建议先保持 `SETTLE` 逻辑不变，只有带 `QUIET=` 时启用新逻辑。
- 超时保护：总等待上限 15 s（可硬编码或参数），超时也继续测试并在 `quiet_ms` 标记
  /日志警告。

### 2.2 判据（按可用数据优先级）

1. 若罗经 `/status.json` 提供 `rot`（`°/s`）、`roll`、`pitch`：
   - 连续窗口内 `|rot| < 0.5°/s`（可调），`roll`/`pitch` 相邻变化 < 0.05°（约 100 ms 轮询），
     且 `magcalhd` 圆周变化 < 0.1°；满足连续 `QUIET` 秒后开始 dwell。
2. 若没有 `rot`/`roll`/`pitch`（依赖 §4，尚未加）：
   - 用 `magcalhd` 的连续变化判据：在长度 ≥ `QUIET` 的窗口内 `|wrap180(Δmagcalhd)| < 0.1°`
     （按采样率归一化），超时 15 s 后继续。
   - 可另加 jig 侧兜底：检测到 `m_reached` 后至少等待 `SETTLE` 秒。

### 2.3 记录

在 CSV 的 `quiet_ms` 记录实际等待时间；日志/`TEST STATUS` 打印等待是否超时、用于判定的
样本数；便于回看哪些点仍被残余振荡影响。

---

## 3. P0：`test_jig/host_test/imu_vibe_check.py` 改进

当前问题：

- `phase` 只有 `pre` / `move`，没有 `move` 结束后的分段；报告里的「停后 0–3 s / >3 s」
  是手工按时间切的；
- `t_move = el` 取在发起 HTTP 之前的 `el`，`moved_at` 计算了但未使用；
- 没记录治具电机位置/`m_reached`，无法从 CSV 自动对齐实际运动起止；
- 统计只按全文件输出，不自动输出各 phase 的统计和振荡衰减时间。

改进要求：

1. 脚本在采集循环中同时轮询治具 `GET /status.json`（例如每 100–200 ms，独立线程或轮流
   `urllib`），在 CSV 追加列：
   `jig_pos_deg,jig_reached,jig_en`
2. `phase` 改为自动分段：
   - `pre`：发出 JOG 前（用实际发送命令的时刻 `t_cmd`，修复 `t_move` 时间基准；
     删除/使用 `moved_at`）；
   - `move`：`t_cmd` 到 `jig_reached` 首次为 true（或电机位置首次停在目标附近）；
   - `post`：`reached` 之后；若需报告里的 0–3 s / >3 s，再按 `t_reached` 派生，
     不要再手工切。
3. 结束统计按 phase 分开打印：`roll/pitch` 的 mean/std/p2p、`gx/gy/gz` mean/std/p2p、
   `acc_norm` std/p2p、`mag_norm` std，以及：
   - 运动期间陀螺峰值/积分角度（对 `gz` 去静态偏置后按时间积分）；
   - 停后 `|gz|` 衰减到 <1°/s 所需时间（振荡衰减时间）；
   - 记录实际采样率（当前 ~11–12 Hz），提示与 TLM **配置**速率的差异。
4. `--move` 结束后的回程 `RET` 命令应记录回程是否完成（或提供 `--no-return`）；
   不要把回程震动混进 post 统计。
5. 可选：增加 `--compass http://<ip>` 参数，直接用罗经而不是写死默认；日志保存原始
   `$HCLPI` 每行时间戳；保持纯标准库。

---

## 4. P1：罗经固件配套（如另一会话可改罗经侧）

这些是让测试程序能做静音等待/定位问题的支撑，属于小改：

1. `firmware/main/hc_web.c`：`/status.json` 增加
   `"roll":%.2f,"pitch":%.2f,"rot":%.2f`（来自 `hc_solver_nav()` 的
   `roll_deg/pitch_deg`、`rot_rads*RAD2DEG`；字段缺失时 jig 已有 `has_roll/has_pitch`
   解析会自然变可用）。`jig_compass.c` 已经在等这些字段。
2. `firmware/main/hc_udp.c`：`tlm_task` 末尾 `vTaskDelay(pdMS_TO_TICKS(1000/rate))`
   改为 `vTaskDelayUntil`（或扣除处理耗时），确保 `TLM RATE=20` 真正 ≈20 Hz；
   否则振动采集采样率只有 11–12 Hz，无法分析较高频率。
3. 校准/EKF（后续单独评估，不在本次测试程序硬改动里混）：
   - 当前 EKF 磁测量 σ=15° 偏松，动态航向主要靠陀螺；可在确认校准可靠后降到 3–5°
     并加干扰门限；先在 host `solver_test` 回归；
   - 如需消除残余一次/二次谐波，评估校准从逐轴 min/max 升级为完整椭球拟合
     （`mag_fit.py` + `hc_cfg` 存储交叉轴项），先用 `CAL REC ON` 存档数据离线验证。

---

## 5. 测试流程/文档改进（不涉及大量代码）

1. 在 `test_jig/README.md` 写明新参数示例：
   ```
   TEST MAG STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10
   ```
   以及 CSV 新列含义、旧列保持兼容。
2. 增加一次「电机通电 vs 断电」对照记录（用于判断角度相关磁干扰）：
   - 正常 `TEST MAG ... SETTLE=4`；
   - 在相同起点，用 `MOTOR DISABLE`/断电（注意转台可能需手动定位）后读若干角度的
     `magcalhd`（可写个简单 `TEST MAG` 的只读/手动点动模式，或在报告中记录手动结果）；
   - 若关电机后误差正弦幅值明显下降/消失 → 治具电机磁干扰，不是校准算法问题。
3. 跑完 `TEST MAG` 后等待静止、再记录 `CAL STATUS` 与 `status.json` 的 `B/bridge/
   magcalhd/hdg_mag`，写入测试记录，避免下次又只能看旧 CSV。
4. 复测结果验收建议（写进报告标准）：
   - 机械静音后全 sweep RMS ≤1.0°、max ≤2.0° 为目标；
   - 若 `magcal_err` 仍 >3° 而 `mag_err` 也大 → 校准/环境；
   - 若 `magcal_err` 小、`mag_err` 大 → EKF/陀螺问题（记录约 1–2 s 的收敛时间差）。

---

## 6. 建议实现顺序与验证清单

- [ ] `jig_test.c` 增加 `magcal` 列 + DONE/status 统计；重新编译烧治具；
      用 `TEST MAG STEP=30 DWELL=2 SETTLE=4` 验证 CSV 含非空 `magcal_avg_deg`、
      `magcal_err_deg`、`n_magcal`。
- [ ] 实现 `QUIET=` 等待（先用 `magcalhd` 稳定判据，compass 加 `rot/roll/pitch`
      后切到 gyro 判据）；验证日志记录 `quiet_ms`、超时保护和原有 `SETTLE` 兼容。
- [ ] 改 `imu_vibe_check.py` 自动 phase 分段、jig 状态列、分 phase 统计与振荡衰减时间；
      用现有 `imu_static`/`imu_move` 跑通回归（数据格式兼容）。
- [ ] （可选/配套）compass `/status.json` 加 `roll/pitch/rot`；`hc_udp.c` 用精确周期。
- [ ] 更新 `test_jig/README.md`，并在新测试报告里写明本次 CSV 列与判定方法。

### 快速验证命令

```bash
# 治具构建/烧写（按 test_jig/README.md 的 idf.ps1 流程）
# 运行带安静等待的 sweep
curl -s "http://192.168.6.164/cmd?c=TEST%20MAG%20STEP=30%20DWELL=2%20SETTLE=0.5%20QUIET=0.8%20RPM=10"
curl -s http://192.168.6.164/test.csv -o mag_sweep_new.csv
# 采集振动对照
python test_jig/host_test/imu_vibe_check.py --seconds 12 --move 30 --rpm 20 \
       --jig http://192.168.6.164 --out imu_move_new.csv
```

（注意：`test_jig` 侧任何对 `test.csv` 的列变更先做向后兼容——旧列在前，新列追加；
老的 CSV 分析脚本不要被破坏。）
