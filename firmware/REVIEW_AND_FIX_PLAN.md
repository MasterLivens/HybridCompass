# HybridCompass 固件审查问题清单、改进项与验证测试方案

## Codex 串口定向调试 — 2026-12-05

本节由 Codex 修改。使用 COM6 实机，仅围绕卫星定向及调试输出检查；不复查硬件设计，不做磁校准。用户给定天线中心间距 73 cm，静止、等高；后续说明天线外壳朝外倾斜。外壳朝向不等于基线俯仰，具体两天线姿态仍需确认。照片显示阳台栏杆、防护钢丝及周围楼体，因此这次不是开阔场地验收。天线顺序与真实方位未知，不能验证绝对航向。

已修改，代码旁均标注 `Codex review 2026-12-05`：
- `solver.c`：修正船首轴基线的 ENU 方向计算，消除绕该轴横滚对基线的错误影响。±60° 横滚、123° 航向 / 10° 俯仰的合成数据回归通过。
- `solver.c`：细化搜索改为固定中心，最佳与竞争候选采用相同细化跨度，并严格限制在 IMU 俯仰 ±15° 范围。原算法中心边搜索边移动，实测搜到约 ±26°；新增越界测试在修改前复现 7 个失败，修改后通过。
- `hc_cmd.c`：补齐 IMU 诊断输出中遗漏的浮点参数，并对输出函数启用编译期格式检查。此项仅修正调试文本，不修改磁罗经计算。新增命令回归通过，`-Werror=format` 编译通过。
- `hc_timebase.h`：更正同步论证注释中的单位错误（800 m/s × 20 ms = 16 m，非 16 mm），明确最近 PPS 与输出周期检查不构成观测同时性的证明。未通过放宽同步或固定门限来获得表面固定解。

验证与原始证据：
- 全套主机测试、Web 页面测试、15 个源文件及无 Wi-Fi 分支语法检查通过：`host_test/build/codex-gnss-tests-final.log`。之后新增诊断格式修正的命令回归见 `codex-cmd-format-test.log`，ESP-IDF 编译见 `codex-gnss-build-final.log`。
- 最终版本已通过 COM6 烧录并完成写入哈希校验，见 `codex-gnss-flash-delivery.log`；重启后 `GET L` 仍为 730.000 mm，IMU 诊断原始角度与温度字段恢复正常，采样时卫星未固定且输出被抑制，见 `codex-com6-delivery.log`。
- 现场配置查询 `GET L` 为 730.000 mm，记录在 `codex-gnss-config.log`。两路串口校验错误与丢包计数均为 0，PPS 边沿约差 6 微秒；两路 NAV 时间一致，原始块计数固定相差 11.4 秒。这些仅是接收与周期一致性证据。
- 第一轮修正后约 50 秒：25 条状态均为 float，候选航向 131.6°～335.6°，俯仰 −26.21°～25.60°，见 `codex-com6-after.log`。
- 加入搜索修正后约 55 秒：27 条每两秒状态中仅 1 条 FIX；另有 2 次 FIXED 状态切换日志。候选航向 107.8°～296.4°，俯仰 −15.22°～14.78°（IMU 中心约 −0.22°），RMS 0.0267～0.0853 cycle，可用双差仅 4～5 个。见 `codex-com6-final.log`。这不是逐历元固定率统计，显示 HOLD 也不代表当时卫星已经固定。

结论：已修复的计算错误通过测试，但实机仍未得到稳定、可信的卫星航向，不得宣称研发或定向验收完成。短时日志无法把剩余误差唯一归因于遮挡/反射、观测解析、采样时刻或解算鉴别能力。

下一步应先确认两天线的朝向、中心高度和与 IMU 的安装关系；在保持 73 cm 基线的开阔位置做静止及已知角度旋转对照。还需取得当前 HD8040D 固件的 `02/57` 原始块字段、载波符号/有效标志和采样时间定义：本地 ALLYSTAR 二进制协议 V2.3.6 第 54–55 页只说明如何开启 DUMPRAW，未给出该块的完整布局。现有动态拟合记录布局和接收时刻关联 PPS 都需要独立验证，不能拿合成数据测试代替这一步。

---

## Codex 补充审查与修改记录 — 2026-12-04

本节由 Codex 修改。仅复查方案、固件与市场承诺，未复查或修改硬件设计，未烧录设备。以下主机测试结果不等同于实船验收；下文较早的台架记录仍保留其原始时间和上下文。

已修复（代码旁标注 `Codex review 2026-12-04`）：
- 惯导保持改用最后一次有效定向时间，浮点解不能反复延长 60 秒保持期；过短基线不能启动保持或进入航向融合。
- 未配置磁偏角时，禁止把 GNSS 真北角冒充磁北角；健康且完成校准的磁力计可独立输出磁航向，不伪造真航向。
- IMU 六轴和时间步长均检查有限值；初始化清除采样计数和时间戳。
- 双差噪声统计缩减样本数时同步缩放 M2，避免凭空抬高方差。
- NMEA0183 ROT 修正为度/分钟；NMEA2000 姿态 yaw 在编码前转换为有符号角度。
- 主机测试脚本保留命令测试失败退出码，不再被过滤管道吞掉。

验证：新增求解器和真实输出编码器回归测试，主机测试、Web 页面测试、15 个源文件语法检查与无 Wi-Fi 分支检查通过。将新增求解器测试用于修改前 HEAD 版本，复现 8 个失败断言；修改后通过。ESP-IDF v6.1 的当前默认配置完整编译成功，未烧录。日志位于 `host_test/build/codex-review-tests.log`、`codex-baseline-regression.log` 与 `codex-review-idf.log`。

仍待完成，不得视为修复或验证通过：
1. 双 GNSS 同步：当前按接收时刻关联最近 PPS，周期一致不等于观测历元绝对一致。必须用协议定义和带时间标记的原始记录验证延迟、跨秒及两路不同缓存深度；不能只放宽配对门限。
2. NMEA2000：目前只有基础发送和一次地址声明；缺完整地址冲突仲裁、请求响应与总线恢复，MAC 直接拼成 NAME 也不等于合规的设备标识。需完整协议栈和实际设备互通测试。
3. 产品功能：主程序未找到 LC29H 的 PQTMTAR 定向接入及 OTA 实现；两条 GNSS 路线不能当作都已支持。
4. 网络命令：UDP 对监听接口收到的命令直接执行，未见身份校验。当前只能按受信任台架网络使用，产品发布前需要明确配网与控制权限方案。
5. 运动状态估计：航向预测主要使用陀螺 Z 轴，滚转/俯仰主要来自加速度低通；仍需验证倾斜旋转、波浪加速度、磁干扰与失锁恢复，不能承诺无缝遮挡续航。

市场建议：先围绕能提供安装与日志反馈的 USV/开源航海开发者招募 5–10 个台架试用者；统一展示“目标、已实现、已实测”三类状态。暂停未经验证的“商用平替、IP68、无缝续航、OTA 已支持”措辞；以包含双天线、外壳、线束、组装、校准、售后和渠道费用的整套成本验证定价，不能用单板 BOM 对比竞品整机售价。优先固定解可信度、故障输出和协议互通验收，再扩大船主营销。

---

> **审查日期**：2026-12-04  
> **工作目录**：`firmware/`  
> **数据来源**：台架实测页面 `http://192.168.6.164/`（`fw 0.6.0-bench`，连续观测 ~30 s） + `firmware/main/` 源码静态审查  
> **目标**：供后续负责迭代的 Agent 按优先级逐项修复并完成主机测试与上机验收。

---

## 0. 实测现象摘要（问题基线）

在 `http://192.168.6.164/` 观测到以下典型现象（`up 102s–130s`，1 Hz `/status.json` 正常，无 HTTP/JS 报错）：

- **安全门正常**：`HDG nan° true / nan° mag`、`OUTPUT SUPPRESSED`、`src=none`，未对外发布错误航向。
- **GNSS 载波相位完全失效**：
  - `gnsshd`（最优候选航向）每秒在 0–360° 随机乱跳：`337.8° → 235.6° → 163.6° → 58.2° → 17.8° → 180.8° → 101.6° → 349.0° → 320.0°`。
  - `dd sigma [cyc] = 0.2058`（接近均匀随机白噪声理论值 $1/(\sqrt{12}\cdot\sqrt{2}) = 0.2041$）。
  - 在明显错误的随机解处，`rms` 仍被压到 `0.0631 cyc`、`2nd best = 0.1383 cyc`，且触发了残差剔星（`inliers: 11, rejected: 3`）。
  - `channel funnel = 37 > 26 > 21 > 15 > 14`，在 `paired → look-angle` 阶段损失 6 颗星；卫星表中 `SV 307 / 313 / 329` 显示 `SNR=0, lock=0, signal=0000, carr frac=nan`。
  - `NAV time diff = 0.000 s`、`1PPS edge offset = 0.006 ms`，但 `rawx epochs differ by 899.0 ms`。
  - 开机 130 s 时 `paired/refused = 5455 / 434`。
- **磁力计读数异常偏高**：
  - `|B| = 154.2 uT`（定位 `22.71°N, 114.39°E` 附近正常地磁约 `45.5 uT`），手机在同一位置附近测不到这么高的磁场；`mag cal = none`。

---

## 1. 问题清单与改进项（按优先级）

### P0-1：修正 L5 与 BDS-B1I 载波波长常数
- **涉及文件**：`main/hc_types.h`（L21–22）、`main/hd_proto.c`（L349–352）
- **根因**：
  - `HC_LAMBDA_L5` 当前定义为 `0.1176747f`（误将频率 `1176.45 MHz` 直接小数点移位），与真实波长 $c / 1176.45\text{ MHz} = 0.2548280\text{ m}$ 相差 **2.165 倍**。
  - BDS-B1I（`0x0020`/`0x0021`，频率 `1561.098 MHz`）波长应为 `0.1920395f`，当前统一按 L1（`0.1902937f`）处理。
- **改进要求**：
  1. 在 `hc_types.h` 中修正并补充波长常量：
     - `HC_LAMBDA_L1`：`0.1902937f`（1575.42 MHz，GPS L1 / GAL E1 / QZS L1 / SBAS L1）
     - `HC_LAMBDA_B1I`：`0.1920395f`（1561.098 MHz，BDS B1I）
     - `HC_LAMBDA_L5`：`0.2548280f`（1176.45 MHz，GPS L5 / GAL E5a / BDS B2a / QZS L5）
  2. 在 `hd_sig_wavelength(uint16_t sig)` 中区分 L5、BDS-B1I 与 L1。

---

### P0-2：禁止跨频点/跨星座共用参考星，改为分组组内双差
- **涉及文件**：`main/solver.c`（`eval_cost()` L383–412、`hc_solver_gnss()` L619–672）
- **根因**：
  - 当前把所有信号类型（GPS-L1、GPS-L5、BDS-B1I、BDS-B2a、GAL-E1/E5a 等）混在同一 `sat[]` 数组中，只选**一颗**全局参考星 `ref` 做 `dd = wrap_half(sv[i].sd - sv[ref].sd)`。
  - 两台独立晶振接收机存在接收机钟差 $\Delta t_r$（实测 `skew = 6000 ns`）以及不同频段/星座的硬件初始相位偏置（ISB/IFB）。跨频点相减（如 L5 减 L1，频差 399 MHz）**无法消除钟差**（1 ns 钟差即可产生 ~0.4 周误差），导致双差相位完全失真。
- **改进要求**：
  1. 将有效卫星按**信号分组**（推荐按 `sig` 分组，或至少按“同频率 + 同星座”分组，例如 `GPS-L1CA`、`BDS-B1I`、`GAL-E1`、`GPS-L5`、`BDS-B2a`、`GAL-E5a` 各自成组；注意 `0x0020` 与 `0x0021` 同属 BDS-B1I 可归为一组）。
  2. 仅保留**组内有效卫星数 $\ge 2$** 的分组；每组独立选出组内权重最高（或仰角/SNR 最高）的卫星作为该组的参考星 `ref_g`。
  3. `eval_cost()` 遍历所有分组，每组内计算：
     - 组内观测双差：`dd = hc_wrap_half(sv[i].sd - sv[ref_g].sd)`
     - 组内几何预测：`pred = (L / lam_g) * dot(b, e_i - e_{ref_g})`
     - 残差：`r = hc_wrap_half(dd - pred)`
  4. 总双差数 `ndd` 等于各组 `(n_g - 1)` 之和；要求总 `ndd >= 3`（或有效非参考双差 $\ge 4$）才允许解算固定解。
  5. 若组内参考星本身在残差剔星阶段表现异常（例如整组残差一致偏大），应考虑切换次强星作参考星或剔除该通道，避免参考星周跳污染整组。

---

### P0-3：修正加权 RMS 未归一化问题，并校正次优极小值搜索公平性
- **涉及文件**：`main/solver.c`（`eval_cost()` L406、`search_best()` L439–450、`hc_solver_gnss()` L646–673）
- **根因**：
  - `eval_cost()` 计算 `cost += sv[i].w * r * r`（`w ∈ [0.2, 1.0]`），但计算 RMS 时用了 `sqrtf(cost / ndd)`，未除以权重和 $\sum w_i$。当卫星 SNR 偏低时，RMS 被人为缩小，导致错误极小值也能满足 `rms0 < FIX_RMS_CYCLES (0.10)` 并触发残差剔星，进一步在噪声上过拟合出假低残差。
  - `search_best()` 搜次优解 `second_cost` 时仅在固定 `best_p` 上以 15° 步长粗搜，而最优解 `best_cost` 经过了 2D pitch + 3° 粗搜 + 0.2° 精搜，会系统性高估 `rms2 / rms` 比值。
- **改进要求**：
  1. `eval_cost()` 返回（或同时计算）归一化加权均方误差：`w_sum = sum(sv[i].w)`，`rms = sqrtf(cost / w_sum)`（对 `rms0`、`rms`、`rms2` 统一使用同一公式）。
  2. 次优解搜索应在与最优解相同的粗搜网格（含 pitch 维度，排除 `|h - best_h| < 20°` 邻域）中找次优极小值（直接复用第一遍粗搜网格的 2D 结果即可，几乎零额外算力，且比固定 pitch 15° 步长更公平准确）。

---

### P0-4：修正 `dd_sigma_cycles` 噪声统计算法
- **涉及文件**：`main/solver.c`（L549–589）
- **根因**：
  - 当前 Welford 统计计算的是**单差**历元差 `sat[i].sd - s_prev_sd[slot]`，未减去参考星。两台独立 TCXO 接收机存在数百 Hz 相对频偏，单差小数周每秒随机翻转，算出的结果恒定贴近白噪声理论值 `0.2041 cyc`，无法反映真实载波双差噪声。
  - 历史槽位匹配只比较 `s_prev_key[k] == sat[i].key` 而不比较 `sig`，双频卫星会互相覆盖。
- **改进要求**：
  1. 历史缓存键改为 `(key, sig)` 联合匹配（避免同星不同频互覆盖）。
  2. 在**每个信号分组内**，对连续两个历元都存在且参考星相同的卫星计算**双差历元差**：
     `delta_dd = hc_wrap_half((sd_i(t) - sd_ref(t)) - (sd_i(t-1) - sd_ref(t-1)))`
     （注：静止短基线下 1 s 内几何相位变化极小，约 $< 0.001$ cyc，可直接用于衡量双差噪声 `dd_sigma = stdev(delta_dd) / sqrt(2)`）。

---

### P0-5：核查并验证 `rawx` 历元偏移（`899.0 ms`）对同步性的影响
- **涉及文件**：`main/hc_timebase.c`、`main/gnss_rx.c`、`main/solver.c`
- **根因与风险**：
  - 实测中 `1PPS edge offset = 0.006 ms`、`NAV time diff = 0.000 s`，但 `rawx t_epoch` 两台模块相差 `899.0 ms`（说明两台接收机基带采样点未必在同一 GPS 整秒瞬时锁存，可能存在 0.1 s 级别的采样时刻差）。
  - 卫星多普勒可达 ±4000 Hz；若两台模块 `carr_frac` 锁存时刻真的相差哪怕 1 ms，不同卫星的多普勒差也会在双差中引入数周偏差，表现为修复 P0-1~P0-4 后 `dd_sigma` 仍然接近 `0.20 cyc` 或双差残差无法收敛。
- **改进/排查要求**：
  1. **先完成 P0-1 ~ P0-4 并上机实测**：观察修复后的真实双差 `dd_sigma` 和 `rms`。
  2. **判定分支**：
     - 若修复后静止台架 `dd_sigma` 显著下降（例如 `< 0.05 cyc`）且 `gnsshd` 稳定收敛到真实基线角（~211–213°），说明两台模块确实在 1PPS 同步时刻锁存，`t_epoch` 只是各自上电后的内部计数偏移，无需额外时间外推。
     - 若修复后 `dd_sigma` 仍接近 `0.20 cyc` 且 `gnsshd` 仍乱跳，则证实两台模块的 `0x02 0x57` 载波相位锁存时刻不同步：需检查 `0x02 0x57` 头部中 `t_epoch` 与 `t_rx` 的小数部分差值，或利用 `nco_carr` / `0x01 0x30` 的 `doppler` 评估采样时间差并做相位时间外推/重对齐（若硬件层无共钟且锁存时刻不可对齐，需在日志与文档中明确量化并上报硬件需求）。

---

### P1-1：MMC5983MA 驱动增加软件 `SET - RESET` 差分零偏消除，并修复极性残留与温度刷新
- **涉及文件**：`main/imu_mag.c`（L290–337、L546–576）
- **根因**：
  - MMC5983MA 是 AMR 电桥磁力计，芯片固有 **Bridge Offset（零场偏置）** 可达 ±50~100+ µT。当前驱动仅开启 `AUTO_SR_EN` + `EN_PRD_SET` 并减去理论中点 `131072`，**未执行 `(M_set - M_reset) / 2` 差分消除电桥零偏**，这是未校准状态下 `|B| = 154.2 uT`（远超手机实测地磁 ~45 µT）的主要软件原因（此外近场镀镍排针/屏蔽罩也会叠加局部硬铁）。
  - `hc_mag_set_reset()`（L328–334）先发 `SET` 再发 `RESET`，导致函数返回后芯片停留在 **`RESET` 极化态**（直到 1 s 后周期 `SET` 触发前，磁场读数符号反转）。
  - `mag_configure()` 仅在初始化写了一次 `TM_T`，之后未再触发温度采样，`T_OUT` 不会随时间刷新。
- **改进要求**：
  1. 新增片上电桥零偏标定流程（开机 `mag_configure()` 之后以及每 5 分钟 `hc_mag_set_reset()` 时执行）：
     - 暂停连续模式（或切单次触发）：写 `SET` → 延时 → 触发 `TM_M` 读 `M_set[3]`；
     - 写 `RESET` → 延时 → 触发 `TM_M` 读 `M_reset[3]`；
     - 再次写 **`SET`**（确保最终停留在 `SET` 极化态！）→ 恢复连续测量模式 `CMM_EN | CM_100HZ | EN_PRD | PRD_100`；
     - 计算并缓存电桥零偏：`s_bridge_off[i] = 0.5f * (M_set[i] + M_reset[i])`（以 18-bit count 或 µT 为单位），并打日志打印 `bridge offset (uT): X=... Y=... Z=...`。
  2. `hc_mag_read()` 输出磁场时扣除 `s_bridge_off`（即 `mag[i] = (raw[i] - s_bridge_off[i]) * MMC_LSB_UT`），使芯片自身零偏在 3D 校准前就被消除。
  3. 确保 `hc_mag_set_reset()` 结束时芯片处于 `SET` 态，避免极性反转。
  4. 可选：在每 5 分钟周期维护（暂停 CMM 期间）顺便触发一次 `TM_T` 更新 `mag_temp_c`。

---

### P1-2：补全 `hd_sv_key()` 的多星座卫星编号映射，减少漏斗丢星
- **涉及文件**：`main/hd_proto.c`（L354–358）、`main/hd_proto.h`（L50–54）
- **根因**：
  - `hd_sv_key()` 目前仅对 BDS（`0x0020` 族）加 `200`，未映射 Galileo（网页星表中 `SV 307 / 313 / 329` 无匹配 rawx 通道）或 QZSS / GLONASS 等星座的 `0x01 0x30` svid 偏移，导致 `channel funnel` 在 `paired → look-angle` 阶段损失 6 颗星（`21 → 15`）。
- **改进要求**：
  1. 在台架上开启 `HC_LOG_SV_TABLE`（或用现有 `SV` 命令/日志）比对同一时刻 `0x02 0x57` 的 `(sv, sig)` 与 `0x01 0x30` 的 `svid` 编号规则（重点确认 Galileo 是否为 `300 + PRN`，QZSS 是否为 `192 + PRN` 或原值）。
  2. 更新 `hd_sv_key(uint16_t sv, uint16_t sig)` 并在 `host_test/hd_proto_test.c` 增加对应星座映射的单元测试。

---

### P2-1：修复 `paired/refused` 计数虚高
- **涉及文件**：`main/app_main.c`（L134–155）或 `main/gnss_rx.c`（L840–909）
- **根因**：`task_solver` 每 20 ms（50 Hz）调用一次 `hc_gnss_pair()`，在返回 `true` 之后才用 `if (e1.t_epoch == solved_t) continue;` 去重，导致同一个 1 Hz 历元每秒让 `s_pair.n_ok` 累加 ~50 次（130 s 累计 5455 次）。
- **改进要求**：在 `hc_gnss_pair()` 中（或调用前）仅在 `e1`/`e2` 至少有一方到达新块（`stamp_us` 或 `t_epoch` 变化）时才执行配对判定与计数累加，使 `paired/refused` 真实反映 1 Hz 历元次数。

---

### P2-2：修正 Web UI 卫星表方位角说明文案
- **涉及文件**：`main/hc_web.c`（L72）
- **根因**：当前页面写着 `Az is measured in the ANTENNA body frame (antenna 1's own axes), NOT in true north`，这与事实不符：`NAV-SVINFO`（`0x01 0x30`）中的卫星方位角由星历和接收机位置计算，基准是**真北（ENU 坐标系）**，与天线自身朝向无关。
- **改进要求**：修正为准确描述（例如 `El = elevation 0-90 deg, Az = azimuth 0-360 deg clockwise from true North (ENU)`），同步检查 `host_test/web_dom_check.js` 断言是否受影响。

---

## 2. 验证与测试方案

### 阶段 A：主机单元测试（必跑，无需硬件）

在 `host_test/` 补充以下回归测试用例后再运行全套主机测试：

1. **`host_test/hd_proto_test.c`**：
   - 断言 `hd_sig_wavelength(0x0002)` ≈ `0.19029 m`、`hd_sig_wavelength(0x0020)` ≈ `0.19204 m`、`hd_sig_wavelength(0x0402)` / `hd_sig_wavelength(0x0420)` ≈ `0.25483 m`。
   - 断言 `hd_sv_key()` 对 GPS / BDS / GAL / QZSS 的映射与 `0x01 0x30` 一致。
2. **`host_test/solver_test.c`**：
   - **双频 + 接收机钟差注入测试（最关键）**：构造同时包含 GPS-L1、BDS-B1I、BDS-B2a(L5) 的合成历元，并在两台接收机间加入 **随机接收机钟差（如 500 ns）和频段间硬件偏置（ISB，如 0.35 cyc）**；断言分组双差求解器仍能精确收敛到真航向（误差 < 1°）、`rms < 0.02 cyc`、`fix == true`。
   - **加权 RMS 归一化测试**：全部卫星给低 SNR（`w = 0.2`）并注入纯均匀随机单差相位，断言 `rms` 不会虚假跌破 `FIX_RMS_CYCLES`，且不会误触发 `fix == true`。
   - **真实双差 `dd_sigma` 测试**：连续多历元注入“大公共接收机频偏（每秒漂移 0.37 cyc）+ 小双差噪声（0.01 cyc）”，断言 `dd_sigma_cycles < 0.02 cyc`（旧代码会算出 ~0.20 cyc）。
   - **双频同星槽位不覆盖测试**：同一 `key` 同时有 L1 和 L5 时，断言 `dd_sigma` 统计互不干扰。
3. **运行全套主机测试**：
   ```bash
   cd firmware && sh host_test/run_host_tests.sh
   ```
   **通过标准**：全部测试二进制 PASS（含 `hd_proto_test`、`solver_test`、`hc_tlm_test`、`hc_cmd_test`、`hc_timebase_test`、`web_page_check.py` + `web_dom_check.js`、`src_hygiene.py`），且 15 个源文件在 `WIFI=y` 与 `WIFI=n` 下语法扫描均 clean。

---

### 阶段 B：编译与烧录

按 `AGENT_STATUS.md` 规范在 PowerShell 下使用 `host_test/idf.ps1` 构建并烧录台架联网版（如改过 Kconfig 会自动 `reconfigure`）：

```powershell
powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action flash -Port COM6 -Overlay local
```

烧录后先抓 30 s 串口开机日志确认无 panic / brown-out / I2C 错误：

```bash
"$IDF_TOOLS_PATH/python/v6.1/venv/Scripts/python.exe" host_test/board_monitor.py COM6 30 reset
```

检查开机日志中必须出现：
- `MMC5983MA` 上电 `SET-RESET` 标定日志（打印各轴 `bridge offset (uT)` 及扣偏置后的首帧 `|B|`）。
- `PPS: a1 LOCK ... | a2 LOCK ...`、`TB: key=1PPS`、`PAIR: ... -> ok`。

---

### 阶段 C：上机实测与量化验收

#### 1. 自动化网络与接口回归
```bash
python host_test/net_check.py 192.168.6.164 10
```
**通过标准**：`ALL CHECKS PASSED`（命令服务、UDP 遥测 XOR 与布局、`/status.json` 与 UDP 一致性）。

#### 2. GNSS 载波相位算法验收（在 `http://192.168.6.164/` 或串口日志观测 ≥ 60 s）
- **漏斗改善**：`channel funnel` 中 `paired → look-angle` 不再丢失 Galileo 等有效星；卫星表中原本的 `SV 307/313/329` 能匹配到有效 `SNR / lock / carr frac`。
- **双差噪声真实化**：观察 `dd sigma [cyc]`：
  - 预期明显低于旧值 `0.2058`；若仍维持在 `~0.20 cyc`，立即按 **P0-5** 检查两台接收机 `rawx` 采样时刻是否不同步（重点看 `t_epoch` 小数秒与 `t_rx`）。
- **候选航向稳定性**：静止放置时，`GNSS carrier phase` 不再每秒在 0–360° 乱跳，应稳定聚集在真实基线方向附近（当前阳台固定几何约 `211–213°`），`rms` 与 `2nd best` 分离明显。
- **固定解与发布**：若阳台多径/独立钟条件下能够通过 3× 门限与 AR 确认门，验证 `fix = yes`、`published = yes`、`src = GNSS`、`HDG` 稳定输出且无百余度跳变；若因独立钟采样差仍为 float，需明确记录定量数据（`dd_sigma`、`rms`、各分组残差）作为后续是否引入时间外推或切换共钟 PCBA 的依据。
- **配对计数**：观察 10 秒内 `paired` 增量约等于 `+10`（1 Hz），不再每秒跳 +50。

#### 3. 磁力计 `SET-RESET` 零偏消除验收
- **开机静置检查**：记录扣除 `bridge offset` 前后的 `|B|` 变化，以及开机日志打印的 `bridge offset (uT)`。
- **180° 水平旋转测试**：通过网页 `Command` 框发送 `IMU` 记录三轴 `(X, Y, Z)` 与 `|B|`，将 9 轴模块水平原地旋转 180° 后再发一次 `IMU`：
  - 验证水平分量 `(X, Y)` 的变化幅度与本地地磁水平分量一致（广东深圳/惠州约 `38–40 µT`，峰峰值约 `76–80 µT`），无比例尺错误。
  - 若扣除片上 `bridge offset` 后 `|B|` 已接近 `45–60 µT`，即可进一步执行 3D 磁校准（`CAL START` → 旋转 → `CAL STOP`）；若仍显著偏高（如 `> 80 µT`），则说明剩余分量来自板载近场硬铁（排针/屏蔽罩），需要物理挪远模块或通过 3D 硬铁校准扣除。
- **5 分钟周期维护验证**：运行超过 5 分钟触发一次 `hc_mag_set_reset()`，确认前后 `compass heading` 不会出现 180° 瞬时反相跳变。

---

### 阶段 D：文档同步
所有修改并验证通过后，按约定更新 `firmware/AGENT_STATUS.md` 的 §1（实测证据）、§2（新踩坑记录）与 §5（待办状态）。
