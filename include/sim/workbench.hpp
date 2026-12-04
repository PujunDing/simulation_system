#pragma once

#include "sim/observation.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace sim {

/// @brief 外部仿真工作进程的一次运行。目录由运行管理器独占，新运行使用新 run_id。
struct RunRequest {
    std::string run_id;
    std::filesystem::path scenario_snapshot;
    std::filesystem::path output_directory;
};

/// @brief 从桌面入口可见的生命周期。启动／运行／正在取消是进程状态；其余三个是最终结果。
enum class RunState { Starting, Running, Cancelling, Completed, Failed, Cancelled };

/// @brief 一次状态快照。已发布终态清单时给出其路径（包括失败或取消清单）；失败须保留诊断。
struct RunSnapshot {
    std::string run_id;
    RunState state;
    std::optional<std::filesystem::path> result_manifest;
    std::optional<PortError> diagnostic;
};

/// @brief 桌面和批处理共用的运行入口；子进程及其生命周期由实现拥有。
class IRunController {
public:
    virtual ~IRunController() = default;
    /// 非阻塞地接受新任务；配置或运行编号错误在创建工作进程前返回。
    virtual Status start(const RunRequest& request) = 0;
    /// 返回已有运行的当前快照；未登记的运行编号返回 InvalidInput。
    virtual Result<RunSnapshot> inspect(const std::string& run_id) const = 0;
    /// 提交取消；重复请求幂等。已发布的终态保持原样，可用 inspect 取得实际状态。
    virtual Status cancel(const std::string& run_id) = 0;
};

/// @brief 一次定位所得的业务状态索引。纯轨迹可直接展示恢复单元；配套素材经过校验后可用于画面回放。
struct CloudPreview { FrameKey frame; CloudDelivery received; };
using Preview = std::variant<CloudPreview, DisplaySlot>;

/// @brief 同一完成运行的观测证据。各路径由适配器依据结果清单解析、校验后返回，供只读使用。
struct RunEvidence {
    std::string run_id;
    std::string scenario_id;
    Business business;
    Comparison comparison;
    std::filesystem::path scenario_snapshot; ///< 统计窗、随访、种子和网络条件。
    std::filesystem::path summary; ///< 已按契约汇总的测量值、单位和样本口径。
    std::filesystem::path frames; ///< 逐帧状态与交付时间；未交付和未能估计也可追溯。
    std::filesystem::path queue_stats; ///< 对应方向、出口、类别和统计窗的队列观测。
    std::filesystem::path events; ///< 供定位及独立复算的原始仿真事件。
};

/// @brief 按事件时钟或源内容定位。循环素材必须用 TxFrameId 消除同一源帧多次投放的歧义。
class IReplayReader {
public:
    virtual ~IReplayReader() = default;
    /// 给出当前回放的结果索引。Qt 按 summary 口径展示指标；数据缺失或校验失败返回错误。
    virtual Result<RunEvidence> evidence() const = 0;
    /// 返回不晚于 at 的最近业务画面状态，初始化后尚未有画面时返回 nullopt。
    virtual Result<std::optional<Preview>> at_time(SimTime at) const = 0;
    /// 返回指定投放首次产生的可预览状态；该帧始终未交付时返回 nullopt。
    virtual Result<std::optional<Preview>> by_frame(TxFrameId frame) const = 0;
};

/// @brief Qt 和独立分析工具打开归档的公共入口。资源不可读或清单状态不合规时返回显式错误。
class IReplayStore {
public:
    virtual ~IReplayStore() = default;
    /// 读取已完成运行的清单，验证版本、业务和关联结果后，向调用者移交独占的只读回放会话。
    virtual Result<std::unique_ptr<IReplayReader>> open(
        const std::filesystem::path& result_manifest) const = 0;
};

} // namespace sim
