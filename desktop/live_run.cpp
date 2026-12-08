#include "live_run.h"

#include <stdexcept>

namespace {

[[noreturn]] void failLive(const QString& message) {
    throw std::runtime_error(message.toUtf8().constData());
}

qint64 requiredNumber(const QJsonObject& row, const char* key) {
    const auto value = row[key].toInteger(-1);
    if (value < 0) failLive(QString("实时记录缺少有效的 %1").arg(QString::fromLatin1(key)));
    return value;
}

qint64 add(qint64 first, qint64 second) {
    if (first > std::numeric_limits<qint64>::max() - second)
        failLive("实时记录数值超出范围");
    return first + second;
}

} // namespace

LiveArchive LiveArchive::load(const QString& manifestFilename) {
    const auto manifest = readObject(manifestFilename);
    LiveArchive live;
    auto& a = live.data;
    a.id = manifest["run_id"].toString();
    a.business = manifest["business"].toString();
    a.scenario = manifest["scenario"].toObject();
    a.comparison = a.scenario["comparison"].toString();
    if (manifest["schema_version"] != "1.0" || a.id.isEmpty() ||
        (!a.cloud() && a.business != "webrtc_stereo_downlink") || a.scenario["business"] != a.business)
        failLive("实时输入清单的版本、运行编号或业务类型不符");

    const auto folder = QFileInfo(manifestFilename).absoluteDir();
    a.directory = folder.absolutePath();
    live.journal = folder.filePath("native/live.ndjson");
    live.networkJournal = folder.filePath("native/network-activity.ndjson");
    const auto window = a.scenario["window"].toObject();
    a.endNs = add(requiredNumber(window, "end_ns"), requiredNumber(window, "follow_up_ns"));
    const auto asset = a.loadMediaAssets(folder, manifest);
    if (asset["business"] != a.business)
        failLive("实时素材与场景业务类型不符");
    for (const auto& value : asset["frames"].toArray()) {
        const auto frame = value.toObject();
        const auto id = requiredNumber(frame, "source_frame_id");
        Source info;
        info.relativeDeadlineNs = requiredNumber(frame, "hard_deadline_ns") - requiredNumber(frame, "generated_ns");
        if (a.cloud()) {
            for (const auto& unitValue : frame["units"].toArray()) {
                const auto unit = unitValue.toObject();
                const auto group = requiredNumber(unit, "unit_id");
                const auto size = requiredNumber(unit, "length_bytes");
                if (info.unitBytes.contains(group) || size == 0)
                    failLive("实时点云素材的组大小或编号无效");
                info.totalBytes = add(info.totalBytes, size);
                info.unitBytes.insert(group, size);
            }
        } else {
            info.totalBytes = requiredNumber(frame, "encoded_bytes");
        }
        if (info.totalBytes == 0 || info.relativeDeadlineNs < 0 || live.media.contains(id))
            failLive("实时素材的帧大小、编号或截止无效");
        live.media.insert(id, std::move(info));
    }
    if (!a.cloud()) live.state.outcome = "initial_wait";
    return live;
}

bool LiveArchive::pollNetwork() {
    if (networkFailed) return false;
    try {
        return data.networkActivity.read(networkJournal, data.id, data.endNs, true);
    } catch (const std::exception&) {
        networkFailed = true;
        data.networkActivity = {};
        return true;
    }
}

bool LiveArchive::poll(qint64 throughNs) {
    QFile file(journal);
    if (!file.open(QIODevice::ReadOnly)) {
        if (offset == 0 && !file.exists()) return false;
        failLive("无法读取实时仿真事件  " + file.errorString());
    }
    if (offset > file.size() || !file.seek(offset))
        failLive("实时仿真日志被截断");

    constexpr qint64 maxRecordBytes = 1024 * 1024;
    bool changed = false;
    while (!file.atEnd()) {
        const auto line = file.readLine(maxRecordBytes + 1);
        if (!line.endsWith('\n')) {
            if (line.size() >= maxRecordBytes) failLive("单条实时事件过长");
            break;
        }
        const auto doc = QJsonDocument::fromJson(line);
        if (!doc.isObject()) failLive("实时事件 JSON 格式错误");
        const auto row = doc.object();
        const auto stamp = requiredNumber(row, "sim_time_ns");
        if (stamp > throughNs) break;
        if (stamp < clockNs || stamp > data.endNs) failLive("实时事件超出仿真时钟或发生时间倒退");
        consume(row, stamp);
        clockNs = stamp;
        offset = file.pos();
        changed = true;
    }
    return changed;
}

void LiveArchive::selectCloud(qint64 tx, const QJsonObject& row) {
    // Decoding and closes may complete out of order. The live view follows the
    // greatest receiver decision so a late older frame cannot rewind playback.
    if (tx < lastCloudDecision) return;
    lastCloudDecision = tx;
    state = {tx, row["source_frame_id"].toInteger(), "frame_closed", {}};
    const auto unitIds = row["unit_ids"].toArray();
    if (!unitIds.isEmpty()) state.outcome = "frame_delivered";
    for (const auto& value : unitIds) state.units.insert(value.toInteger());
}

void LiveArchive::selectStereo(const QJsonObject& details, qint64 stamp) {
    const auto outcome = details["outcome"].toString();
    if (outcome == "initial_wait") {
        if (state.tx >= 0) failLive("双目实时回放在呈现后回到了首帧等待");
    } else {
        const auto tx = requiredNumber(details, "displayed_tx_frame_id");
        const auto source = requiredNumber(details, "displayed_source_frame_id");
        const auto frame = frames.constFind(tx);
        if (frame == frames.cend() || (*frame)["source_frame_id"].toInteger(-1) != source)
            failLive("双目实时画面与源帧不符");
        const bool newFrame = outcome == "new" && !(*frame)["first_display_ns"].isDouble() &&
                              (*frame)["decode_ready_ns"].toInteger(-1) >= 0;
        const bool repeat = outcome == "repeat" && tx == state.tx && source == state.source;
        if (!newFrame && !repeat) failLive("双目实时显示顺序无效");
        if (newFrame) frames[tx]["first_display_ns"] = stamp;
        state = {tx, source, outcome, {}};
    }
    data.marks.append({stamp, outcome});
}

void LiveArchive::consume(const QJsonObject& event, qint64 stamp) {
    const auto kind = event["event_type"].toString();
    if (!event["details"].isObject()) failLive("实时事件缺少详情");
    const auto details = event["details"].toObject();
    if (kind == "display_slot" && !data.cloud()) {
        selectStereo(details, stamp);
        return;
    }

    const auto tx = requiredNumber(event, "tx_frame_id");
    const auto sourceId = requiredNumber(event, "source_frame_id");
    const auto source = media.constFind(sourceId);
    if (source == media.cend()) failLive("实时事件的源帧未在冻结素材中声明");
    if (kind == "frame_generated") {
        if (frames.contains(tx)) failLive("实时事件重复生成了同一发送帧");
        frames.insert(tx, {{"tx_frame_id", tx}, {"source_frame_id", sourceId},
            {"generated_ns", stamp}, {"hard_deadline_ns", add(stamp, source->relativeDeadlineNs)},
            {"first_source_sent_ns", QJsonValue::Null}, {"delivered_ns", QJsonValue::Null},
            {"mode", QJsonValue::Null}, {"total_source_bytes", source->totalBytes}, {"source_bytes", 0}});
        if (data.cloud() && state.tx < 0) state = {tx, sourceId, kind, {}};
        return;
    }

    const auto it = frames.find(tx);
    if (it == frames.end() || (*it)["source_frame_id"].toInteger(-1) != sourceId)
        failLive("实时事件与已生成帧的编号不符");
    auto& row = *it;
    if (kind == "frame_released") {
        if (row.contains("release_ns")) failLive("实时帧重复释放");
        row["release_ns"] = stamp;
    } else if (kind == "first_source_sent") {
        if (!row["release_ns"].isDouble() || row["first_source_sent_ns"].isDouble())
            failLive("实时帧首个源包的发送顺序无效");
        row["first_source_sent_ns"] = stamp;
    } else if (kind == "frame_delivered") {
        const auto delivered = requiredNumber(details, "source_bytes");
        const auto mode = details["mode"].toString();
        if (!row["first_source_sent_ns"].isDouble() || row["delivered_ns"].isDouble() ||
            row.contains("frame_closed_ns") || delivered <= 0 || delivered > source->totalBytes ||
            (mode != "complete" && (mode != "partial" || !data.cloud())) ||
            (mode == "complete") != (delivered == source->totalBytes))
            failLive("实时交付的顺序、模式或字节数无效");
        if (data.cloud()) {
            const auto ids = details["unit_ids"].toArray();
            QSet<qint64> distinct;
            qint64 bytes = 0;
            for (const auto& id : ids) {
                const auto group = id.toInteger(-1);
                if (!source->unitBytes.contains(group) || distinct.contains(group))
                    failLive("实时点云交付的恢复组不存在或重复");
                distinct.insert(group);
                bytes = add(bytes, source->unitBytes.value(group));
            }
            if (bytes != delivered) failLive("实时点云恢复组与交付字节不符");
            row["unit_ids"] = ids;
            data.marks.append({stamp, mode});
        }
        row["delivered_ns"] = stamp;
        row["source_bytes"] = delivered;
        row["mode"] = mode;
    } else if (kind == "frame_closed") {
        if (row.contains("frame_closed_ns") || !details["delivered"].isBool() ||
            details["delivered"].toBool() != row["delivered_ns"].isDouble())
            failLive("实时帧关闭状态与交付状态不符");
        row["frame_closed_ns"] = stamp;
        row["close_reason"] = details["reason"];
        data.frames.append(row);
        if (data.cloud() && row["delivered_ns"].isNull()) selectCloud(tx, row);
    } else if (kind == "decode_ready") {
        if (!row["delivered_ns"].isDouble() || row["decode_ready_ns"].isDouble())
            failLive("实时解码完成事件与交付状态不符");
        row["decode_ready_ns"] = stamp;
        if (data.cloud()) selectCloud(tx, row);
    } else {
        failLive("实时事件类型无效  " + kind);
    }
}
