# 跨核心网沉浸式媒体传输仿真系统

第五章工程研究带宽竞争时，核心网出口的服务顺序怎样影响接收端实际可用的媒体内容。**体积视频上行使用 VoBREE，双目 VR 下行使用 WebRTC**。VR 原型输出 H.264 或 H.265，一条视频轨中左右眼拼接后整帧为 4K。

两种业务都在仿真时钟上推进编解码。最小输入是一组带时间戳的压缩帧大小、业务所需的依赖或独立单元描述，以及编码、解码各自的服务耗时。已有测时可按源帧回放，暂缺测时可使用注明依据的估计值。网络照常按分组模拟发送、排队、丢失、恢复与交付。Qt 可用与源帧关联的展示素材回放接收结果。

## 启动与回放

公开仓库提供仿真代码、配置和有开放许可的双目样片。VoBREE 的 Longdress 实验使用本地获许可的 8i 码流、点云清单与预览。在本地部署时，按素材来源说明准备对应文件，再运行点云场景或相关测试。[本地素材来源与使用范围](media/README.md)

在本机双击 [启动仿真工作台](启动仿真工作台.cmd)，或在项目根目录的 PowerShell 窗口运行 `./tools/start-desktop.ps1`。在顶部依次选择业务、媒体、网络环境和队列策略，点击“运行仿真”。两种业务都支持论文八工况；在阶跃工况中可选择降容或升容前 100 ms 作为轨迹起点。工作台支持暂停、定位至源帧、打开历史归档，以及在同一仿真时刻并排对照两次运行。

VR 默认使用 Sunflower 立体视频的 H.264 片段，媒体菜单还提供同片段的 H.265 编码和 4 秒的“快速转头”双目样片。两眼拼接后整帧为 3840×2160。WebRTC 按实际编码 AU 字节分片，Qt 按仿真显示记录选取该 AU 的左右眼画面。QtUI.skill、媒体素材和仿真归档都在本项目下。[Sunflower 码流与许可](media/sunflower-sbs/README.md) · [快速转头样片与逐帧对比](docs/高运动双目负载.md)

| 要观察的行为 | 场景 |
|---|---|
| 比较论文第 4.3 节八种 RTT、容量、丢包与乱序条件下的按期完整度 | [280 Mbps、20 ms 默认场景](configs/vobree/environments/scenario-mid280.json) · [八种工况与输入出处](configs/vobree/environments/README.md) |
| 观察有历史样本时，完整度估计如何触发续等和关闭 | [连续 12 帧自适应等待](configs/vobree/continuous/README.md) |
| 同一立体视频在两个编码和八种工况下的分片、补发与显示 | [H.264](configs/webrtc/scenario-measured-h264.json) · [H.265](configs/webrtc/scenario-measured-h265.json) |
| 双目下行的 GCC 反馈、共享配速与缺片补发 | [WebRTC GCC 场景](configs/webrtc/scenario-gcc.json) |
| 固定配速下追踪及时补发及错过截止后的参考帧恢复 | [及时 RTX](configs/webrtc/scenario.json) · [迟到 RTX](configs/webrtc/scenario-late.json) |
| 同一瓶颈下比较 FIFO、只打标 FIFO 与分级调度 | [点云竞争](configs/network/vobree-competition.json) · [双目竞争](configs/network/webrtc-competition.json) |

本机使用 OMNeT++ 6.4.0、已编译的 INET 4.7.0、Qt 6.9、Clang64、CMake 和 Python 3.11。网络模块读取 `SIM_OMNET_ROOT`、`SIM_INET_ROOT`，默认指向本机 D 盘工具链；桌面启动脚本可通过 `-QtKit`、`-Make`、`-Python` 指定对应工具。Python 运行需要 `jsonschema`，系统测试另用 `pytest`。依赖版本范围见 [Python 依赖](tests/requirements.txt)。

命令行和 Qt 使用相同的运行入口。在本机可直接执行：

```powershell
& 'D:/AppData/miniconda3/envs/py311/python.exe' -B runner/run.py start --scenario configs/vobree/environments/scenario-mid280.json
& 'D:/AppData/miniconda3/envs/py311/python.exe' -B runner/run.py start --scenario configs/webrtc/scenario-measured-h264.json --environment step400 --path-offset-ms 49800
```

每次运行在 `runs/<运行编号>/` 生成独立档案，包含实际使用的输入、进程输出、OMNeT++ 原生结果、PPP 链路记录、逐帧交付与指标摘要。编号显示在命令行和工作台中。用 `runner/run.py verify <result.json>` 核验文件散列，用 `analysis/audit_run.py <result.json>` 从链路与交付原始记录独立复算吞吐量、按期有效吞吐和平均帧间抖动。

**看某一帧为什么停止等待。** 在点云业务中选择“连续帧 · 自适应等待”，运行后打开“逐帧交付”，定位至源帧 1059。第一条软检查记录给出当时能恢复的源字节，随后可沿每次检查追到交付时刻。点击其他帧可查看因恢复完整、续等收益不足或达到上限而关闭的实际记录。界面上方的关键区域与普通区域按可见点统计，逐帧表的完整度按该帧源字节统计。[逐帧审计程序](analysis/audit_cloud_wait.py)

## 工程资料

| 要查什么 | 从这里进入 |
|---|---|
| 系统业务、演示方式、核心网对照及论文安排 | [第五章业务需求与系统方案](第五章业务需求与系统方案.md) |
| 哪些复用原型、哪些必须开发、一次运行如何传递数据 | [组件边界与复用清单](docs/组件边界与复用清单.md) |
| 发送、接收、分类、观测、运行和回放怎样对接 | [C++ 接口与调用约定](include/README.md) · [公共头文件](include/sim/contracts.hpp) |
| 场景、两类素材、事件及结果如何落盘 | [交换契约与实例](contracts/README.md) |
| 开发顺序、何时能验收、下次改动要补哪些测试 | [开发与验收计划](开发与验收计划.md) · [工程流程与证据追踪](docs/工程流程与证据追踪.md) |

## 工程入口

| 位置 | 负责的工作 |
|---|---|
| [configs/](configs/README.md) 与 [media/](media/README.md) | 场景、媒体大小与处理耗时轨迹、可选码流及展示素材。在 `contracts/examples/` 中维护小型合成样例 |
| [runner/](runner/README.md) | 场景校验与冻结、真实进程生命周期、各场运行隔离 |
| [models/network/](models/network/README.md) | OMNeT++ / INET 拓扑、实际瓶颈出口与背景竞争流 |
| [models/apps/vobree/](models/apps/vobree/README.md) | 源帧释放、预算、帧内保护和截止时的部分点云交付 |
| [models/apps/webrtc/](models/apps/webrtc/README.md) | 单轨双目编码帧、反馈和补发、解码就绪时刻及显示时隙 |
| [desktop/](desktop/README.md) 与 [analysis/](analysis/README.md) | Qt 配置与同步回放、按原始记录独立复算 |
| [tests/](tests/CMakeLists.txt) 与 [tools/](tools/check-framework.ps1) | 独立头文件编译、输入正反例、样例完整性及本地运行入口 |
| `build/` 与 `runs/<运行编号>/` | 构建/检查输出与后续的真实仿真归档，这两者独立管理 |

## 复验框架

在本项目根目录打开 PowerShell，执行：

```powershell
.\tools\check-framework.ps1
```

脚本使用本机已核对的 Clang64 编译器、MinGW Make、CMake/CTest 和 Python。可用 `-Compiler`、`-MakeProgram`、`-Python` 指定其他安装位置。改用另一套编译器时指定新的 `-BuildName`。需要安装 Python 依赖时，使用相应解释器和 [tests/requirements.txt](tests/requirements.txt)。运行结束会输出该次检查目录，其中包含 CTest 日志和 JUnit XML。一次失败不覆盖前一次记录。

通用 CMake 入口如下，要求 CMake 3.21 及以上、C++17 编译器、Python 3.9 及以上与测试依赖。

```shell
cmake -S . -B build/local -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/local --config Release
ctest --test-dir build/local -C Release --output-on-failure --no-tests=error
```

公共头分别作为独立翻译单元编译。JSON 测试会拒绝业务与端侧方案错配、双轨冒充拼接单轨、成功索引缺失证据等输入，并复查素材寻址与 SHA-256。样例中的 `synthetic_fixture` 清楚标记其用途；研究结果需实际执行并通过 [T01–T08](开发与验收计划.md) 中对应的验收。

## 系统级回归

运行 [check-system.ps1](tools/check-system.ps1) 可执行框架检查、真实三跳校准、两类端侧行为与竞争工况、独立指标复算、冻结输入迁移和 Qt 运行/取消/回放测试。该入口在 `build/system-checks/` 建立独立证据目录。当前实现、验证口径和已知边界见 [版本验证记录](docs/双业务仿真实现与验证.md)。后续改动遵循 [项目工程约定](AGENTS.md)。
