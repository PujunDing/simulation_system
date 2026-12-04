#pragma once

#include "sim/types.hpp"

#include <optional>
#include <vector>

namespace sim {

/// @brief 归档声明的点云恢复边界，供接收端在解码和 FEC 恢复时使用。
enum class CloudGranularity { SourcePacket, FecGroup };

/// @brief VoBREE 一个独立单元的负载及评分。score 取 [0,1]，source_symbols 为必需的不同源符号个数。
struct CloudUnit {
    UnitId id;
    ByteCount source_bytes;
    std::uint32_t source_symbols;
    double score;
};

/// @brief 同一媒体帧的绝对仿真时刻。released_at 是按场景的耗时模型计算或由轨迹直接给出的释放时刻。
struct FrameTiming { SimTime generated_at; SimTime released_at; SimTime hard_deadline; };

/// @brief 从已验证的点云清单投放一帧。granularity 对应本次封装的恢复单位。
struct PointCloudFrame {
    FrameKey frame;
    FrameTiming timing;
    CloudGranularity granularity;
    std::vector<CloudUnit> units;
};

/// @brief WebRTC 下行按原型素材选择的双目视频编码。
enum class VideoCodec { H264, H265 };
/// @brief 一整幅左右拼接画面的编码像素尺寸。
struct PixelSize { std::uint32_t width; std::uint32_t height; };

/// @brief WebRTC 发送端的一条编码访问单元。双眼横向拼接后共用该 AU、帧号和截止时刻。
struct StereoAccessUnit {
    FrameKey frame;
    FrameTiming timing;
    VideoCodec codec;
    PixelSize coded_frame;
    ByteCount encoded_bytes;
    bool random_access;
    /// nullopt 表示源数据未提供依赖信息；空列表表示已知无需依赖其他 AU。
    std::optional<std::vector<SourceFrameId>> references;
};

/// @brief 一个点云媒体分包在帧内的位置。描述包可以没有单元；同一组内符号按编号去重。
enum class CloudPacketKind { FrameDescription, Source, Repair };
struct CloudFragment {
    CloudPacketKind kind;
    std::optional<UnitId> unit;
    std::uint32_t symbol_index;
};

/// @brief RTP 包的逻辑标识；SSRC 与序号由传输适配器生成；RTX 带回原媒体包标识。
struct RtpFragment {
    std::uint32_t ssrc;
    std::uint16_t sequence;
    std::optional<PacketId> retransmits;
    bool end_of_access_unit;
};

/// @brief 媒体字节在该帧/归档单元中的区间；复用、聚合分片可以对应多个区间。
struct MediaSlice { ByteCount offset; ByteCount length; };

using ReleasedFrame = std::variant<PointCloudFrame, StereoAccessUnit>;

enum class CodecStage { Encode, Decode };

/// @brief 编解码服务耗时查询。实例绑定业务和场景中各阶段的固定值或逐源帧耗时表。
class ICodecTiming {
public:
    virtual ~ICodecTiming() = default;
    /// 获取一次建模服务的耗时（ns）；不含队列、传输或显示等待。逐帧条目缺失须报告错误。
    virtual Result<SimDuration> service_time(CodecStage stage, SourceFrameId frame) const = 0;
};

/// @brief 数值轨迹或编码素材的只读输入。两者均可按冻结的帧长、依赖和释放计划产生仿真负载。
class IMediaSource {
public:
    virtual ~IMediaSource() = default;
    /// 依投放序号读取。序号从 0 开始；超过计划末尾返回 nullopt，损坏输入返回错误。
    virtual Result<std::optional<ReleasedFrame>> frame_at(std::uint64_t release_index) const = 0;
    /// 可选素材读取。点云须指定单元，视频从 AU 起点寻址；纯轨迹调用本项返回 MissingAsset。
    virtual Result<std::vector<std::uint8_t>> read_bytes(
        SourceFrameId frame, std::optional<UnitId> unit, MediaSlice range) const = 0;
};

/// @brief 发给网络适配器的媒体分包。负载长度以 IP 上层载荷计，由适配器加 IP 等各层开销。
/// @details frame 和 fragment 是端侧关联信息。中间节点分类器仅能读取实际外层报头。
struct MediaPacket {
    PacketId id;
    FrameKey frame;
    std::variant<CloudFragment, RtpFragment> fragment;
    ByteCount ip_payload_bytes;
    std::vector<MediaSlice> source_slices; ///< 仅记录源内容。修复、协议头或完全基于计数的流量可为空。
    std::uint8_t requested_dscp; ///< 源端请求写入的 DSCP，合法范围 0–63。
};

/// @brief 发送端处理一次输入后的输出。当前时刻可发的包按顺序列出；wake_at 替换上次约定的唤醒。
struct SenderStep {
    std::vector<MediaPacket> ready;
    std::optional<SimTime> wake_at;
};

/// @brief VoBREE 对一个真实接收窗口的反馈。控制适配器据此计算收率、排队与确认缺失等量。
struct ArrivalSample { PacketId packet; SimTime received_at; };
/// @brief 原型 56 B 反向 IP 报告中的聚合估计。sequence 为本次会话递增的报告号；比例范围为 [0,1]。
struct CloudRateReport {
    std::uint32_t sequence;
    double target_mbps;
    double loss_fraction;
    double consecutive_loss_fraction;
};
/// @details 聚合反馈的 window_end 是接收端采样时刻。线上只传该时刻时，window_begin 等于 window_end。
/// 逐包观测模式保留 received；原型聚合模式使用 aggregate，received 为空。两个模式均须在报告到达后提交。
struct CloudFeedback {
    SimTime window_begin;
    SimTime window_end;
    std::vector<ArrivalSample> received;
    std::optional<CloudRateReport> aggregate = std::nullopt;
};

/// @brief 一个原型协商格式的 RTCP 反馈负载，由 WebRTC 适配器生成、解释并经返回链路传送。
struct WebRtcFeedback { std::vector<std::uint8_t> rtcp_payload; };

/// @brief VoBREE 的端侧决策端口。每次运行独占一个实例，仅在仿真事件线程依时序调用。
class IVoBreeSender {
public:
    virtual ~IVoBreeSender() = default;
    /// 新源帧依释放时刻投入。分包、修复预算与配速由对应的 VoBREE 实现维护。
    virtual Result<SenderStep> release(const PointCloudFrame& frame) = 0;
    /// 仅当返回反馈实际抵达发送端时调用，now 为该到达时刻。
    virtual Result<SenderStep> on_feedback(SimTime now, const CloudFeedback& feedback) = 0;
    /// 完成先前约定的配速或过期检查；无待办事件时可返回空结果集。
    virtual Result<SenderStep> on_timer(SimTime now) = 0;
};

/// @brief WebRTC 双目媒体的端侧决策端口。会话配置、归档内容和编解码依赖在构造实现时绑定。
class IWebRtcSender {
public:
    virtual ~IWebRtcSender() = default;
    /// 投入一个拼接 AU。实际采用的 RTP 分片、配速、RTX 和关联状态归会话适配器所有。
    virtual Result<SenderStep> release(const StereoAccessUnit& access_unit) = 0;
    /// 按到达发送端的仿真时刻接纳一条 RTCP 反馈。
    virtual Result<SenderStep> on_feedback(SimTime now, const WebRtcFeedback& feedback) = 0;
    /// 处理先前安排的定时器并给出下一次唤醒时刻。
    virtual Result<SenderStep> on_timer(SimTime now) = 0;
};

} // namespace sim
