# 跨核心网沉浸式媒体传输仿真系统

本项目使用 OMNeT++ 和 INET 模拟体积视频上行与双目视频下行，在相同的瓶颈网络上比较媒体交付、链路服务和接收端呈现。Qt 工作台用于配置场景、实时监看、回放归档与比较结果。

| 业务 | 仿真内容 | 工作台预设 |
| --- | --- | --- |
| VoBREE 体积视频上行 | 点云分组、冗余分配、限时恢复与部分帧交付 | Longdress · 80 s，300 个原始帧循环四次 |
| WebRTC 双目下行 | 单轨 H.264/H.265 访问单元分片、接收反馈、补发与显示 | 快速转头 · 80 s，3840×2160 左右拼接，30 fps |

仿真读取帧大小、媒体依赖和处理耗时，逐包模拟发送、排队、丢失、恢复和交付。媒体清单注明输入来源，场景注明处理耗时的实测或估计依据。工作台根据交付事件选择关联的预览内容。

## 快速检查

在仓库根目录执行。框架检查需要 CMake 3.21 或更新版、C++17 编译器和 Python 3.10 或更新版。使用能调用本机 C++ 编译器的终端。

```powershell
python -m pip install -r tests/requirements.txt
cmake -S . -B build/framework -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/framework --config Release
ctest --test-dir build/framework -C Release --output-on-failure --no-tests=error
```

这组检查覆盖公共 C++ 接口、场景契约、素材引用和运行器的基础行为。GitHub Actions 配置为在 Windows 上执行同组检查。使用已提供的双目样片可进一步执行原生仿真。完整步骤见 [构建与复现](docs/构建与复现.md)。

## 运行入口

- **命令行**。由 [runner/run.py](runner/run.py) 校验并冻结场景、启动仿真和管理归档。
- **桌面**。配置 Windows 工具链和媒体后，通过 [tools/start-desktop.ps1](tools/start-desktop.ps1) 启动。工作台的两项长片段预设在生成相应输入后出现。详见 [构建与复现](docs/构建与复现.md)。
- **核验与复算**。用运行器的 `verify` 检查结果索引和文件摘要。研究运行可从完整归档用 [analysis/audit_run.py](analysis/audit_run.py) 独立复算吞吐与抖动。

## 目录

| 目录 | 职责 |
| --- | --- |
| [configs/](configs/README.md) | 业务场景、端点参数和八种论文网络工况 |
| [contracts/](contracts/README.md)、[include/](include/README.md) | 版本化交换格式、合成样例和公共 C++ 接口 |
| [models/network/](models/network/README.md) | OMNeT++/INET 拓扑、瓶颈队列和网络事件 |
| [models/apps/vobree/](models/apps/vobree/README.md)、[models/apps/webrtc/](models/apps/webrtc/README.md) | 两类媒体的发送与接收模型 |
| [runner/](runner/README.md)、[analysis/](analysis/README.md) | 运行、归档与指标复算 |
| [desktop/](desktop/README.md) | 独立的 Qt CMake 工程 |
| [media/](media/README.md)、[tests/](tests/CMakeLists.txt)、[tools/](tools/) | 公开素材及其生成工具、测试和运行脚本 |

`build/`、`runs/` 分别存放本机生成的构建和媒体输入、运行归档。Longdress 原始数据、编码包和点云预览由具备适用授权的使用者本地准备。双目样片的来源与署名见 [素材说明](media/README.md) 和 [第三方代码与素材](THIRD_PARTY_NOTICES.md)。改动和回归的提交约定见 [贡献指南](CONTRIBUTING.md)。
