"""Reconstruct receiver results from app events and the actual bottleneck queue trace."""
import csv
import json
from collections import defaultdict
from contextlib import nullcontext
from pathlib import Path

from runner.environments import CATALOG
from runner.store import read_json, seal, validate_schema, write_rows

MEDIA = {"source", "metadata", "repair", "retransmission"}
PLAYBACK_EVENTS = {"frame_generated", "frame_delivered", "frame_closed", "unit_recovered", "display_slot"}


def network_condition(scenario):
    """Describe the applied network even when its service table overrides the source scenario."""
    net = scenario["network"]
    trace_hash = net["impairments"].get("trace", {}).get("sha256")
    reference = None
    if trace_hash:
        reference = next((row["id"] for row in read_json(CATALOG)["entries"]
                          if row["trace_sha256"] == trace_hash), None)
    background = net["background"]
    condition = {"paper_environment": reference, "path_offset_ms": scenario.get("path_offset_ms", 0),
                 "media_direction": net["bottleneck_direction"], "background_mode": background["mode"]}
    if background["mode"] == "constant":
        condition["background_mbps"] = background["offered_mbps"]
    return condition


def measure(total, count):
    return {"value": total / count if count else None, "sample_count": count}


def ip_mbps(byte_count, duration_ns):
    if duration_ns <= 0:
        raise ValueError("统计窗必须具有正时长")
    return byte_count * 8000 / duration_ns


def delivery_jitter(frames, start, end):
    """Absolute inter-delivery error in ms, attributed to the later delivery in each pair."""
    ordered = sorted((f for f in frames if f["delivered_ns"] is not None), key=lambda f: f["delivered_ns"])
    total, count = 0, 0
    for prev, cur in zip(ordered, ordered[1:]):
        if start <= cur["delivered_ns"] < end:
            arrival_gap = cur["delivered_ns"] - prev["delivered_ns"]
            source_gap = cur["generated_ns"] - prev["generated_ns"]
            total += abs(arrival_gap - source_gap)
            count += 1
    return measure(total / 1e6, count)


def cloud_regions(frames, media_frames, mapping, start, end, follow_up):
    """Equal weight per source frame with visible points; count unavailable frames as zero."""
    keys = {"critical":"critical_points", "ordinary":"ordinary_points"}
    fractions = {k: [] for k in keys}
    if mapping is not None:
        index = {f["source_frame_id"]:f["units"] for f in mapping["frames"]}
        if len(index) != len(mapping["frames"]) or set(index) != set(media_frames):
            raise ValueError("区域掩膜的源帧集合与媒体不符")
        for f in frames:
            if not start <= f["generated_ns"] < end:
                continue
            if f["hard_deadline_ns"] > end + follow_up:
                raise ValueError("点云随访长度不足")
            sid = f["source_frame_id"]
            mask = {u["unit_id"]:u for u in index[sid]}
            if len(mask) != len(index[sid]) or set(mask) != {u["unit_id"] for u in media_frames[sid]["units"]}:
                raise ValueError(f"点云区域与独立单元不匹配 {sid}")
            handed_off = f["delivered_ns"] is not None and f["delivered_ns"] <= f["hard_deadline_ns"]
            for name, field in keys.items():
                counts = {idx:u[field] for idx,u in mask.items()}
                if any(type(n) is not int or n < 0 for n in counts.values()):
                    raise ValueError("区域点数必须为非负整数")
                total = sum(counts.values())
                if total:
                    recovered = sum(counts[idx] for idx in f["unit_ids"]) if handed_off else 0
                    fractions[name].append(100 * recovered / total)
    return {name+"_on_time_recovery_pct":measure(sum(values),len(values)) for name,values in fractions.items()}


def queue_statistics(path, run_id, business, start, end):
    """Aggregate byte counters separately for each queue and traffic class, including carry-in."""
    groups = {}
    previous = -1
    with Path(path).open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        required = {"time_ns","direction","node","interface","event","queue_class","traffic","wire_bytes","wait_ns"}
        if not required.issubset(reader.fieldnames or []):
            raise ValueError("核心队列缺少列")
        for event in reader:
            t = int(event["time_ns"])
            if t < previous:
                raise ValueError("队列事件时序倒置")
            previous = t
            if t >= end:
                break
            labels = ("direction","node","interface","queue_class","traffic")
            key = tuple(event[name] for name in labels)
            if key not in groups:
                groups[key] = dict(schema_version="1.0", provenance="simulation", run_id=run_id,
                                   business=business, window={"start_ns": start, "end_ns": end},
                                   **dict(zip(labels, key)), offered_wire_bytes=0, admitted_wire_bytes=0,
                                   admission_drop_wire_bytes=0, dequeued_wire_bytes=0,
                                   start_occupancy_wire_bytes=0, end_occupancy_wire_bytes=0,
                                   wait_sum=0, wait_count=0)
            row = groups[key]
            size = int(event["wire_bytes"])
            action = event["event"]
            if size <= 0 or action not in {"enqueue","dequeue","drop"}:
                raise ValueError("未知队列动作或非法分组长度")
            delta = {"enqueue": size, "dequeue": -size, "drop": 0}[action]
            row["end_occupancy_wire_bytes"] += delta
            if row["end_occupancy_wire_bytes"] < 0:
                raise ValueError(f"出队字节超过入队字节 {key}")
            if t < start:
                row["start_occupancy_wire_bytes"] += delta
                continue
            if action in ("enqueue","drop"):
                row["offered_wire_bytes"] += size
            if action == "enqueue":
                row["admitted_wire_bytes"] += size
            elif action == "dequeue":
                row["dequeued_wire_bytes"] += size
                row["wait_sum"] += int(event["wait_ns"])
                row["wait_count"] += 1
            else:
                row["admission_drop_wire_bytes"] += size
    for row in groups.values():
        row["mean_wait_ms"] = measure(row.pop("wait_sum") / 1e6, row.pop("wait_count"))
    return list(groups.values())


def compact_queue_statistics(path, run_id, business, start, end):
    labels = ("direction", "node", "interface", "queue_class", "traffic")
    with Path(path).open(encoding="ascii", newline="") as stream:
        records = []
        for raw in csv.DictReader(stream):
            row = {key: raw.pop(key) for key in labels}
            counters = {key: int(value) for key, value in raw.items()}
            wait = measure(counters.pop("wait_sum_ns") / 1e6, counters.pop("wait_count"))
            records.append(dict(schema_version="1.0", provenance="simulation", run_id=run_id,
                                business=business, window={"start_ns": start, "end_ns": end},
                                **row, **counters, mean_wait_ms=wait))
        return records


def summarize_native(directory, scenario, media, run_id, queue_path, *, on_progress=None, compact=False):
    """Read the actual run once. Only source-frame identity and deadlines are taken from the input."""
    start, end, tail = (scenario["window"][n] for n in ("start_ns","end_ns","follow_up_ns"))
    if end <= start:
        raise ValueError("统计窗必须具有正时长")
    business = scenario["business"]
    cloud = business == "vobree_uplink"
    direction = "uplink" if cloud else "downlink"
    media_frames = {f["source_frame_id"]: f for f in media["frames"]}
    info = dict(schema_version="1.0", provenance="simulation", run_id=run_id, business=business)
    delivered_bytes, received_bytes, previous_time, previous_seq = 0, 0, -1, -1
    rows, closed, recovered = {}, set(), defaultdict(set)
    slots, previous_display, shown = [], None, set()
    source_events = directory / ("native/events.ndjson" if compact else "events.ndjson")
    playback = (directory/"events.ndjson").open("w", encoding="utf-8", newline="\n") if compact else nullcontext()
    with playback as retained, source_events.open(encoding="utf-8-sig") as stream:
        for line_number, line in enumerate(stream, 1):
            event = json.loads(line)
            if on_progress and line_number % 512 == 1:
                on_progress()
            validate_schema("event", event)
            t, seq, kind = event["sim_time_ns"], event["seq"], event["event_type"]
            if any(event[k] != v for k,v in info.items()) or t < previous_time or seq <= previous_seq:
                raise ValueError(f"事件来源或顺序错误，行 {line_number}")
            previous_time, previous_seq = t, seq
            details, tx = event["details"], event.get("tx_frame_id")
            if retained and kind in PLAYBACK_EVENTS:
                retained.write(line)
            if kind == "frame_generated":
                if tx in rows:
                    raise ValueError(f"重复投放编号 {tx}")
                src = media_frames[event["source_frame_id"]]
                total = sum(u["length_bytes"] for u in src["units"]) if cloud else src["encoded_bytes"]
                deadline = t + src["hard_deadline_ns"] - src["generated_ns"]
                row = dict(info, tx_frame_id=tx, source_frame_id=src["source_frame_id"], generated_ns=t,
                           release_ns=None, hard_deadline_ns=deadline, first_source_sent_ns=None,
                           frame_closed_ns=None, close_reason=None, delivered_ns=None, mode=None,
                           total_source_bytes=total, source_bytes=0)
                row.update({"unit_ids": []} if cloud else {"decode_ready_ns": None,"first_display_ns": None})
                rows[tx] = row
            elif kind == "display_slot":
                outcome = details["outcome"]
                if outcome != "initial_wait":
                    display = details["displayed_tx_frame_id"]
                    row = rows[display]
                    if details["displayed_source_frame_id"] != row["source_frame_id"]:
                        raise ValueError("显示帧与源帧不匹配")
                    if outcome == "new":
                        if display in shown or row["decode_ready_ns"] is None or row["decode_ready_ns"] > t:
                            raise ValueError("新帧重复显示或尚未就绪")
                        row["first_display_ns"] = t
                        shown.add(display)
                    elif previous_display != display:
                        raise ValueError("重复显示与上次画面不同")
                    previous_display = display
                elif previous_display is not None:
                    raise ValueError("已呈现后又进入首帧等待")
                slots.append((t, outcome))
            elif kind == "packet_received":
                if event["direction"] == direction and details["role"] in MEDIA and start <= t < end:
                    received_bytes += details["ip_bytes"]
                if compact and cloud and event["direction"] == direction and details["role"] in MEDIA and t <= end + tail:
                    row = rows[tx]
                    if row["source_frame_id"] != event["source_frame_id"]:
                        raise ValueError(f"接收分组与归档源帧关联不一致 {tx}")
                    arrival = row.setdefault("arrivals", {"first_ns": t, "before_close_ns": None,
                                                          "last_ns": t, "after_close_count": 0})
                    arrival["last_ns"] = t
                    if tx in closed:
                        arrival["after_close_count"] += 1
                    else:
                        arrival["before_close_ns"] = t
            elif tx is not None and kind in {"frame_released","packet_sent","frame_closed","unit_recovered","frame_delivered","decode_ready"}:
                row = rows[tx]
                if row["source_frame_id"] != event["source_frame_id"]:
                    raise ValueError(f"源帧关联错误 {tx}")
                if kind == "frame_released":
                    if row["release_ns"] is not None:
                        raise ValueError(f"重复释放 {tx}")
                    row["release_ns"] = t
                elif kind == "packet_sent" and details["role"] == "source" and row["first_source_sent_ns"] is None:
                    row["first_source_sent_ns"] = t
                elif kind == "unit_recovered":
                    recovered[tx].add(details["unit_id"])
                elif kind == "frame_closed":
                    if tx in closed or details["delivered"] != (row["delivered_ns"] is not None):
                        raise ValueError(f"帧关闭与交付不一致 {tx}")
                    row.update(frame_closed_ns=t, close_reason=details["reason"])
                    closed.add(tx)
                elif kind == "frame_delivered":
                    size = details["source_bytes"]
                    if tx in closed or row["delivered_ns"] is not None or row["first_source_sent_ns"] is None:
                        raise ValueError(f"交付时序错误 {tx}")
                    if size > row["total_source_bytes"] or (details["mode"] == "complete") != (size == row["total_source_bytes"]):
                        raise ValueError(f"交付字节与完整性不一致 {tx}")
                    if cloud:
                        units = set(details["unit_ids"])
                        source = media_frames[row["source_frame_id"]]
                        expected = sum(u["length_bytes"] for u in source["units"] if u["unit_id"] in units)
                        if not units <= recovered[tx] or expected != size:
                            raise ValueError(f"交付单元与恢复记录不符 {tx}")
                        row["unit_ids"] = sorted(units)
                    row.update(delivered_ns=t, source_bytes=size, mode=details["mode"])
                    if start <= t < end and t <= row["hard_deadline_ns"]:
                        delivered_bytes += size
                elif kind == "decode_ready" and not cloud:
                    row["decode_ready_ns"] = t
    if not rows or closed != set(rows) or any(f["release_ns"] is None for f in rows.values()):
        raise ValueError("缺少生成、释放或关闭证据")
    frames = list(rows.values())
    stats = dict(info, scenario_id=scenario["scenario_id"], comparison=scenario["comparison"],
                 network_condition=network_condition(scenario),
                 window={"start_ns":start,"end_ns":end}, follow_up_ns=tail,
                 receiver_ip_throughput_mbps=ip_mbps(received_bytes, end-start),
                 on_time_source_goodput_mbps=ip_mbps(delivered_bytes, end-start),
                 mean_frame_jitter_ms=delivery_jitter(frames, start, end))
    if cloud:
        mapping = read_json(directory/"regions.json") if "region_map" in media else None
        stats["point_cloud"] = cloud_regions(frames, media_frames, mapping, start, end, tail)
    else:
        eligible = [f for f in frames if start <= f["generated_ns"] < end]
        if any(f["hard_deadline_ns"] > end + tail for f in eligible):
            raise ValueError("随访长度不足以计算双目按期率")
        timely = sum(f["first_display_ns"] is not None and f["first_display_ns"] <= f["hard_deadline_ns"] for f in eligible)
        new = sum(t is not None and start <= t < end for t in (f["first_display_ns"] for f in frames))
        repeated = sum(max(0,min(next_time,end)-max(t,start)) for (t,state),(next_time,_) in
                       zip(slots, slots[1:]+[(end,"end")]) if state=="repeat")
        stats["stereo_video"] = {"on_time_new_display_pct": measure(timely*100,len(eligible)),
                                 "new_display_fps":new*1e9/(end-start), "repeat_duration_ms":repeated/1e6}
    aggregate = compact_queue_statistics if compact else queue_statistics
    queues = aggregate(queue_path, run_id, business, start, end)
    write_rows(directory/"frames.ndjson", frames, "frame-record")
    write_rows(directory/"queue-stats.ndjson", queues, "queue-stats")
    seal(directory/"summary.json", stats, "summary")
    return stats
