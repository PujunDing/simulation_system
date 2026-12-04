# VoBREE 连续曲线的长片段输入

本地构建命令在 Windows 项目根目录执行。

```powershell
python -B configs/vobree/long/build_loop.py --register-preview
python -B runner/run.py start --scenario build/long-vobree/scenario-mid280.json
```

生成器默认循环 30 次。每轮复用 12 个已编码 Longdress 帧和该轮 802.163 ms 的采集、释放及截止时序，得到 360 帧、24.064890 s 的输入。实际编码组的大小、优先级、原始散列及独立编码数据从现有本地包引用。工作台采用同一批点云的降采样预览，每组选择首个已有样本，之后每八个已有样本再取一个。播放编号逐帧递增，`build/long-vobree/content-map.json` 保存编号与原 Longdress 内容帧 1051–1062 的映射。

生成后的「Longdress · 长时回放」可在工作台的媒体菜单选择。产物位于 `build/long-vobree`，用 `--cycles` 可在 1–75 次之间调整时长。指定 `--register-preview` 后，生成器把预览引用写入本机 `build/preview-catalog.json`，新的运行归档会自行冻结预览。已归档的回放可直接打开。

网络沿用实验工况，可通过运行器的 `--environment` 更换。观察动态容量变化时可选择 `--environment step400 --path-offset-ms 45000`，原轨迹约在 49.9 秒处下降，此时约对应本次回放第 4.9 秒。该输入始终以固定的 12 帧内容循环，用于核验帧时延、完整度变化和自适应等待过程。论文的完整多种子长跑采用独立的原始实验配置。
