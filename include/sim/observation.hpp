#pragma once

#include "sim/media.hpp"
#include "sim/network.hpp"

#include <string>

namespace sim {

/// @brief 交付一个已恢复点集，units 可追溯至内容归档；unique_source_bytes 已按媒体单元去重。
enum class DeliveryMode { Partial, Complete };
struct CloudDelivery { std::vector<UnitId> units; ByteCount unique_source_bytes; DeliveryMode mode; };

/// @brief 完整拼接 AU 的交付以唯一的源字节数计量。该时刻与后继解码就绪及显示时隙分别记录。
struct StereoDelivery { ByteCount unique_source_bytes; };

/// @brief 一个非空媒体交付，frame 是实际获得交付的内容标识。
struct FrameDelivery { FrameKey frame; std::variant<CloudDelivery, StereoDelivery> content; };

enum class DisplayOutcome { NewFrame, RepeatPrevious, WaitingForFirst };

/// @brief 一次双目显示时隙。首次等待时 displayed_frame 为空；复用时保留上次实际呈现的同一帧号。
struct DisplaySlot { DisplayOutcome outcome; std::optional<FrameKey> displayed_frame; };

enum class FrameStage { Generated, Released, DecodeReady };

/// @brief 编码释放、解码就绪由模拟时钟产生。可选服务起点用于与排队/网络等待分别记账。
struct FrameObservation {
    FrameKey frame;
    FrameStage stage;
    std::optional<SimTime> codec_start;
    /// VoBREE 本次解码就绪的单元集合。对整幅 WebRTC 双目 AU 留空。
    std::optional<std::vector<UnitId>> decoded_units;
};
/// @brief 关闭原因及本帧是否已交付；整帧未交付也留下终态记录。
enum class CloseReason { Complete, Deadline, WaitGainExhausted, NoInput, DependencyMissing, EndOfFollowUp };
struct FrameClosed { FrameKey frame; CloseReason reason; bool delivered; };

enum class PacketStage { Sent, Received, Enqueued, Dequeued, Dropped };
enum class PacketRole { Source, Repair, Retransmission, Metadata, Feedback, Pose, Background };
enum class DropReason { BufferFull, ExternalLoss, Expired, Other };

/// @brief 一个可在指定节点及接口复核的 IP 层事件，含媒体流、反馈或背景业务的分类信息。
struct PacketObservation {
    PacketId id;
    PacketRole role;
    std::string node_id;
    std::string interface_id;
    Direction direction;
    PacketStage stage;
    ByteCount ip_bytes;
    ByteCount wire_bytes; ///< 本跳链路层记账长度。
    ByteCount source_bytes; ///< 包内源内容的长度；修复、控制等独立开销计零。
    std::uint8_t dscp; ///< 本跳观察到的外层标记。
    std::optional<ServiceQueue> queue; ///< 进出队观察时必填。
    std::optional<ByteCount> occupancy_bytes; ///< 进出队动作完成后，该服务队列占用的字节数。
    std::optional<FrameKey> frame;
    std::optional<UnitId> unit;
    std::optional<std::uint32_t> symbol_index;
    std::optional<PacketId> original_packet; ///< RTX 必填，指向原先发送的分组。
    std::optional<DropReason> drop_reason; ///< 仅在丢弃事件填写。
};

enum class RecoveryMethod { Received, Fec };
struct UnitRecovery { FrameKey frame; UnitId unit; ByteCount unique_source_bytes; RecoveryMethod method; };

using EventBody = std::variant<FrameObservation, FrameClosed, PacketObservation, UnitRecovery, FrameDelivery, DisplaySlot>;

/// @brief 单一运行事件，序号由记录适配器统一产生，以便对同一时间戳的先后关系复查。
struct TimedEvent { std::uint64_t sequence; SimTime at; EventBody body; };

/// @brief 一次仿真运行的观测端口。实例在运行开始时绑定运行编号和输出目录。
class IEventSink {
public:
    virtual ~IEventSink() = default;
    /// 在事件发生后按仿真顺序提交。失败须传回运行管理器并终止成功发布，禁止静默缺行。
    virtual Status append(const TimedEvent& event) = 0;
    /// 排空缓冲并报告存储错误，成功返回后才允许发布已完成结果。
    virtual Status flush() = 0;
};

/// @brief 接收端在当前时刻产生的反馈、媒体状态与下次检查时间。
/// @details 反馈在网内占用容量并实际送回发送端；记录适配器按输出顺序写入当前时刻的观察。
struct ReceiverStep {
    std::vector<std::variant<CloudFeedback, WebRtcFeedback>> feedback;
    std::vector<std::variant<FrameObservation, FrameClosed, UnitRecovery, FrameDelivery, DisplaySlot>> observations;
    std::optional<SimTime> wake_at;
};

/// @brief 每个业务实例使用自己的交付条件。运行中的丢失、过期和重复是媒体状态，可产生观察。
class IReceiver {
public:
    virtual ~IReceiver() = default;
    /// 将实际到达的媒体分包交给对应业务；协议元数据的可用性依据实际到达顺序确定。
    virtual Result<ReceiverStep> on_receive(SimTime now, const MediaPacket& packet) = 0;
    /// 首次调用可由运行器安排在会话起点，随后按 wake_at 处理收集截止、反馈或显示时隙。
    virtual Result<ReceiverStep> on_timer(SimTime now) = 0;
};

} // namespace sim
