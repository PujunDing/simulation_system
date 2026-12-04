# WebRTC 双目下行模型

端侧以一个拼接 AU 为编码、网络交付与解码单位。C++ 的 `StereoSender` 实现公共 `IWebRtcSender`。OMNeT++ 的两个 `StereoRtcApp` 经 INET UDP、IPv4 和三跳 PPP 实际交换媒体分片、NACK、RTX、带宽反馈及反向位姿负载；路由器读取 IPv4 外层 DSCP。可选 H.264 或 H.265，帧长、随机访问标记及参考关系来自单轨输入清单。

在项目根运行：

```powershell
python models/apps/webrtc/run_webrtc.py --scenario configs/webrtc/scenario-gcc.json --out build/webrtc-run --run-id check-rtc
D:/AppData/miniconda3/envs/py311/python.exe -m unittest discover -s tests/webrtc -p "test_*.py" -v
```

## 输入与行为

[H.264 及时补发](../../../configs/webrtc/scenario.json)和[HEVC 迟到补发](../../../configs/webrtc/scenario-late.json)配套四个 3840×2160 横排双目 AU、约 30 fps、3 ms 编码和 1 ms 解码。它们是验证丢片因果链的估算帧长轨迹。眼区、时基和参考关系均在源清单中，样例没有原型像素、设备耗时测量或浏览器协商记录。每个场景按序使用清单一次。端侧也能读取按源帧耗时，并以 use_recorded_release 直接回放记录的释放时刻。传输负载模拟按清单长度分片，编码和解码是独立的单服务台。媒体实体即使附有原始文件，线路负载仍采用等长的占位字节。

原型复用自 `VoBREE/正式实验_1.75MB帧负载与WebRTC对照/校准对比_20261118/rtc/src/` 的 `RtcWire.h`（原件 SHA-256 `d7bdd87d2ace5c90a7dfc2bf0b6724254368dc013a257143e7627093317ac4bd`）。保留原报文序列化、验证、CRC、90 kHz 时间戳与实验媒体和反馈头。迁入的 `RtcMediaApp.cc` 行为包括正向序列间隙证据、乱序宽限、定时检查、重复请求间隔、最多 128 个序号的 NACK、已发原包历史及 RTX 优先占用的共享配速器。

- [会话参数](../../../configs/webrtc/endpoint.ini)给定 1150 B 分片、80 Mbps 固定配速、5 ms 宽限、10 ms 检查周期、20 ms 重试间隔、至多两次 NACK，以及补发前 2 ms 正向延迟估值。估值可与真实链路时延不同。6-DoF 位姿每 11.111111 ms 上行，传时间戳与六个占位浮点坐标。位姿尚未驱动场景渲染。
- 每次真实发送的标识唯一；RTX 保留原包索引，并重新走同一队列。发现乱序缺口需要收到至少一个携带该 AU 分片范围的包，以及更高原始序号。整个 AU 都丢失时没有分片索引可供 NACK。未收到更高序号时也不会请求最后的尾包。
- 已知所有分片到齐时记 frame_delivered。已知参考全部成功解码后才可占用 FIFO 解码台。`reference_ids=null` 的 AU 只计网络交付，截止时记 dependency_missing。解码按时完成时记 decode_ready。显示时隙取仍在截止内且 PTS 最新的就绪 AU。呈现过的双眼一起保持到有更新 AU，首次更新前为 initial_wait。截止同刻的到达、解码和显示先于关闭检查。
- 发送控制可选原型的接收端 Gymir5G/HRCC GCC 或固定配速。当前封装沿用原型的 CRC 实验 RTP 形状报文、NACK 与媒体归属。它与浏览器 libwebrtc、DTLS/SRTP、互通性 RTCP/TWCC 线格式、PLI、真实像素解码及扫描显示设备时延的差异限定了结果适用范围。H.264/HEVC 的参考关系、随机访问条件以清单为准。
- 共享网络按项目规则计算 IPv4/UDP 28 B 与 PPP 7 B；RTC 实验固定头 60 B。原始双向事件分别位于 webrtc-tx.tsv、webrtc-rx.tsv，各列为 sim_time_ns、OMNeT++ eventNumber、事件名、投放帧、素材帧、方向、线上包名和 JSON 明细。gap_observed 与 nack_requested 保留在原始时间线上，v1 events.ndjson 提供规范化包、帧与显示记录，另有 native.sca、native.vec、native.vci 及 core-queue.csv。


## 接收端 GCC 和反向反馈

日常双目选项 [GCC 下行](../../../configs/webrtc/scenario-gcc.json) 使用项目内的原型估计器，保留其丢包与延迟双分支估计、速率上限、下限以及原工程对包序号跨度的修正。原实验来源、上游版本、差异文件、校验值和 GPLv3 许可证均随代码归档。构建使用一级目录的 `GCCEstimator.h`，内容与原校准工程同文件逐字节一致，SHA-256 为 `a7802b50eca4ad89581bd7fbcd0207a5de7985359ca33682c177791d71277f85`。`GccAdapter.h` 仅调整所包含文件的路径。[来源与上游记录](third_party/gymir_gcc/SOURCE.md) · [随附许可证](third_party/gymir_gcc/LICENSE.GPL-3.0.md)

媒体发送端为实际放出的首次发送分包分配连续传输序号。接收端将首次到达的原包交给 GCC，包括发送时钟、到达时钟与原型使用的负载字节边界。RTX、NACK 与位姿包各自走 INET。每 50 ms 的独立 UDP 带宽报告带回估计值，收到媒体样本时同时回显原包发送和到达时钟。报告到达媒体发送端后才更新共享配速器，也更新 RTX 时限判断使用的单程估计。已开始的发包间隔按原型完成，后续新发和 RTX 共用一个下一可发时刻。

GCC 短场景保留可回放的四个示意 H.264 AU，使用 20 Mbps 初始配速、1–100 Mbps 控制范围、16 Mbps 下行核心和 9 Mbps 同向背景。50 ms 报告周期沿用原校准配置，速率范围与网络负载为短场景参数。此配置关闭原型的可选探测速率列车，播放截止遵循每个双目 AU 的清单。固定配速 H.264/H.265 场景用于独立检查补发与截止。

`rtc-gcc-receiver.csv` 按报告列出时间、包 ID、估计速率和已见原包数。 `rtc-gcc-sender.csv` 同时保留反馈实际应用时间、每次源/RTX 的配速值与安排的间隔。两端的 `gccEstimatedBps` 和 `gccAppliedBps` 为原生向量。真实三跳回归还单独丢弃首条反馈、验证发送端在收到下一条报告之前保持初始配速。
