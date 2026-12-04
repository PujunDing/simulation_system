"""Audit VoBREE receiver waiting from a completed result.json. All timestamps are simulation ns."""
import argparse
import csv
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from runner.run import inspect
from runner.store import read_json, sha256, write_json

# models/apps/vobree/Receiver.h: RxGroup::ready and fecServiceMs.
FEC_SERVICE_NS = 2_000_000
ROLES = ("metadata", "source", "repair")
BYTE_METRICS = ("delivered_by_hard", "recovered_by_hard", "delivered_final",
                "wait_to_hard_replay", "wait_to_observation_end_replay")
PACKET_METRICS = ("media_sent", "media_received", "received_after_close", "received_after_hard",
                  "source_symbols_expected", "distinct_source_symbols_sent")


def percentages(values, total):
    return {k: v * 100 / total if total and v is not None else None for k, v in values.items()}


def ready_times(units, arrivals):
    """Reconstruct independent MDS groups from recorded packet arrivals, ignoring early closure."""
    symbols = defaultdict(dict)
    meta = None
    for event in arrivals:
        d, t = event["details"], event["sim_time_ns"]
        if d["role"] == "metadata":
            meta = t if meta is None else min(t, meta)
        else:
            bucket = symbols[d["unit_id"]]
            i = d["symbol_index"]
            bucket[i] = min(bucket.get(i, t), t)
    ready = {}
    if meta is not None:
        for unit in units:
            uid, k = unit["unit_id"], unit["source_symbols"]
            times = symbols[uid]
            if len(times) < k:
                continue
            rank_at = sorted(times.values())[k-1]
            at = max(meta, rank_at) + FEC_SERVICE_NS
            if all(i in times for i in range(k)):
                at = min(at, max(meta, max(times[i] for i in range(k))))
            ready[uid] = at
    return ready


def audit_frame(frame, units, events, stop_ns, region=None):
    hard = frame["hard_deadline_ns"]
    sizes = {u["unit_id"]: u["length_bytes"] for u in units}
    total = sum(sizes.values())
    by_type = defaultdict(list)
    for event in events:
        by_type[event["event_type"]].append(event)
    sent, arrivals = (by_type[k] for k in ("packet_sent", "packet_received"))
    closed, delivered = (by_type[k] for k in ("frame_closed", "frame_delivered"))
    if len(closed) > 1 or len(delivered) > 1:
        raise ValueError("Multiple close or delivery events for a single frame")
    close = closed[0] if closed else None
    close_ns = close["sim_time_ns"] if close else None
    handoff = delivered[0] if delivered else None
    handoff_ns = handoff["sim_time_ns"] if handoff else None
    ids = set(handoff["details"]["unit_ids"]) if handoff else set()
    actual = sum(sizes[i] for i in ids)
    if ((close_ns, handoff_ns, actual, total, ids) !=
            (frame["frame_closed_ns"], frame["delivered_ns"], frame["source_bytes"],
             frame["total_source_bytes"], set(frame["unit_ids"]))):
        raise ValueError(f"Frame ledger mismatch for {frame['tx_frame_id']}")
    recovered = {}
    recovery_methods = Counter()
    for e in by_type["unit_recovered"]:
        d = e["details"]
        uid = d["unit_id"]
        if uid in recovered or sizes[uid] != d["source_bytes"]:
            raise ValueError(f"Invalid recovery event for unit {uid}")
        recovered[uid] = e["sim_time_ns"]
        recovery_methods[d["method"]] += sizes[uid]
    if handoff and (set(recovered) != ids or handoff["details"]["source_bytes"] != actual):
        raise ValueError(f"Recovery and delivery evidence disagree for frame {frame['tx_frame_id']}")
    ready = ready_times(units, arrivals)
    selected = {"delivered_by_hard": ids if handoff_ns is not None and handoff_ns <= hard else set(),
                "recovered_by_hard": {i for i, t in recovered.items() if t <= hard},
                "delivered_final": ids,
                "wait_to_hard_replay": {i for i, t in ready.items() if t <= hard} if stop_ns >= hard else None,
                "wait_to_observation_end_replay": {i for i, t in ready.items() if t <= stop_ns}}
    def count_by_unit(weights):
        return {k: sum(weights[i] for i in group) if group is not None else None
                for k, group in selected.items()}
    values = count_by_unit(sizes)
    report = {k: frame[k] for k in ("tx_frame_id", "source_frame_id", "generated_ns", "release_ns",
                                     "hard_deadline_ns", "frame_closed_ns", "close_reason", "delivered_ns")}
    for label, packets in (("sent", sent), ("received", arrivals)):
        for prefix in ("", "source_"):
            times = [e["sim_time_ns"] for e in packets if not prefix or e["details"]["role"] == "source"]
            report[f"first_{prefix}{label}_ns"] = min(times, default=None)
            report[f"last_{prefix}{label}_ns"] = max(times, default=None)
    report.update(total_source_bytes=total, media_sent=len(sent), media_received=len(arrivals),
                  hard_minus_close_ns=hard-close_ns if close_ns is not None else None,
                  source_symbols_expected=sum(u["source_symbols"] for u in units),
                  distinct_source_symbols_sent=len({(d["unit_id"], d["symbol_index"])
                          for d in (e["details"] for e in sent) if d["role"] == "source"}),
                  received_after_close=(sum((e["sim_time_ns"], e["seq"]) > (close_ns, close["seq"])
                                          for e in arrivals) if close else None),
                  received_after_hard=sum(e["sim_time_ns"] > hard for e in arrivals),
                  recovered_bytes_by_method=dict(recovery_methods), bytes=values, percent=percentages(values,total))
    if region is not None:
        report["regions"] = {}
        for name in ("critical","ordinary"):
            weights = {u["unit_id"]: u[name + "_points"] for u in region}
            if weights.keys() != sizes.keys():
                raise ValueError(f"Region map disagrees with source units for frame {frame['tx_frame_id']}")
            n = sum(weights.values())
            counts = count_by_unit(weights)
            report["regions"][name] = {"total_points": n, "points": counts, "percent": percentages(counts,n)}
    return report


def rows(path):
    with path.open(encoding="utf-8-sig") as stream:
        for line in stream:
            yield json.loads(line)


def packet_losses(path, packet_map, queue):
    losses = defaultdict(Counter)
    with path.open(encoding="utf-8-sig", newline="") as stream:
        for r in csv.DictReader(stream):
            if queue:
                if (r["event"],r["direction"]) != ("drop","uplink"):
                    continue
            elif r["event"] != "rx_error":
                continue
            prefix, sep, number = r["packet_id"].rpartition("-")
            if prefix not in ("high_media", "ordinary_media") or not sep:
                continue
            fid, role = packet_map[int(number)]
            losses[fid][role + "_packets"] += 1
            losses[fid]["media_packets"] += 1
            losses[fid]["wire_bytes"] += int(r["wire_bytes"])
    return losses


def total_or_none(values):
    values = list(values)
    return sum(values) if all(x is not None for x in values) else None


def audit(index_path):
    index_path = Path(index_path).resolve()
    index = inspect(index_path)
    if index["status"] != "completed" or index["business"] != "vobree_uplink":
        raise ValueError(f"Expected a completed VoBREE archive: {index_path}")
    refs = index["artifacts"]
    def path(name):
        return index_path.parent / refs[name]["path"]
    window = read_json(path("scenario_snapshot"))["window"]
    stop_ns = window["end_ns"] + window["follow_up_ns"]
    manifest = {f["source_frame_id"]: f for f in read_json(path("media_manifest"))["frames"]}
    regions = ({f["source_frame_id"]: f["units"] for f in read_json(path("region_map"))["frames"]}
               if "region_map" in refs else None)
    groups, packets = defaultdict(list), {}
    for e in rows(path("events")):
        if e["direction"] != "uplink" or "tx_frame_id" not in e:
            continue
        fid = e["tx_frame_id"]
        if e["event_type"] in ("packet_sent", "packet_received") and e["details"]["role"] not in ROLES:
            continue
        groups[fid].append(e)
        if e["event_type"] == "packet_sent":
            d = e["details"]
            if d["packet_id"] in packets:
                raise ValueError(f"Duplicate sending packet_id {d['packet_id']}")
            packets[d["packet_id"]] = (fid, d["role"])
    ledgers = {label: packet_losses(path(name), packets, queue) if name in refs else None
               for label, name, queue in (("core_queue_drops","network_queue",True),
                                          ("link_rx_errors","link_frames",False))}
    frames = []
    for f in rows(path("frames")):
        fid = f["tx_frame_id"]
        source = manifest[f["source_frame_id"]]
        if f["hard_deadline_ns"] != f["generated_ns"] + source["hard_deadline_ns"] - source["generated_ns"]:
            raise ValueError(f"Original hard deadline disagrees with manifest for frame {fid}")
        report = audit_frame(f, source["units"], groups[fid], stop_ns,
                             regions[f["source_frame_id"]] if regions is not None else None)
        for label, losses in ledgers.items():
            keys = ("media_packets","wire_bytes", "metadata_packets","source_packets","repair_packets")
            report[label] = {k: losses[fid][k] for k in keys} if losses is not None else None
        frames.append(report)
    total = sum(f["total_source_bytes"] for f in frames)
    values = {k: total_or_none(f["bytes"][k] for f in frames) for k in BYTE_METRICS}
    summary = {k: total_or_none(f[k] for f in frames) for k in PACKET_METRICS}
    summary.update(total_source_bytes=total, bytes=values, percent=percentages(values, total))
    if regions is not None:
        summary["region_mean_frame_percent"] = {}
        for name in ("critical","ordinary"):
            cohort = [f["regions"][name] for f in frames
                      if window["start_ns"] <= f["generated_ns"] < window["end_ns"]
                      and f["regions"][name]["total_points"] > 0]
            means = {}
            for k in BYTE_METRICS:
                summed = total_or_none(f["percent"][k] for f in cohort)
                means[k] = summed / len(cohort) if cohort and summed is not None else None
            summary["region_mean_frame_percent"][name] = {"frame_count": len(cohort), "percent": means}
    for label, losses in ledgers.items():
        summary[label] = ({k: sum(f[label][k] for f in frames) for k in frames[0][label]}
                          if losses is not None and frames else None)
    names = ("media_manifest", "scenario_snapshot", "events", "frames", "network_queue", "link_frames", "region_map")
    return dict(run_id=index["run_id"], scenario_id=index["scenario_id"], index_sha256=sha256(index_path),
                inputs={k: refs[k] for k in names if k in refs}, observation_end_ns=stop_ns,
                summary=summary, frames=frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("index", type=Path, nargs="+")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.output and any(args.output.resolve().is_relative_to(p.resolve().parent) for p in args.index):
        parser.error("Audit output must be outside all source archives")
    result = {"time_unit": "ns", "byte_denominator": "All original source bytes for all archived frames",
              "delivered_by_hard": "Actual frame_delivered by original inclusive deadline",
              "recovered_by_hard": "Actual unit_recovered events through original inclusive deadline",
              "delivered_final": "Actual unique unit source bytes at frame_delivered through observation end",
              "replay": "Same recorded arrivals and metadata, no early close or sender adaptation; distinct systematic "
                        "symbols or MDS rank k plus FEC service. A deadline beyond observation is null.",
              "regions": "Visible point counts per region, averaged equally across frames generated in the "
                         "observation window with a nonempty region; separate from byte-weighted totals.",
              "fec_service_ns": FEC_SERVICE_NS, "runs": [audit(p) for p in args.index]}
    if args.output:
        write_json(args.output, result)
    else:
        print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
