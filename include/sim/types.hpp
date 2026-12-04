#pragma once

#include <cstdint>
#include <string>
#include <variant>

namespace sim {

/// @brief 从仿真起点起算的非负纳秒。由运行适配层在输入边界检查值域。
struct SimTime { std::int64_t ns; };

/// @brief 非负时间长度，以纳秒计。绝对时刻与持续时间使用不同类型。
struct SimDuration { std::int64_t ns; };

/// @brief 字节计量。在哪一协议层计数由字段说明指定。
struct ByteCount { std::uint64_t bytes; };

/// @brief 内容清单内的原始帧号。循环重放可以再次使用同一源帧。
struct SourceFrameId { std::uint64_t value; };

/// @brief 本次运行、该媒体流中的投放帧号。跨循环单调递增。
struct TxFrameId { std::uint64_t value; };

/// @brief 一次投放与归档帧之间的对应关系。
struct FrameKey { SourceFrameId source; TxFrameId transmission; };

/// @brief 点云独立源包或 FEC 编码组的归档标识；仅在所属帧内唯一。
struct UnitId { std::uint64_t value; };

/// @brief 一次 IP 分组传输尝试的仿真追踪号。每次实际重传取得新号。
struct PacketId { std::uint64_t value; };

/// @brief 运行所选媒体业务。两种模式共用底层网络及观测时钟。
enum class Business { VoBreeUplink, WebRtcStereoDownlink };

/// @brief 相对云端的传输方向，背景流及反馈流也使用此定义。
enum class Direction { Uplink, Downlink };

/// @brief 失败归类，供批处理入口和 Qt 以同一方式呈现。
enum class ErrorCode { InvalidInput, Unsupported, MissingAsset, IoFailure, InvalidState, WorkerFailure };

/// @brief 可报告的边界错误。context 标明字段路径、运行编号或文件，detail 给出具体原因。
struct PortError { ErrorCode code; std::string context; std::string detail; };

/// @brief 返回值或显式错误。各端口调用成功时产生的值由调用者持有。
template<class T> using Result = std::variant<T, PortError>;

/// @brief 无返回值操作的结果，monostate 表示已完成本次操作。
using Status = Result<std::monostate>;

} // namespace sim
