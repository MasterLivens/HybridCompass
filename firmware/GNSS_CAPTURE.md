# 双 GNSS 原始数据采集

Codex，2026-12-05。用于 TAU1201 双接收机、ESP32-S3 和 Windows COM6。每次录制创建独立目录，可在断开设备后回放。

## 现场操作

首次使用或板上命令提示不认识 RAWLOG 时，连接开发板，从项目根目录执行 ` .\firmware\host_test\idf.ps1 -Action flash -Port COM6 `，等待写入校验完成。

1. 使用含 RAWLOG 的固件，关闭其他占用 COM6 的串口终端。接收机和 PPS 按原接线工作。
2. 在项目根目录执行下面的 PowerShell 命令。先录 30 秒确认两路字节数增长，再正式记录 20 分钟。Ctrl+C 可提前结束并排空缓存。

~~~powershell
.\firmware\Record-GNSS.ps1 -Port COM6 -Seconds 30 -Label preflight
.\firmware\Record-GNSS.ps1 -Port COM6 -Seconds 1200 -Label rooftop_static
~~~

3. 在输出目录补一份现场备注，写明天线中心距、两端相对高度、天线面朝向、哪一端连接 ANT1、哪一端连接 ANT2、测试地点类型、静止或转动。未知方位填“未知”。旋转实验记录开始与结束的当地时间、方向和角度。静止、旋转和同天线功分器实验分别建档。
4. 看 summary.txt。若报告 INCOMPLETE，保留本次目录及原因，重新采集。另看两路有效 02/57 与 01/30 帧数、校验错误及接收机日志中的丢包情况。零基线实验关注双差，不解算航向。

## 文件与复核

| 文件 | 用途 |
|---|---|
| ant1.bin、ant2.bin | UART 读取后、协议解析前的字节流，保留未知帧和校验失败的帧 |
| chunks.jsonl | 每次读取的端口、序号、文件偏移、长度、设备接收微秒、最近 PPS 微秒与边沿计数、锁定状态、缺口 |
| frames.jsonl | 独立校验通过的帧类型、原始文件偏移及负载长度，跨块帧关联到读完该帧的块 |
| console.bin | COM6 原始会话，包括固件的 SOLVE、NAV、FIX/FLOAT/HOLD 等诊断和采集传输记录 |
| session.json、summary.json | 开始时间、采集参数和完整性统计。数据可能包含实测位置，默认保存在本地 |

从项目根目录回放，替换实际目录名。回放写入该目录下的新子目录，可比较两个天线文件的 SHA256。

~~~powershell
& 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe' .\firmware\host_test\record_gnss.py --replay .\firmware\captures\实际目录名
~~~

采集器核对从 MCU 读取 UART 后至电脑落盘的块序号和校验值。接收机在 UART 读取之前发生的数据缺失，要另查帧历元间隔、接收机和驱动错误。PPS 快照和 UART 读取时刻仅用于研究输出延迟。要确认载波采样同时性，还需核对厂家时间字段。采集中断处须分段分析，禁止跨缺口拼接观测。
