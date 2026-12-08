# 仿真系统交换契约 v1

两个业务适配器、仿真运行器、Qt 回放与独立复算共享本目录中的格式。接口版本为字符串 `1.0`。八个模式分别验证，全部使用 JSON Schema Draft 2020-12，内部引用均可离线解析。[JSON Schema 规范](https://json-schema.org/draft/2020-12)

## 文档、生产者和消费者

| 模式 | 谁写入 → 谁读取 | 合成正例 |
|---|---|---|
| [场景](v1/scenario.schema.json) | 场景编辑/批处理 → 运行管理与模型适配器 | [VoBREE/C](examples/scenario-vobree.json)、[WebRTC/A](examples/scenario-webrtc.json) |
| [点云输入](v1/point-cloud.schema.json) | 八叉树归档导入器 → VoBREE 源端、点云恢复与预览 | [点云帧](examples/point-cloud.json) |
| [双目输入](v1/stereo-video.schema.json) | 原型视频导入器 → WebRTC 发送与呈现 | [单个拼接 AU](examples/stereo-video.json) |
| [事件](v1/event.schema.json) | 仿真内核与媒体接收端 → 归档、统计与回放 | [帧生成](examples/event.json) |
| [逐帧交付表](v1/frame-record.schema.json) | 事件与输入清单 → 内容回放、指标复算 | [一次未交付帧](examples/frame-record.json) |
| [队列统计](v1/queue-stats.schema.json) | 有向出口事件 → 瓶颈分析视图 | [空队列窗](examples/queue-stats.json) |
| [单场摘要](v1/summary.schema.json) | 输入与观测 → Qt 对照/后续跨会话分析 | [单场合成计量样例](examples/summary.json) |
| [终态索引](v1/run-result.schema.json) | 运行管理 → 归档读取、Qt 与独立复算 | [启动前失败](examples/run-result.json) |

样例 `provenance=synthetic_fixture`，仅用于检验字段、单位、引用和失败语义。`examples/fixture-bytes/inert.bin` 内容为整数 0 至 63 各一个字节，使项目可以检验完整文件和点云单元的 SHA-256。原型画面复现应导入可解码媒体。论文中采用数值轨迹的结果应披露轨迹来源、估算参数与适用范围。失败索引的日志是预先构造的样例文本。

数值仿真也可只输入按帧的已编码长度、几何组评分、可用依赖与时间轴。用 `payload_mode=trace_only` 选择此方式，输入来源标记为 `measured_trace` 或 `synthetic_trace`。两份尺寸轨迹分别见[点云组](examples/trace/point-cloud.json)和[双目 AU](examples/trace/stereo-video.json)。点云记录 `length_bytes`、`source_symbols` 和 `score`，可以省略空间坐标；此模式省去实字节归档、偏移和字节散列。双目记录仍保留拼接方式、实际或设定的编码尺寸及 `encoded_bytes`，无需媒体文件。两种输入均可用于数值网络事件与交付统计。Qt 在无真实媒体时仅显示帧状态或明确标识的示意；从受控码流还原画面时使用 `encoded_bytes` 模式（兼容已有缺省），再核实数据可解码性。区域指标另需可核验的区域参考信息。

## 类型与不变量

- `scenario_id` 和 `run_id` 使用字符串。实际发送的 `tx_frame_id` 在同一场、同一业务内唯一；循环使用同一个素材帧时，`source_frame_id` 可重复出现在不同发送帧中。`unit_id` 在一个源帧内唯一。
- 仿真时钟使用非负、有符号 64 位整数纳秒。时间戳字段均有 `_ns` 后缀。`generated_ns` 表示源帧生成，`release_ns` 表示可送给发送端，`hard_deadline_ns` 表示该帧的绝对业务截止，释放、截止均不能早于生成。释放晚于截止时保留该输入并记录过期，可据此观察编码积压。输入清单的时刻相对于片段起点；持续循环时按同一时间偏移平移三者。媒体 PTS、DTS 单独使用有符号时间基刻度。跨语言工具须保持整数精度。
- 每个输入文件引用由 `path` 和 `sha256` 组成。输入的相对路径以**项目根目录**解析，外部归档可使用显式只读绝对路径。终态索引的 `artifacts` 路径均相对于该场运行目录，必须解析到该目录内部。散列针对实际文件字节，读取前复验。
- `business` 唯一确定业务和方向。`vobree_uplink` 对应端侧配置 `vobree`、瓶颈上行；`webrtc_stereo_downlink` 对应 `webrtc`、瓶颈下行。反馈和位姿的实际包事件可以走反向。
- 指定版本的模式拒绝未声明字段。新版本应附迁移说明和旧版本固定样例的读取回归。改变计量含义或枚举需显式发布新契约，不能在原版本下替换含义。

## 场景

`media_manifest` 绑定该次使用的媒体清单。`endpoint_config` 绑定所选端侧原型的一份冻结配置，例如包寿命、编码配置、修复预算或 NACK 协商。适配器负责解析原生配置，检查业务类型与模型版本并记录有效参数。两份文件均随运行存档或以内容散列锁定。

| 字段 | 含义与约束 |
|---|---|
| `comparison` | `A_fifo` 为无重要性标记的 FIFO，`B_marked_fifo` 为打标后统一 FIFO，`C_marked_wrr` 为打标后加权轮询。C 要求 `network.wrr_weights`，A、B 无此字段 |
| `network.uplink / downlink` | 均沿各自的传输方向填写 ingress、core 与 egress 三跳。capacity_mbps 是十进制 Mbps，propagation_ns 是单向传播，不含排队和串行化 |
| `network.high_dscp / ordinary_dscp` | 源侧写入的代码点。可由入口清零配置显式模拟失效；A 只使用普通值。运行后检查路由器实际见到的标记 |
| `network.buffer_bytes / admission` | 瓶颈出口总缓冲字节与共同接纳规则。WRR 权重以包计数，比较时另存分队列实际服务字节 |
| `network.background / impairments` | 背景可关闭、设为固定负载或绑定释放轨迹；外生损伤可关闭或绑定轨迹。入口接纳、时间基和外生损伤文件格式需由模型适配器识别；识别失败即报告输入错误 |
| `window` 与 `seeds` | 半开统计窗为 [start_ns, end_ns)，要求 end_ns 大于 start_ns；follow_up_ns 是窗后追踪时长。媒体、外生网络变化与背景业务的随机种子分别冻结，跨策略保留实际产生的排队损失 |
| `paper_environment` 与 `path_offset_ms` | 论文工况 ID 引用共享目录。起点以毫秒计，相对 150 s 服务表零时刻。选定工况后，媒体方向与反向反馈随业务映射，运行快照保存工况、起点和实际使用的轨迹散列。 |

## 媒体输入

双目实测样例以每个 MP4 视频样本为一个 AU，保留其大小、PTS、DTS、关键帧与参考帧号。回放索引 `decoded_stereo_video` 同时绑定视频散列、素材 ID 和全套源帧号；左右眼文件各自校验散列。历史示范素材沿用 `illustrative_stereo_render`。[两种编码与实际样本表](../media/sunflower-sbs/README.md)

### 模拟编解码耗时

两种业务都在仿真时钟中安排源端编码与接收端解码。场景中的 `codec_timing.encode` 与 `codec_timing.decode` 分别声明服务时长模型。`fixed` 给出非负整数 `duration_ns`；`by_source_frame` 给出各 `source_frame_id` 对应的同单位时长。后者须覆盖所用源清单且每帧 ID 唯一，循环播放时按源 ID 复用。两个阶段可各自选择模型。每阶段的 `basis` 为 measured 或 estimated，`source_note` 记录样本测量配置、记录位置或工程估算依据。执行后的事件时刻是仿真输出；measured 表示模型参数引用了测量。比较各策略时固定参数，论文引用估算场景时写明数值、来源和适用范围。[固定估算示例](examples/trace/scenario-vobree.json) · [逐帧解码估算示例](examples/trace/scenario-webrtc.json)

默认参考模型在每场会话中各设一个非抢占的编码服务台和解码服务台，两者独立，可以流水重叠。就绪任务按 FIFO 进入该阶段；服务开始取“本任务就绪”和“该服务台上一个任务完成”两者的较晚时刻，服务完成才释放该服务台。上述 duration 是服务时间，排队等待另计。对 `model_from_generation` 按生成时刻提交编码，编码完成后才可进入发送路径；媒体清单中的 `release_ns` 可省略，若已保存历史值仅作校准参照。选择 `use_recorded_release` 时每帧须有已记录的释放时刻，由该时刻决定投放，编码模型仅作对照；接收端仍按场景模拟解码。旧清单允许读取；新场景编辑器在冻结运行快照时应显式保存完整处理参数。对于省略处理参数的旧场景，加载器在运行快照中写明所采用的工程估值及其依据，避免静默采用零耗时。

双目视频固定 `decode_granularity=frame`，左右眼拼接 AU 只占一次编码服务和一次解码服务。其接收端取得必需分片、满足参考条件后可排入解码，服务完成后才能取新画面。点云按一帧源负载模拟编码；解码可用 `ready_batch`（一次检查得到的可恢复单元作为一批），也可按 `frame`（对收集结束时已恢复的非空部分一次处理）。批模式的输入时长指**一批**服务时间，同一源帧可多次提交不同就绪单元。以拟合的单帧总耗时作为材料时，应选 frame 或先转换为有依据的批耗时。解码超时需区分“网络已可恢复”和“业务截止前解码就绪”。归入按期恢复/呈现的内容应满足所声明的截止条件；一次恢复的部分点集可独立进入解码。模型生成的编码完成事件 `frame_released`、解码完成事件 `decode_ready` 可带 `details.codec_start_ns`，用事件时刻减去服务开始时刻可复核实际模拟服务时长；点云批次还可记 `details.unit_ids`。记录 release 的历史回放未观测到服务起点时应留为缺省。

**VoBREE 字节素材。** 在带真实载荷的输入中，一帧关联一份 `pack` 并列出有空间位置的独立单元。单元用 `offset_bytes`、`length_bytes` 和 `sha256` 精确定位源字节，记录 `score`、`cell_xyz` 与 `source_symbols`。在 `source_packet` 模式每单元含一个源符号；在 `fec_group` 模式达到同组恢复条件后计入交付。导入器检查单元 ID、字节范围与散列，拒绝越界或重叠的单元。区域评价另需与该版点集对齐的 `region_map`；若缺失，就将区域指标标为不可用。逐帧修复配额、实际补发及到达的符号应从本次运行取得。

**WebRTC。** `codec=h264|h265`，媒体为单轨 `side_by_side`，一个源帧对应一个 AU。编码画布尺寸与 `eye_rects` 一同记录，还可保存真实渲染纹理尺寸、面板尺寸及刷新率；复现实有原型时，将 4K 编码宽高与码流或原型清单复核；合成轨迹中记录所设宽高。左右有效矩形须在画布内，符合 `eye_order` 指定的顺序且不重叠，中间空隙或上下黑边允许保留。PTS 和 DTS 的秒数由整数刻度乘以 `time_base.num / time_base.den` 得到。以解码顺序遍历 AU，双眼共用帧 ID 和 PTS。`reference_ids=[]` 表示已知无参考依赖，`null` 表示缺参考信息，后者要求接入真实解码输出或降级标记。模块须防止将 HEVC 开放 GOP 中的前导图像直接判为任意随机访问点后均可独立显示。

## 事件与归档

轻量归档以索引的 `recording_profile: compact` 标记。其 `events` 仅保留回放所需的帧级事件，投影后的序号可跳号。点云逐帧表保留首包、关闭前末包、末包时刻（纳秒）及关闭后的接收包数。汇总指标和这些证据均从未裁剪的运行事件一次计算。

可选 `network_activity` 采用 UTF-8 NDJSON。每行含 `version=1`、`run_id`、`start_ns`、`end_ns`、`uplink`、`downlink`、`background`。窗口左闭右开，时长为 100 ms，尾窗可更短。两条方向各有按路径顺序排列的三跳，每跳依次为媒体发送字节、媒体成功接收字节、媒体接收错误包数、全流量队列丢弃包数、全流量队列峰值字节。后两列只在核心段有值。`background` 表示窗口内核心出口有背景流量入队。实时监看只消费完整行，游标只读取结束时间已到的窗口。

逐事件流使用 UTF-8 NDJSON，每行独立通过 [event.schema.json](v1/event.schema.json)。同一运行内 `seq` 唯一且按记录顺序递增，`sim_time_ns` 非递减；事件必须引用已登记的运行与业务。所有帧级动作均能追溯到发送帧和源帧，显示时隙的帧号仅写在 details 中。new、repeat 同时记录 displayed_tx_frame_id 与 displayed_source_frame_id；repeat 保持上一实际显示帧的两种 ID，initial_wait 两种 ID 均缺省。帧内修复对应的 `unit_recovered` 事件携带有效源字节。按期完整度分母取自原始媒体输入，包括未获得交付的内容。

| 事件族 | 关键字段及消费方式 |
|---|---|
| frame_generated / frame_released | 以源时刻标记生成和进入发送路径，区分等待编码释放的时间 |
| packet_sent / packet_received | 在发送或接收接口记录实际报文的方向、接口、packet_id、role、ip_bytes、wire_bytes、source_bytes、外层 DSCP。packet_id 标识一次发送尝试，重传另用 original_packet_id 关联。IP 吞吐以指定接收接口 IP 字节计量，唯一可用源字节另由恢复/交付计算 |
| queue_enqueued / queue_dequeued / packet_dropped | 节点、接口、队列类别及操作完成后的占用字节；丢弃事件含原因。迟到、重复与重传均保留实际发生的包事件 |
| unit_recovered / frame_delivered / frame_closed | 单元恢复记录编号及来源，应用交付记录源字节与完整/部分状态，点云另存已提交的 unit_ids，关闭记录原因与是否已交付。VoBREE 支持非空部分，WebRTC 交付整幅拼接帧 |
| decode_ready / display_slot | 记录顺利完成的解码。每个双目显示时隙标记 new、repeat 或 initial_wait，后两者对新帧率的贡献为零；实际亮屏测量需要另有设备时间记录 |

归档终态为 completed、failed 或 cancelled。运行中界面状态由进程管理记录。成功终态要求进程退出码为 0，并且场景快照、日志、事件、原生标量向量及索引、交付表、队列统计和摘要均已落盘并通过散列核验。失败/取消须填写实际原因；若启动前失败，退出码为 null。快照与标准输出/错误文件仍可写入，空日志按真实空文件归档。校验完成后以原子替换发布终态索引，保持同一场运行的只读证据。

## 逐帧结果、队列统计与摘要

`summary.json` 的 `scenario_id` 标识源业务场景。同一场景可运行多种网络条件，跨工况比较读取 `network_condition`。其中 `paper_environment` 由实际使用的服务表 SHA-256 对照论文目录得到，其他轨迹记为 `null`。`path_offset_ms` 给出轨迹起点，`media_direction` 标明媒体上行或下行。`background_mode` 给出额外背景配置，取 `none`、`constant` 或 `trace`，恒定背景另列线上负载 `background_mbps`。同一论文轨迹叠加背景后仍能识别其基础工况。旧版摘要可缺少此对象，通过归档的场景快照与轨迹散列核验。

终态索引的 `frames` 和 `queue_stats` 分别指向 UTF-8 NDJSON 表，`summary` 指向一个 UTF-8 JSON 对象。三者均能投影至同一 `run_id` 和 `business`。样例 JSON 各为一条展开书写的记录，写入 NDJSON 时每条占一个物理行。

- **逐帧表。** 每个实际生成的 `tx_frame_id` 在随访结束后的表中出现一次。记录生成、释放、业务硬截止、首源包上链、关闭以及实际交付的仿真时刻。未首发则 `first_source_sent_ns=null`；未交付的帧保留 `mode=null`、`delivered_ns=null`、`source_bytes=0`。VoBREE 的 `unit_ids` 只列出在交付时被该帧接纳的独立单元，`partial` 表示有效源字节介于零和整帧总量之间，`complete` 要求两者相等。WebRTC 双目帧只能整幅交付，另列可为空的解码就绪和首次显示时刻；参考缺失、播放过期和随访结束可通过 `close_reason` 回查。收齐传输与成功呈现分别计量。
- **队列表。** 每一行的唯一键由运行、半开统计窗、方向、节点、接口、队列类和流量类别组成。高/普通媒体由源端内容标签关联，FIFO 也可分开复核；反馈、位姿和背景另列。全部 `*_wire_bytes` 使用该出口链路层长度，每行以同一流量类别的缓冲占用份额记账。核对 `offered = admitted + admission_drop`、`start_occupancy + admitted = dequeued + end_occupancy`；适用于本版共享缓冲尾丢、无在队移除的出口。外生链路损失和端侧过期单独计入事件。等待均值按本窗出队包计算，包含本窗前入队包的完整等待；没有出队包时 `mean_wait_ms={value:null,sample_count:0}`。
- **单场摘要。** `window` 固定 [start_ns,end_ns)，`follow_up_ns` 指之后继续追踪的长度。`receiver_ip_throughput_mbps` 按媒体方向接收接口实际到达的媒体 IP 字节计，包括媒体相关描述、修复和重传；背景、反向反馈和位姿分开。`on_time_source_goodput_mbps` 按窗内按期交付的唯一源字节计算。两者均除以同一正窗长并换算十进制 Mbps，正窗内零到达可得 0。`mean_frame_jitter_ms` 按相邻交付帧相对各自生成间隔的绝对差计量，以后一帧的交付时刻入窗，可使用窗前交付的前一帧。
- VoBREE 的两个 `*_on_time_recovery_pct` 是生成窗内各帧同一区域点恢复百分比的等帧权均值，sample_count 为该区域参考点非空且掩膜可核验的源帧数。可见但没恢复的帧计 0，区域无点或缺失掩膜须计入不可评估原因。WebRTC 的 `on_time_new_display_pct` 分母为生成窗内应呈现的不同双目 AU，按各自截止随访；新帧率以窗内首次呈现的不同发送帧数除以窗长。`repeat_duration_ms` 为复用旧画面的额外显示时隙与观测窗相交时长之和，首帧等待另由显示事件记录。随访未覆盖某帧截止时，应记录右删失，在报告按期指标之前补足随访或披露有效覆盖。
- 含 `sample_count` 的统计量有效数为零时，`value` 必须为 null；有效数为正时须给出数值。百分数使用 0–100，抖动/等待使用毫秒。摘要中的计数为该场有效帧、帧对或出队包数，跨随机种子的比较另以独立运行作为抽样单位。

## 验证分工

JSON Schema 检查类型、各业务的方向、枚举、条件必填字段和成功/失败索引形状。文件层核验引用散列、场景与媒体关联及归档路径边界。媒体导入器核实偏移、时间基、左右眼、解码依赖与原始字节。事件/结果核验器检查跨行顺序、唯一性、队列及字节守恒和帧因果链。各层应独立报告失败位置及字段路径。配对运行、实际解码、丢包恢复和 Qt 呈现需要随后运行真实短场景验收。
## 工作台实时事件（R02、R03、R05、R06、R07；T02、T03、T05、T06、T07）

使用 `runner/run.py start --live` 时，运行器在输入及预览冻结完成后原子发布 `live-inputs.json`。它包含 `schema_version`（`1.0`）、`run_id`、`business`、实际应用的 `scenario`、`media_manifest` 引用以及存在时的 `preview_points` 或 `stereo_preview` 引用。引用的路径相对于该次运行目录。工作台可在仿真尚未结束时读取这些输入。

完整行可增量读取自 `native/live.ndjson`。每行包含 `sim_time_ns`、`event_type`、`tx_frame_id`、`source_frame_id` 和 `details`。时间单位为仿真纳秒，按原生事件执行顺序写出，缺少帧标识时为 `-1`。帧相关类型为 `frame_generated`、`frame_released`、`first_source_sent`、`frame_delivered`、`frame_closed`、`decode_ready`。`first_source_sent` 记录该帧第一个源包在源端 PPP 接口实际发出的时刻，与归档帧表一致。其他帧事件沿用原生事件的 `details`。双目按 `display_slot` 中的 `outcome` 及已显示的同一帧 ID 驱动两眼。点云恢复画面依据 `frame_delivered` 的 `unit_ids`，在同帧 `decode_ready` 后更新。逐帧曲线在关闭时计算，空交付的完整度为零，时延缺样。

实时模式在发布事件时按仿真时钟进行约 1× 的墙钟节流。该节流只作用于墙钟，仿真事件的时间戳、随机种子和传输行为沿用相同配置。界面轮询文件的新增完整行，运行结束、整理归档和取消均沿用现有进程控制。正式终态索引中的 `live_trace` 为可选引用，存在时随归档进行散列校验。取消运行的实时观测只作为该次中间结果，未完成的行不进入图。关闭实时监看时继续使用原有离线模式。

循环点云的预览可带可选字段 `aliases`，每项为 `[本次素材中的 source_frame_id, 预览 frames 中的原内容帧编号]`。数组中的目标编号直接查询 `frames`，点样本与组编号由同一个原内容帧提供。旧预览按 `frames` 直接键入；两种格式共用相同的冻结、散列校验和媒体渲染入口。

完整数据集可为单个预览帧提供 `points_ref`。该引用相对预览清单，限定在 `point-previews/`，引用文件是该帧的点样本 JSON 数组，元素为 `[x, y, z, r, g, b, unit_id]`。同一帧使用内联 `points` 或 `points_ref`。运行器随索引复制并核验引用，终态校验会复查分帧文件。Qt 在显示该帧时读取其样本并缓存少量近期帧。样本与实际交付的源字节分开计量。
