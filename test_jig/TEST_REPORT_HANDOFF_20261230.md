# 测试报告交接 — 2026-12-30 最新状态（含“安装方向可能反 180°”）

> 本文件是给下一个会话的**最新交接报告**。历史过程/原始分析见
> `test_jig/TEST_REPORT_MAG_INDOOR_20261230.md`（第 1–8 节）与本文件引用的 CSV。
> 当前最高优先级：**罗经 IMU 掉线 + 安装方向疑似反转 180° / 归零位变化**。

---

## 1. 当前结论（一句话）

- 夹具已紧固；治具太重不能用来做磁校准；承托板 + 罗经板已一起校准；电机距 PCB
  约 80 cm。
- **发现罗经 IMU 目前又处于掉线状态**：`STAT: imu=none`，`src=NONE valid=0`，
  `hdg_mag/hdg_true=null`；之前 `REINIT SENS` 能暂时恢复
  `LSM6DS3TR-C @0x6B who=0x6A`，但稍后又掉。需先查硬件连接/供电并修固件自恢复。
- 用户怀疑紧固时**把安装方向装反了 180°**，导致归零位变化：紧固/接线后罗经航向
  从约 **329°** 变为约 **134°**（差约 +165°/−195°，接近 180°+残余），
  roll/pitch 也从 −0.78°/−1.0° 变为 +0.4°/+2.8°；转台/传感器状态改变
  （`m_pos≈0` 是旧计数，`sensor DO=0 open, edges=0`，归零未重新建立）。

---

## 2. 当前设备状态（2026-12-30 抓取）

### 2.1 测试治具（独立 ESP32-S3，`test_jig/`）

| 项 | 值 |
|---|---|
| IP | `192.168.6.164`（STA `LivensOffice2`），AP `HCjig`/`jig12345` `192.168.4.1` |
| 固件 | `test_jig 0.1.0`；当前跑 commit 系列 `ba0c0bd` → `dff26be`（P0 改进） |
| OTA 槽 | `slot=ota_0`（双槽回滚） |
| 电机 UART | UART1 TX=GPIO17 / RX=GPIO18，115200 8N1，地址 1，校验 `0x6B`（Emm） |
| 电机版本 | `FW=207 HW=ser2/type4/ver20`（X42S） |
| 几何参数 | `steps_per_rev=3200`，**`gear_ratio=6.0`**，`dir_invert=0`（20T:60T × 15T:30T = 6:1） |
| 电机状态 | `m_ok=true`，`m_pos≈0.0°`，`m_flags=3`（en+reached） |
| 传感器 | ITR9606 DO=GPIO16；当前 `s_lvl=0`（open）、`s_edges=0`、`s_age=-1`（归零基准未建立） |
| 测试 | 空闲；`t_msg=""` |
| 最近 OTA | `dff26be` 的 `build_local/test_jig.bin` 已通过网页 OTA 到 `ota_0` |

### 2.2 被测罗经（`firmware/`，IP `192.168.6.242`）

| 项 | 值 |
|---|---|
| 固件 | `HybridCompass fw 0.6.0-bench`，`slot=ota_1`，`ID` 已加 `roll/pitch/rot` |
| 当前输出 | **`src=NONE valid=0`**，`hdg_true=null`，`hdg_mag=null`（被安全门抑制） |
| 当前传感器 | `STAT: imu=none | mag=MMC5983MA`，`B≈37 uT`，`magcal=stored` |
| 诊断航向 | `magcalhd≈134°`，`maghdg≈154°`，`magdec=-3.0`，`myaw=0.0` |
| IMU 现象 | 约 `up=2949s` 时再次 `imu=none`；日志 `read errors imu=0 mag=0`，无错误计数，但 `hc_sensors_init` 在“只有磁力计探到”时也会判定初始化成功，导致不会每 5 s 自动重探 IMU。`REINIT SENS` 可恢复 `LSM6DS3TR-C @0x6B who=0x6A`（但可能再次掉线）。 |
| 历史航向 | 紧固/接线前 `hdg_mag≈329°`、`roll≈-0.78°`、`pitch≈-1.0°`；之后 `≈134°`、`roll≈+0.4°`、`pitch≈+2.8°` |

> **重要**：当前 `src=NONE` 是因为 IMU 缺失，磁输出被门控，不是磁传感器没数据
> （`magcalhd` 仍在更新）。下一会话需先确认 `STAT` 的 `imu=` 恢复，再跑测试。

---

## 3. 安装方向疑似反 180° / 归零位变化：影响分析

用户反馈：“可能我把安装方向搞反了 180°，导致归零位变化。”

已知变化：
- 罗经航向从 ~329° → ~134°（约 180° 反转 + 安装倾角/回转残余）；
- roll/pitch 改变（板/转台转过约 180° 后，若转轴略倾斜，roll/pitch 会取到反相值）；
- 电机 `m_pos` 读 0 不等于物理归零正确；传感器 `DO=0`、`edges=0`，归零参考丢失；
- **180° 安装反向本身**：
  - 纯水平面内整体转 180° **不会**改变旋转方向（CW 仍为顺时针），所以相对角度
    误差测试中常值偏置会抵消；它改变的是**绝对航向偏置**（磁 `MYAW`/基线
    `HOF` 方向）和**机械零点/传感器挡片相位**；
  - 如果传感器挡片/归零标志也随板/承托整体转了 180°，归零位会整体偏移约 180°，
    需要重新建立零点；
  - 如果安装倾角/转轴垂直度也变了，roll/pitch 随角度的变化会改变，可能影响
    磁倾角补偿误差（需重新检查水平度/转轴垂直度）。

**下一会话必须先确认**：
1. 物理上罗经板/承托的 X 轴（基线/船头方向）、IMU/mag 轴向、传感器挡片位置是否
   相对之前转了 180°；若是，是重新装回还是通过配置补偿（`MYAW` / `HOF`）。
   注意：`MYAW` 是磁罗经 X 轴偏航偏置，`HOF` 是 GNSS 基线到船头偏置；两者不是
   同一件事，需按实际哪一部分装反处理，不能只改一个。
2. 归零位：重新建立机械零（传感器边沿回零尚未实现；可先手动把挡片对准后
   `MOTOR ZERO`，或先实现回零状态机）。当前 `sensor DO=0 open`，`edges=0`。
3. IMU 掉线：检查 9 轴模块连接/供电/地址（当前恢复时是 `LSM6DS3TR-C @0x6B
   who=0x6A`）；修 `hc_sensors_init` / 自恢复：只有磁力计时不要置
   `s_sens_init_ok=true`，或 IMU 读数缺失超过阈值时触发重新探测。
4. 重跑测试前先确认：`STAT imu=LSM6DS3TR-C...`、`src=MAG valid=1`、
   `t_status` 正常、`MOTOR CFG` 仍是 `steps=3200 ratio=6.0`。

---

## 4. 已完成的测试程序改进（供接手继续用）

当前 `test_jig/` 关键提交：`ba0c0bd`（自动 MAG 测试）、`eec6711`（SETTLE + IMU
报告）、`dff26be`（按 `TEST_PROGRAM_IMPROVEMENTS.md` 的 P0/P1 改进）。

### 4.1 可用命令

```bash
# 罗经 /status.json 轮询地址（NVS 保存；当前 192.168.6.242）
curl "http://192.168.6.164/cmd?c=COMPASS%20STATUS"
curl "http://192.168.6.164/cmd?c=COMPASS%20HOST%3D192.168.6.242"

# 推荐磁航向扫描（QUIET 等 IMU 稳定；SETTLE 保底）
curl -s "http://192.168.6.164/cmd?c=TEST%20MAG%20STEP=30%20DWELL=2%20SETTLE=0.5%20QUIET=0.8%20RPM=10"
curl -s http://192.168.6.164/status.json
curl -s http://192.168.6.164/test.csv -o mag_sweep.csv

# 手动点动/回起点
curl "http://192.168.6.164/cmd?c=MOTOR%20JOG%2030%20SPD=10%20ACC=50"
curl "http://192.168.6.164/cmd?c=MOTOR%20JOG%20-30%20SPD=10%20ACC=50"
curl "http://192.168.6.164/cmd?c=MOTOR%20CFG%20STEPS=3200%20RATIO=6%20INVERT=0"
```

- `TEST MAG|GNSS|INTEG` 参数：`STEP=`, `DWELL=`, `SETTLE=`, `QUIET=`, `RPM=`；
  `QUIET` 0 关闭，>0 表示到位后等 IMU 连续稳定该秒数（有 `rot/roll/pitch` 时用
  `|rot|<0.5°/s` 且相邻 roll/pitch 变化 <0.05°；否则回退 `magcalhd` 稳定判据；
  最长 15 s 超时保护并记入 `quiet_ms`）。
- `test.csv` 新列（旧列在前保持兼容）：
  `magcal_avg_deg,magcal_delta_deg,magcal_err_deg,n_magcal,magraw_avg_deg,raw_err_deg,
  rot_avg_dps,rot_std_dps,roll_avg_deg,roll_std_deg,pitch_avg_deg,pitch_std_deg,
  b_avg_uT,b_std_uT,quiet_ms`
- 罗经固件配套：`/status.json` 已增加 `roll,pitch,rot`；`hc_udp.c` 已按耗时扣减
  `vTaskDelay`（`TLM STATUS sent` 实测 20 Hz；PC 接收端捕获约 11–12 Hz 是网络/接收丢包）。
- `host_test/imu_vibe_check.py` 已支持：后台轮询治具状态并写入
  `jig_pos_deg,jig_reached,jig_en`，自动 `pre/move/post` 分段、分 phase 统计、
  gyro 峰值/积分、停后衰减时间、`--no-return` 等。

### 4.2 已有数据（都在 `test_jig/test_data/`）

| 文件 | 说明 |
|---|---|
| `mag_sweep_indoor_20261230.csv` | 初始 sweep：settle 0.35s，ratio 6，RMS 8.78°/max 14.87° |
| `mag_sweep_indoor_settle4s_20261230.csv` | SETTLE=4：RMS 6.40°/max 12.29° |
| `mag_sweep_quiet_20261230.csv` | QUIET 改进后：MAG RMS 5.75°/max 11.42°，**MAGCAL RMS 5.41°/max 10.44°** |
| `imu_static_20261230.csv` / `imu_move_20261230.csv` | 紧固前 IMU 振动数据（旧格式） |
| `imu_static_20261230_p0.csv` / `imu_move_20261230_p0.csv` | P0 脚本改进后的 IMU 数据（含 jig 状态与自动 phase） |
| `imu_move_tight_20261230.csv` | 夹具紧固后点动 IMU 数据（含 jig 状态/自动 phase） |

### 4.3 历史数据要点（便于接手判断）

- 改进后 QUIET 测试（`TEST MAG STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10`）：
  - 12 点完成并回起点；`MAG RMS=5.75 max=11.42`，`MAGCAL RMS=5.41 max=10.44`；
  - **`magcal_err` 与 `mag_err` 逐点几乎一致** → 误差主要来自磁力计/校准模型/环境，
    **不是 EKF/陀螺动态滞后**；
  - `quiet_ms` 1.35–8.30 s（未超时）；220° 点 `roll_std=0.573°` 异常需留意。
- IMU：
  - 静止很稳（roll/pitch p2p 0.005–0.013°，acc σ0.005–0.007 m/s²，gyro σ0.02°/s）；
  - 点动后存在停后振荡：紧固前 post 0–3 s gz p2p ~25.8°/s、衰减约 4.0 s；
    紧固后 roll/pitch/acc p2p 明显下降（0.294→0.117°，0.354→0.116 m/s²），
    但 gz p2p 仍 ~22.6°/s、衰减 ~4.4 s、post 积分残余偏航 −0.23°（改善）。
  - 详细数字见旧报告第 6、7、8 节。
- 测试过程中转台倾斜：roll/pitch 随角度约 1–2° 变化，可能为转轴/台面倾斜；
  同时磁校准模型仅为逐轴 min/max + 对角缩放（无交叉轴软铁），残余 1/2 次谐波
  与此吻合；这是后续排查方向，不代表需要重新在治具上做磁校准。

---

## 5. 建议下一会话的处理顺序

1. **先修 IMU 掉线**：
   - 硬件：检查 LSM6DS3TR-C（@0x6B/0x6A）模块供电、I2C 接线/焊点/连接器；
     当前 `STAT imu=none`，`mag=MMC5983MA` 正常，`REINIT SENS` 可临时恢复。
   - 固件：`firmware/main/imu_mag.c` / `app_main.c` 的传感器自恢复逻辑——
     只有磁力计探测成功时不要置 `s_sens_init_ok=true`，或让 IMU 缺失/读失败
     持续触发重新探测；确认 `STAT imu=` 长期正常。
2. **确认并修正 180° 安装方向与归零位**：
   - 检查板/承托相对船头基线、IMU/mag 轴、传感器挡片是否 180° 反向；
   - 若反向：物理装回或按正确语义调整 `MYAW`（磁罗经）与 `HOF`（GNSS 基线）
     并记录；确认旋转方向仍一致（180° yaw 不应翻转旋转符号）；
   - 重新建立机械零点：当前 `sensor DO=0 open, edges=0`，归零状态机未实现；
     可手动对准用 `MOTOR ZERO`，或先实现传感器边沿回零（`MOTOR HOME`）。
3. **复测**：
   - 先确认 `STAT imu=...`、`src=MAG valid=1`、`MOTOR CFG`（3200 / ratio6）；
   - 重跑 `TEST MAG STEP=30 DWELL=2 SETTLE=0.5 QUIET=0.8 RPM=10`，保存新 CSV
     到 `test_jig/test_data/`，与 `mag_sweep_quiet_20261230.csv` 对比；
   - 若需要进一步区分：加完整 3×3 软铁/椭球模型离线拟合、检查转轴垂直度/
     台面倾斜（roll/pitch 随角度 1–2°）；GNSS 航向 `TEST GNSS` 室外单独测，
     最后 `TEST INTEG` 整合测试。
4. **别忘了**：当前测试控制器与罗经设备均由网页/OTA 管理，无串口依赖；
   罗经 IP `192.168.6.242`，治具 IP `192.168.6.164`；`firmware/main/hc_web.c`
   与 `hc_udp.c` 的 P1 修改已提交（commit `dff26be`）。

---

## 6. 文件与提交索引

- 最新报告（本文件）：`test_jig/TEST_REPORT_HANDOFF_20261230.md`
- 历史详细报告：`test_jig/TEST_REPORT_MAG_INDOOR_20261230.md`
- 改进清单：`test_jig/TEST_PROGRAM_IMPROVEMENTS.md`
- 测试程序：`test_jig/`（`main/jig_test.c`, `main/jig_compass.c`, `main/jig_motor.c`,
  `main/jig_sensor.c`, `main/jig_web.c`, `main/jig_cmd.c`, `host_test/imu_vibe_check.py`）
- 相关提交：
  - `ba0c0bd` 自动 MAG 测试 + 罗经轮询 + 6:1 减速比
  - `eec6711` SETTLE 参数 + IMU 振动专项报告
  - `dff26be` TEST_PROGRAM_IMPROVEMENTS P0/P1 改进（magcal 列、QUIET、
    imu_vibe_check 改进、罗经 roll/pitch/rot、hc_udp 周期）
  - `910cc13` 紧固后 IMU 复查（发现 IMU 掉线；旧校准/电机排除说明）
- 当前原始 CSV：`test_jig/test_data/`（见 4.2）


---

## 7. 2026-12-31 归零后复测（另一个会话改为 commit `38b75d0` 后）

### 7.1 软件/硬件状态

- 罗经/治具已包含另一会话的修改：`38b75d0 fix(firmware,test_jig): 按交接报告修 IMU
  自恢复 + 增加 MOTOR HOME 边沿回零`。
- 测试时罗经 `src=MAG valid=true`，IMU 正常（修复后 9 轴链可用）；治具
  `slot=ota_1`，电机在线，`steps=3200 / ratio=6.0`。
- 执行 `MOTOR HOME`：`HOME searching 370 deg + at 10 RPM` → 找到传感器上升沿并
  `0A` 清零，报 `pos=0.01 deg`；制停过程中传感器边沿有短暂抖动，静止后
  `DO=1`（blocked）、`m_pos=0.0°`，归零位建立成功。

### 7.2 复测命令与结果

```bash
curl "http://192.168.6.164/cmd?c=TEST%20MAG%20STEP=30%20DWELL=2%20SETTLE=0.5%20QUIET=0.8%20RPM=10"
```

```
DONE MAG: 12 pts, MAG RMS=6.89 deg, max=12.00 deg | MAGCAL RMS=5.83 max=11.28
```

原始 CSV：`test_jig/test_data/mag_sweep_homed_20261231.csv`

| idx | target | motor | mag_err | magcal_err | n_magcal | rot_avg | rot_std | quiet_ms |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 | 0 | 0.00 | 0.00 | 0.00 | 8 | +0.631 | 0.019 | 15516 |
| 1 | 30 | 30.00 | −8.615 | −5.545 | 6 | +0.560 | 0.012 | 15518 |
| 2 | 60 | 60.00 | −9.932 | −8.947 | 6 | +0.480 | 0.028 | 14169 |
| 3 | 90 | 90.00 | −12.002 | −11.277 | 5 | +0.452 | 0.012 | 7808 |
| 4 | 120 | 120.00 | −11.021 | −9.209 | 7 | +0.444 | 0.015 | 8557 |
| 5 | 150 | 150.00 | −8.207 | −5.883 | 6 | +0.438 | 0.022 | 8109 |
| 6 | 180 | 180.00 | −5.404 | −3.345 | 4 | +0.452 | 0.022 | 9162 |
| 7 | 210 | 210.00 | −4.284 | −2.179 | 8 | +0.445 | 0.022 | 6011 |
| 8 | 240 | 240.00 | −2.445 | −0.865 | 9 | +0.500 | 0.023 | 15509 |
| 9 | 270 | 270.00 | +0.423 | +1.827 | 6 | +0.483 | 0.029 | 11659 |
| 10 | 300 | 300.00 | +2.725 | +4.072 | 6 | +0.463 | 0.012 | 11362 |
| 11 | 330 | 330.00 | +1.772 | +3.647 | 9 | +0.464 | 0.353 | 2853 |

### 7.3 发现与判断

1. **QUIET 判据阈值偏紧**：本轮静止/驻留期间罗经 `rot_avg` 约 0.44–0.63°/s
   （多数 > 0.5°/s 门限），导致多数点 `quiet_ms≈15500 ms`（15 s 超时保护触发），
   而非真正满足 0.8 s 连续安静；测试耗时约 198 s。说明门限 0.5°/s 对当前 IMU
   偏置/噪声不适用，建议改为 1.0°/s 左右，或使用“变化率/噪声”判据（或先确保
   compass EKF 的 gyro bias 已收敛）。当前数据仍可用，但 `quiet_ms` 多为超时值。
2. **归零与安装方向**：`MOTOR HOME` 成功重新找到传感器上升沿并清零；归零时罗经
   `hdg_mag≈333.8°`（与历史数据不同，符合安装/零点变化）。由于测试使用相对起点
   的 Δheading 与 Δmotor 对比，**180° 安装反向只改变绝对航向/零点，不改变相对
   误差结论**。
3. **误差仍在，来源仍是磁力计本身**：`magcal_err`（直读校准磁磁航向）RMS=5.83°、
   max=11.28°，与发布 `mag_err`（6.89°/12.00°）同量级且逐点趋势一致（例如 90°：
   −12.00° vs −11.28°；330°：+1.77° vs +3.65°）。说明 ~6° RMS 相对误差主要来自
   磁力计校准模型/随角度磁场/倾斜补偿，而不是 EKF 滞后或归零零位。
4. roll/pitch 随角度仍变化约 1–2°（roll −1.0..+1.45°，pitch −0.25..+1.45°），
   提示转轴/台面倾斜或安装姿态仍需检查；这也会通过对角校准模型影响磁航向。

### 7.4 下一会话建议

- 先把 QUIET 门限调到合理值（如 `|rot|<1.0°/s` 或改用 gyro 方差/变化率判据）
  并确认 compass 的 gyro bias 收敛；否则测试会每点等 15 s 超时。
- 继续核查磁校准模型（完整 3×3 软铁/椭球拟合）与转轴倾斜；归零后先确认绝对航向
  /`MYAW`/`HOF` 的语义，再跑 GNSS 单独测试与整合测试。
- 最新原始数据：`test_jig/test_data/mag_sweep_homed_20261231.csv`。
