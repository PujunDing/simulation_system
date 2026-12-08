# 连续帧 · 自适应等待

在 Qt 选择本场景后，可将自适应等待代价 λ 调至 0.0005、0.00075、0.001、0.0015 或 0.002 每毫秒，默认 0.001。这里的完整度用 0–1 的比例表示。接收端估计再等 (h) 毫秒可增加的完整度，将其与 λ×(h) 比较，通过判据后延长一个 5 ms 步长并再检查。原第 4.1 节的等待敏感性实验采用了相同的五档设置。原实验说明（原实验资料）

本项目用同一批 12 帧各运行了一次五档代价，五次原生 PPP 收发记录的 SHA-256 完全相同。两档较低代价均触发 13 次续等，其余三档触发 12 次。最低档较默认档多等了一个 5 ms 步长，12 帧的平均等待由 121.690 ms 增至 122.106 ms，最终可用源字节均为 20,186,683 B。相对于每帧首次同意续等的时刻，各档合计均又恢复了 1,137,008 B。这段轨迹可以分别观察续等带来的恢复量和进一步放宽判据的额外成本。五次运行与指标（本地 `build/paper-wait-cost-comparison.json`）

本场景从论文第 4.3 节高负载 mid280 试验种子 62101 的采集表第 0 行开始，顺序使用前 12 帧 Longdress 1051–1062。第 13 帧生成时刻 802.163 ms 是统计窗终点，随后保留 200 ms 收尾。启动阶段也纳入观察，以便看到历史由零累积到足以估计等待收益。论文稳态实验另有 15 s 预热和多个种子。[场景](scenario-mid280.json) · [原始媒体与采集表出处及散列](../origin.json) · [mid280 环境与三跳移植边界](../environments/README.md)

**输入。** 12 帧均采用原采集时钟、预编码释放时钟、硬截止、各组 1,200 B 符号划分、重要度和原始编码数据。共 21,181,592 B、2,356 个八叉树组。完整 150 s 的 mid280 容量、正反向传播、丢包及乱序轨迹随场景冻结，本次媒体只占用启动段。关键区域计数来自原主视角可见点与头部掩码。预览在原 DLL 逐组解码后，每组从首点开始每隔 64 点取一个实际 XYZ/RGB，12 帧共有 108,437 条预览点。前四帧的媒体字段、参考区计数和逐点样本与四帧开发场景逐项相等。媒体清单（本地 `configs/vobree/continuous/media.json`） · 区域计数（本地 `configs/vobree/continuous/regions.json`） · 预览点（本地 `configs/vobree/continuous/preview-points.json`） · 原素材许可证（本地 `media/longdress-pack/License.pdf`）

**接收决策。** 首包到达时收集过去硬截止已经过完的帧，最多保留 45 个。少于 6 个时先用 min(150 ms, 剩余硬窗)。达到 6 个后按相似丢包条件加权，估计恢复 80% 可用字节所需时长，以 5 ms 网格确定软截止。到达软截止后，接收器在 5、10、20、30 ms 的前视窗评估增益，历史有足够可比样本时采用历史近邻，否则采用当前接收趋势。任一前视窗通过原阈值，才实际续等下一步 5 ms，且始终受本帧硬截止约束。提前恢复完整帧会直接关闭。[接收策略](../../../models/apps/vobree/Receiver.h)

在 A/FIFO 下复验，12 帧合计恢复 20,186,683 B，占 95.303%。前八帧首到时有 0、0、0、1、2、3、4、5 个可用历史帧。余下四帧的首次软检查都在首到 55 ms 后，三次同意续等，首到 70 ms 后停止。全段共 18 次实际软检查，其中 12 次同意续等。下表新增恢复量从每帧首次同意续等时起算，以随后实际恢复的唯一单元计数。

| 源帧 | 可用历史帧 | 首次软检查 ms | 最终关闭 ms | 续等 ms | 新增组 | 新增源字节 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1059 | 6 | 630.625832 | 645.625832 | 15 | 40 | 354,212 |
| 1060 | 7 | 698.830322 | 713.830322 | 15 | 29 | 289,816 |
| 1061 | 8 | 765.448935 | 780.448935 | 15 | 31 | 240,892 |
| 1062 | 9 | 830.064165 | 845.064165 | 15 | 23 | 252,088 |

四帧各次同意续等均由历史估计得出，合计新增 123 组、1,137,008 B。独立测试从本次 `unit_recovered` 事件复算每次首次续等后的分组数和字节。把实际 INET 到达序列与接收端反馈输入原版 Python 接收器，12 帧关闭时刻误差均为 0 ns，可用源字节逐帧相等。原始七档预分配表前 16,492 个字节与这十二帧逐组重算一致。[独立测试](../../../tests/vobree/test_continuous_wait.py) · [原接收器复核入口](../../../tests/vobree/reference_receiver.py)

**原生日志。** `vo-wait.csv` 由接收器在原有首到、软检查和最终关闭事件中写出。每行带传输帧和源帧 ID，`time_ns`、`first_arrival_ns`、`soft_deadline_ns`、`hard_deadline_ns`、`next_check_ns` 都是绝对仿真纳秒，缺失值为 −1。自适应模式下，窗口内首到行的 `decision` 为 `history` 或 `cold_start`。若首包在接收上限之后才抵达，日志另记 `after_receiver_deadline`，原关闭行保留当时实际看到的信息。软检查行给出 `extend` 或 `stop`，`history_horizons`、`fallback_horizons` 是本次分别采用历史和当前趋势的前视窗数。关闭行记录关闭原因、`history_frames`、实际累计 `checks`、`extensions`、恢复组和源字节。若发生续等，`extra_units`、`extra_source_bytes` 从首次同意续等时的已恢复量开始累计。软截止与硬截止相等、完整帧提前交付、全帧未到时都可能有零次软检查。运行时原始表位于归档的 `native/vo-wait.csv`。

**延后关闭试验。** 默认 `receiver_wait.mode=adaptive` 且 `extra_ns=0`。选择 `hold_to_deadline` 时，未齐的帧等到 `receiver_deadline_ns = hard_deadline_ns + extra_ns`，完整帧仍立即交付。可选择 0–50 ms 宽限。发送预算、配速、源帧原截止均沿用原配置。关闭行的 `recovered_by_original_deadline_units` 与 `recovered_by_original_deadline_bytes` 记录原截止内实际恢复的组和源字节；帧交付时间等于应用实际关闭时刻，原截止内可解码的单元数量与按期交付数量可分别核查。

同一 mid280 连续片段，原自适应、等到原截止、再加 20 ms 三种策略的 12 帧最终都恢复 20,186,683 B。等到原截止使关闭平均推迟 24.033 ms，加 20 ms 宽限则每帧再推迟 20 ms。受控双组用例中，原截止为 66.828537 ms，当时已恢复第一组 14,400 B。另一组在 67.140537 ms 才完整，设置 20 ms 宽限后该帧当即完整交付 28,800 B。次帧在 267.144406 ms 完整，三种策略在该时刻全部直接关闭。三路对照逐次核对实际发送、抵达、源帧预算与关闭时刻。[原生宽限回归](../../../tests/vobree/test_receive_grace.py)

```powershell
python models/apps/vobree/run_vobree.py --scenario configs/vobree/continuous/scenario-mid280.json --out build/vobree-continuous --run-id continuous-wait
python -m unittest discover -s tests/vobree -p "test_*.py" -v
D:/AppData/miniconda3/envs/py311/python.exe -B tests/vobree/reference_receiver.py build/vobree-continuous --scenario configs/vobree/continuous/scenario-mid280.json
```

正常运行从项目内的冻结素材和轨迹读取。重建媒体清单、区域、预览和场景时，可在带原 Octree DLL 和可见点投影器的研究环境执行 `D:/AppData/miniconda3/envs/py311/python.exe -B configs/vobree/continuous/import_sequence.py`。导入器核对源表、12 个包及单元散列，并按媒体清单的 SHA-256 登记独立预览。[导入器](import_sequence.py)
