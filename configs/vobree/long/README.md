# VoBREE 连续曲线的长片段输入

本地构建命令在 Windows 项目根目录执行。

```powershell
python -B configs/vobree/long/build_loop.py --register-preview
python -B runner/run.py start --scenario build/long-vobree/scenario-mid280.json
```

生成器默认循环 30 次。每轮复用 12 个已编码 Longdress 帧和该轮 802.163 ms 的采集、释放及截止时序，得到 360 帧、24.064890 s 的输入。每个源帧的工作点为 572,000 个点，编码单元的大小、优先级、原始散列及独立编码数据从现有本地包引用。普通长时配置直接使用连续帧的预览样本，每个独立组每 64 点取一个。播放编号逐帧递增，`build/long-vobree/content-map.json` 保存编号与原 Longdress 内容帧 1051–1062 的映射。

历史对照场景由命令行显式载入。产物位于 `build/long-vobree`，用 `--cycles` 可在 1–125 次之间调整时长。指定 `--register-preview` 后，生成器把预览引用写入本机 `build/preview-catalog.json`，新的运行归档会自行冻结预览。已有归档打开时使用各自保存的预览。

长时回放启用接收侧时延基线重估。进入排队退让后，若连续四次有效报告均呈现较稳定的时延下界、较小的区间波动和较低的丢包率，则重估传播时延基线，再由已有的发送反馈和配速机制逐步恢复发送上限。接收默认选择「低完整度续等」。帧恢复比例低于 80%，且过去 15 ms 内仍收到新的源包或修复符号，或预计下一次检查前会完成一个纠错组时，接收端最多续等 5 ms 再检查，直至原硬截止。使用 `--paper-policy` 可生成采用原论文端侧参数及原等待策略的对照场景。

历史对照包含 120、135、150 ms 三档共享交付预算和 120–150 ms 自适应。共享预算从帧编码释放起算，发送端按该截止进行准入，接收端使用同一截止。固定档的部分帧最多等到预算上限。自适应档的部分帧在 120 ms 后结合恢复进展决定是否继续等待，最晚在 150 ms 关闭。完整帧可以提前交付。自适应档同时要求连续降速有新的拥塞证据。帧传输时延按首个源包实际上链到交付统计，数值可低于场景的释放后预算。

```powershell
foreach ($budget in 120,135,150) {
    python -B configs/vobree/long/build_loop.py --delivery-budget-ms $budget --register-preview
}
python -B configs/vobree/long/build_loop.py --delivery-budget-ms 150 --adaptive-budget --register-preview
```

网络沿用实验工况，可通过运行器的 `--environment` 更换。观察动态容量变化时可选择 `--environment step400 --path-offset-ms 45000`，原轨迹约在 49.9 秒处下降，此时约对应本次回放第 4.9 秒。该输入始终以固定的 12 帧内容循环，用于核验帧时延、完整度变化和自适应等待过程。论文的完整多种子长跑采用独立的原始实验配置。

## 80 秒循环演示

```powershell
python -B configs/vobree/long/build_loop.py --demo --register-preview
python -B runner/run.py start --scenario build/long-vobree-demo/scenario-step400.json --live
```

这个历史对照场景有 1,200 帧，持续 80.2163 s，使用 120–150 ms 自适应和从 45 s 开始的 step400 轨迹。维持 12 帧原始 Octree 码流的逐组字节长度，循环拼接生成演示时间序列。高密度预览直接解码原始 12 帧，每组每 16 点取一个，约 3.6 万显示点/帧。原始预览只存一份，按帧序号映射复用。显示点数和网络实际交付的源字节分别记录。

## 完整 Longdress 序列

在本项目根目录准备 `longdress.zip`，使用当前项目的 py311 环境执行以下命令。

```powershell
python -B configs/vobree/long/encode_dataset.py --jobs 5
python -B configs/vobree/long/assemble_dataset.py
```

工作台使用「Longdress · 80 s」，即 300 个原始帧的四轮回放。编码器按数字顺序读取 1051–1350 的 300 个不同帧。每帧沿用论文高负载工作点采样 572,000 个点并生成 Octree 码流，分组、优先级和预览随帧计算。预览每个解码组每 16 点取一个，写成独立的校验文件，播放时按需读取。四轮模式复用同一份已编码素材并为每次发送生成独立帧号。

使用预编码 I/O 和原有短序列的中位释放耗时作为仿真值，按论文 15 fps 调度，1,200 帧共 80 s。接收端默认使用逐帧自适应探测，原业务硬截止为编码释放后 150 ms。仿真编号与原始帧的对应见 `build/longdress-dataset/sequence-300x4/content-map.json`。源 ZIP、生成码流与预览保留在本地项目。

本地核验确认 300 个原始帧的码流散列各异，前 20 帧与论文保存的码流逐字节相等。源负载平均约 1.775 MB/帧。80 s 的原生运行生成和关闭了全部 1,200 帧，有 1,199 帧交付了可用内容。可分别查看编码核验（本地 `build/longdress-dataset/encoding-audit.json`）和原生长跑核验（本地 `build/longdress-dataset/full-1200-transport-audit.json`）。
