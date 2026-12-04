# 核心网模型

OMNeT++ 6.4.0 CmdEnv 和 INET 4.7.0 Release 同时运行端系统、IPv4 路由、UDP、PPP、有向链路、队列和背景流。点云从 sender 经 R1、R2 到 receiver。双目沿反方向传输。bgLeft 和 bgRight 通过各自的接入链路接入 R1、R2，与媒体竞争同一有向核心出口。可独立配置两方向的三跳速率和传播时延。

## 在项目根目录运行

```powershell
python tools/build-network.py
python models/network/run.py --ini configs/network/calibration.ini --config T01 --out build/t01-local
& D:/AppData/miniconda3/envs/py311/python.exe -m pytest tests/network -q --basetemp=build/network-test
```

校准 INI 还提供 A、B、C、Washed、Ordinary 五个调度配置。业务共用同一网络。各端点直接挂在 INET StandardHost 上，R1/R2 处理实际的 IPv4 数据报。Python 适配器使用 `network_ini(scenario)` 配置网络，用 `launch_spec(ini, out, config)` 获取原生进程参数和环境，把进程工作目录设成 out。每场运行使用独立目录。默认从本机 `D:/software/omnetpp` 加载依赖，可通过 `SIM_OMNET_ROOT`、`SIM_INET_ROOT` 指定同一 ABI 的工具链与 INET Release 安装。

实现复用 [旧三跳探针](D:/software/omnetpp/workspace/three_hop_probe/ThreeHopProbe.ned) 和 [既有双向链路](D:/software/omnetpp/workspace/volumetric_dual_channel/simulations/StudyNetwork.ned) 的节点连接、IPv4 配置与原生串行化方式。项目直接链接官方 INET。Windows 版 INET 未导出两个 ModuleMixin 显示辅助函数，构建时从安装目录只读编译其 ModuleMixin.cc。动态库缓存依源文件内容、工具链路径及 INET 库版本区分，位于 build/native-network。

## 拥塞与外生损伤

A 在源端清零 DSCP，B 按内容打标，两者都使用单 FIFO。C 仅读取瓶颈出口所见的 IPv4 DSCP 并按包加权轮询，默认高类与普通类为 3 比 1。任一队列可借用空闲服务。两类共用一个以 PPP 线上字节计量的尾丢缓冲。占用只含尚未开始服务的分组。开启洗标后，转发前清除实际 IPv4 头中的 DSCP 并重算校验和。另一方向继续使用 FIFO。观察用的内容名称前缀只用于分流统计。

背景 constant 的 offered_mbps 按 PPP 线上 Mbps 计量，packet_bytes 为 1–1472 B UDP 负载。模型将发包间隔取整到纳秒。背景 trace 使用 UTF-8 CSV，两列表头为 `time_ns,packet_bytes`，按绝对仿真纳秒升序列出逐包释放，可含同刻突发。外生损伤 CSV 表头为 `direction,packet_id,action`，可用 `downlink,high_media-17,drop` 指定一个传输尝试。数据报仍占用核心出口串行化时间，接收 PPP 根据错误位丢弃该帧。轨迹须提供原始文件 SHA-256。该模块实现固定有向带宽和包级确定性损伤。

## 原始观测与验收

| 文件 | 观察点与单位 |
| --- | --- |
| native.sca、native.vec、native.vci | OMNeT++ 的统计值、带时标向量和索引。T01 用应用发送/接收计数、应用字节和接收时延交叉核验 |
| core-queue.csv | 两个核心出口的 enqueue、dequeue、drop。按 PPP 线上字节计量。time_ns 为仿真时刻，wait_ns 为已出队包自入队起的等待。traffic 取自源包名，queue_class 取自实际服务决策 |
| ppp-frames.csv | 每个 PPP 接口实测的 tx、rx、rx_error。tx 取封装完成后向物理信道发送的开始时刻，rx 取接收完完整无误帧的时刻。以 node、interface、packet_id 和 event 对齐各跳。wire_bytes 为封装后的实长 |

T01 按 100/10/100 Mbps、2/6/2 ms 发 18 个 1000 B UDP 负载，要求每个原生时延样本与手算 10.9936 ms 偏差不超过 1 ns。T04 在持续竞争期间逐个检查完整轮次，另验普通独占、原生队列长度、洗标和字节守恒。

运行 `tests/network/test_qos_e2e.py` 通过统一工作台 runner 分别对两种业务执行 A、B、C 和入口洗标，原始归档位于 runs，四帧配对报告位于 build/network-pairs 下。可分别启动 [点云竞争场景](../../configs/network/vobree-competition.json) 与 [双目竞争场景](../../configs/network/webrtc-competition.json)。这些短场景用于回归和演示，固定输入下可能观测到业务指标提高、持平或下降。
