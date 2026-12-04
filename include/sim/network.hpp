#pragma once

#include "sim/types.hpp"

namespace sim {

/// @brief 网络对照组。B 与 A 使用同一 FIFO，B 保留源端 DSCP 标记供核对。
enum class Comparison { Fifo, MarkedFifo, MarkedWrr };

/// @brief 分类后的服务队列。在统一排队配置下所有包进入同一个服务队列。
enum class ServiceQueue { Unified, High, Ordinary };

/// @brief 当前有向出口实际可见的分组字段。dscp 记录重标记之后的外层值。
struct EgressHeader {
    Direction direction;
    std::uint8_t dscp;
};

/// @brief 核心出口分类策略。分类结果决定服务队列，服务时机与缓冲由 INET 队列负责。
class ICoreClassifier {
public:
    virtual ~ICoreClassifier() = default;
    /// 根据本出口的配置及当前外层报头选择队列；越界 DSCP 返回 InvalidInput。
    virtual Result<ServiceQueue> classify(const EgressHeader& header) const = 0;
};

} // namespace sim
