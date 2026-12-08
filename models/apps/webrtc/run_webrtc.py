"""Run one frozen 4K side-by-side video scenario with the shared INET topology."""
import argparse
import configparser
import csv
import hashlib
import json
import math
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))


def checked_file(ref, base=ROOT):
    path = base / ref["path"]
    if hashlib.sha256(path.read_bytes()).hexdigest() != ref["sha256"]:
        raise ValueError(f"SHA-256 mismatch for {path}")
    return path


def load_profile(path):
    parser = configparser.ConfigParser(interpolation=None)
    parser.read(path, encoding="utf-8-sig")
    p = parser["webrtc"]
    fields = {"fragment_bytes", "pacing_mbps", "nack_grace_ns", "nack_check_ns", "nack_retry_ns",
              "max_nacks", "forward_estimate_ns", "display_period_ns", "pose_period_ns"}
    gcc = p.get("version") == "stereo-rtc-gcc-v1"
    if gcc:
        fields.update(("minimum_mbps","maximum_mbps","feedback_interval_ns"))
    if p.get("version") not in ("stereo-rtc-v1","stereo-rtc-gcc-v1") or set(p) != fields | {"version"}:
        raise ValueError("Expected [webrtc] version=stereo-rtc-v1 with the full endpoint profile")
    values = {k: (p.getfloat(k) if k.endswith("_mbps") else p.getint(k)) for k in fields}
    for k, value in values.items():
        if not math.isfinite(value) or value < 0:
            raise ValueError(f"Invalid endpoint parameter {k}")
    for k in ("fragment_bytes", "pacing_mbps", "nack_check_ns", "nack_retry_ns", "display_period_ns"):
        if values[k] == 0:
            raise ValueError(f"{k} must be positive")
    if values["fragment_bytes"] > 1412:
        raise ValueError("RTC fragment plus the simulator RTC/UDP/IPv4 headers exceeds MTU")
    if gcc and not (1<=values["minimum_mbps"]*1e6<=values["pacing_mbps"]*1e6
                    <=values["maximum_mbps"]*1e6<=2147483647 and values["feedback_interval_ns"]>0):
        raise ValueError("Invalid GCC rate bounds or feedback interval")
    return values


def codec_durations(stage, source_ids):
    if stage["mode"] == "fixed":
        return dict.fromkeys(source_ids, stage["duration_ns"])
    rows = stage["frames"]
    by_id = {r["source_frame_id"]: r["duration_ns"] for r in rows}
    if set(by_id) != set(source_ids) or len(by_id) != len(rows):
        raise ValueError("Per-AU codec service durations must cover each source ID exactly once")
    return by_id


def plan_rows(scenario, media, profile):
    if (media["business"] != "webrtc_stereo_downlink" or media["codec"] not in {"h264", "h265"}
            or media["track_count"] != 1 or media["layout"] != "side_by_side"
            or (media["encoded_width_px"], media["encoded_height_px"]) not in {(3840, 2160), (4096, 2160)}):
        raise ValueError("Expected a single H.264/H.265 side-by-side 4K access-unit trace")
    first, second = (media["eye_rects"][eye] for eye in media["eye_order"].split("_"))
    for rect in [first, second]:
        if (rect["x_px"] + rect["width_px"] > media["encoded_width_px"] or
                rect["y_px"] + rect["height_px"] > media["encoded_height_px"]):
            raise ValueError("Eye rectangle outside the canvas")
    if first["x_px"] + first["width_px"] > second["x_px"]:
        raise ValueError("Eye rectangles must be side-by-side in declared order")
    frames = sorted(media["frames"], key=lambda f: f["dts"])
    ids = [f["source_frame_id"] for f in frames]
    if len(set(ids)) != len(frames):
        raise ValueError("Source AU identifiers must be unique")
    timing = scenario["codec_timing"]
    enc, dec = (codec_durations(timing[stage], ids) for stage in ("encode", "decode"))
    if timing["decode_granularity"] != "frame":
        raise ValueError("Stereo AUs require one decode service per frame")
    frames = [f for f in frames if f["generated_ns"] < scenario["window"]["end_ns"]]
    if not frames:
        raise ValueError("No AU generated before the end of the observation window")
    encoder_free = 0
    release = {}
    for f in sorted(frames, key=lambda frame: frame["generated_ns"]):
        s = f["source_frame_id"]
        if f["hard_deadline_ns"] < f["generated_ns"]:
            raise ValueError("AU deadline precedes generation")
        if timing["release_rule"] == "use_recorded_release":
            if "release_ns" not in f or f["release_ns"] < f["generated_ns"]:
                raise ValueError("Recorded release is absent or precedes AU generation")
            release[s] = (-1, f["release_ns"])
        else:
            start = max(f["generated_ns"], encoder_free)
            encoder_free = start + enc[s]
            release[s] = (start, encoder_free)
    known_ids, base, rows = {}, 1, []
    for tx, f in enumerate(frames):
        s = f["source_frame_id"]
        refs = f["reference_ids"]
        if refs is not None and any(ref not in known_ids for ref in refs):
            raise ValueError(f"AU {s} refers to missing or future decode-order AU")
        count = (f["encoded_bytes"] + profile["fragment_bytes"] - 1) // profile["fragment_bytes"]
        if count > 65535 or base + count > 2**32:
            raise ValueError("Frame or session exceeds RTC wire sequence capacity")
        rows.append([s, f["generated_ns"], *release[s], f["hard_deadline_ns"], dec[s],
                     f["encoded_bytes"], f["pts"], int(f["random_access"]), base, count,
                     -1 if refs is None else len(refs), *[known_ids[ref] for ref in refs or []]])
        known_ids[s] = tx
        base += count
    return rows


def collect_events(out, run_id):
    # OMNeT++ event numbers give a common ordering for same-time operations on separate hosts.
    physical = {}
    with (out / "ppp-frames.csv").open(encoding="ascii", newline="") as stream:
        for row in csv.DictReader(stream):
            if row["node"] in {"sender", "receiver"} and row["event"] in {"tx", "rx"}:
                key = row["node"], row["event"], row["packet_id"]
                if key in physical:
                    raise ValueError(f"Duplicate endpoint PPP event {key}")
                physical[key] = int(row["time_ns"]), int(row["wire_bytes"])
    records = []
    for source in ("webrtc-tx.tsv", "webrtc-rx.tsv"):
        for line in (out / source).read_text().splitlines():
            t, number, kind, tx, source_id, direction, name, data = line.split("\t")
            details = json.loads(data)
            if kind in {"packet_sent", "packet_received"}:
                action = "tx" if kind == "packet_sent" else "rx"
                key = details["node"], action, name
                if key not in physical and action == "tx":
                    # Application offered a datagram that did not leave the access interface before stop.
                    continue
                stamp, size = physical[key]
                if size != details["wire_bytes"]:
                    raise ValueError(f"PPP length differs from the RTC/UDP/IPv4 count for {name}")
                t = stamp
            records.append((int(number), int(t), kind, int(tx), int(source_id), direction, name, details))
    records.sort(key=lambda row: (row[1], row[0]))
    with (out / "events.ndjson").open("w", encoding="utf-8", newline="\n") as stream:
        seq = 0
        for _, t, kind, tx, source_id, direction, name, details in records:
            if kind in {"gap_observed", "nack_requested"}:
                continue
            event = dict(schema_version="1.0", provenance="simulation", run_id=run_id, seq=seq,
                         sim_time_ns=t, business="webrtc_stereo_downlink", direction=direction,
                         event_type=kind, details=details)
            if tx >= 0:
                event.update(tx_frame_id=tx, source_frame_id=source_id)
            stream.write(json.dumps(event, separators=(",", ":")) + "\n")
            seq += 1


def run(scenario_path, out, run_id):
    from models.network.run import launch_spec
    from models.network.scenario import network_ini
    from runner.freeze import worker_base

    input_base = worker_base(scenario_path)

    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}",run_id):
        raise ValueError("Invalid run ID")
    scenario = json.loads(scenario_path.read_bytes())
    if scenario["business"] != "webrtc_stereo_downlink" or scenario["profile"] != "webrtc":
        raise ValueError("The stereo backend requires a WebRTC scenario")
    media = json.loads(checked_file(scenario["media_manifest"], input_base).read_bytes())
    if media.get("payload_mode","encoded_bytes") == "encoded_bytes":
        checked_file(media["media"], input_base)
    profile = load_profile(checked_file(scenario["endpoint_config"], input_base))
    rows = plan_rows(scenario, media, profile)
    out.mkdir(exist_ok=True, parents=True)
    plan = out / "webrtc-au-plan.tsv"
    plan.write_text("".join(" ".join(map(str,row))+"\n" for row in rows),encoding="ascii")
    window = scenario["window"]
    end = window["end_ns"] + window["follow_up_ns"]
    base = (ROOT / "configs/network/base.ini").as_posix()
    network = network_ini(scenario, base=input_base)
    network = network.splitlines() if isinstance(network, str) else list(network)
    network = [line for line in network if not line.startswith("sim-time-limit ")]
    lines = [f"include {base}", "", "[Config StereoRTC]", *network, f"sim-time-limit = {end+1}ns"]
    for host, other in [("receiver", "sender"), ("sender", "receiver")]:
        lines += [f"*.{host}.numApps = 1", f'*.{host}.app[0].typename = "webrtc.StereoRtcApp"',
                  f"*.{host}.app[0].mediaSender = {str(host=='receiver').lower()}",
                  f'*.{host}.app[0].peer = "{other}"']
    params = dict(videoCodec=json.dumps(media["codec"]), encodedWidth=media["encoded_width_px"],
                  plan=json.dumps(plan.as_posix(),ensure_ascii=False),
                  outputDir=json.dumps(out.as_posix(),ensure_ascii=False),
                  sessionEnd=f"{end}ns", sourceEnd=f"{window['end_ns']}ns",
                  highDscp=0 if scenario["comparison"]=="A_fifo" else scenario["network"]["high_dscp"],
                  fragmentBytes=profile["fragment_bytes"],pacingRate=f"{profile['pacing_mbps']}Mbps",
                  nackGrace=f"{profile['nack_grace_ns']}ns",nackCheck=f"{profile['nack_check_ns']}ns",
                  nackRetry=f"{profile['nack_retry_ns']}ns", maxNacks=profile["max_nacks"],
                  forwardEstimate=f"{profile['forward_estimate_ns']}ns",
                  displayPeriod=f"{profile['display_period_ns']}ns",posePeriod=f"{profile['pose_period_ns']}ns")
    if "minimum_mbps" in profile:
        params.update(gccEnabled="true",minimumRate=f"{profile['minimum_mbps']}Mbps",
                      maximumRate=f"{profile['maximum_mbps']}Mbps",feedbackInterval=f"{profile['feedback_interval_ns']}ns")
    for host in ("sender", "receiver"):
        lines.extend(f"*.{host}.app[0].{key} = {value}" for key,value in params.items())
    ini = out / "webrtc.ini"
    ini.write_text("\n".join(lines)+"\n", encoding="utf-8")
    argv, env = launch_spec(ini,out,"StereoRTC",run_id=run_id,window=window)
    subprocess.run(argv, cwd=out, env=env, check=True)
    collect_events(out, run_id)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scenario", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--run-id", required=True)
    args = parser.parse_args()
    run(args.scenario.resolve(), args.out.resolve(), args.run_id)
