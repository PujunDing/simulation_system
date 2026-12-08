"""Run and audit a single transport experiment. Launch also serves the Qt front end."""
import argparse
import json
import os
import re
import shutil
import signal
import hashlib
import subprocess
import sys
from datetime import datetime
from pathlib import Path
from uuid import uuid4

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from analysis.metrics import summarize_native
from models.network.scenario import check_paper_window
from runner.environments import apply_paper_environment
from runner.freeze import freeze_worker_inputs, verify_worker_inputs, worker_base
from runner.store import checked_path, file_ref, read_json, seal, validate_schema, write_json

BACKEND = {"vobree_uplink": ("vobree", "point-cloud"), "webrtc_stereo_downlink": ("webrtc", "stereo-video")}
COMPARISONS = ("A_fifo","B_marked_fifo","C_marked_wrr")


def run_directory(run_id):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,95}",run_id):
        raise ValueError("运行编号只允许英文字母、数字、下划线和连字符")
    return ROOT/"runs"/run_id


def note(folder, state, message="", *, phase=None):
    record = {"run_id": folder.name, "state": state, "detail": message}
    if phase is not None:
        record["phase"] = phase
    write_json(folder/"status.json", record)
    print(json.dumps(record, ensure_ascii=False), flush=True)


def adjusted_scenario(raw, comparison, wait_mode=None, receive_grace_ms=None, wait_cost_per_ms=None):
    scenario = json.loads(json.dumps(raw))
    validate_schema("scenario", scenario)
    if comparison is not None:
        scenario["comparison"] = comparison
        net = scenario["network"]
        if comparison == "C_marked_wrr":
            net.setdefault("wrr_weights", {"high":3,"ordinary":1})
        else:
            net.pop("wrr_weights", None)
    if wait_mode is not None or receive_grace_ms is not None or wait_cost_per_ms is not None:
        current = scenario.get("receiver_wait", {"mode": "adaptive", "extra_ns": 0})
        mode = wait_mode or current["mode"]
        extra = current["extra_ns"] if mode == current["mode"] else 0
        if receive_grace_ms is not None:
            extra = receive_grace_ms * 1_000_000
        scenario["receiver_wait"] = {"mode": mode, "extra_ns": extra}
        if wait_cost_per_ms is not None:
            scenario["receiver_wait"]["cost_per_ms"] = wait_cost_per_ms
        elif mode in ("adaptive", "adaptive_low", "adaptive_probe") and "cost_per_ms" in current:
            scenario["receiver_wait"]["cost_per_ms"] = current["cost_per_ms"]
        if mode == "adaptive_low" and "min_collection_ns" in current:
            scenario["receiver_wait"]["min_collection_ns"] = current["min_collection_ns"]
    validate_schema("scenario", scenario)
    return scenario


def cover_receiver_follow_up(scenario, media):
    """Retain all receiver decisions and decode completions without extending the measurement window."""
    grace = scenario.get("receiver_wait", {}).get("extra_ns", 0)
    if not grace:
        return
    window = scenario["window"]
    decode = scenario["codec_timing"]["decode"]
    costs = {v["source_frame_id"]: v["duration_ns"] for v in decode.get("frames", [])}
    required_end = window["end_ns"]
    for frame in media["frames"]:
        if frame["generated_ns"] < window["end_ns"]:
            cost = costs[frame["source_frame_id"]] if decode["mode"] == "by_source_frame" else decode["duration_ns"]
            required_end = max(required_end, frame["hard_deadline_ns"] + grace + cost)
    window["follow_up_ns"] = max(window["follow_up_ns"], required_end - window["end_ns"])


def check_stereo_preview(index, media):
    """Verify the association between the eye images, the input encoding and its frame identifiers."""
    if index["asset_id"] != media["asset_id"]:
        raise ValueError("双目预览与本场素材标识不符")
    if index["provenance"] == "illustrative_stereo_render":
        return
    if index["provenance"] != "decoded_stereo_video":
        raise ValueError("未知的双目预览来源")
    stream_digest = media.get("media", {}).get("sha256")
    if not stream_digest or index.get("encoded_video_sha256") != stream_digest:
        raise ValueError("双目预览与输入码流散列不符")
    preview_ids = [frame["source_frame_id"] for frame in index["frames"]]
    media_ids = {frame["source_frame_id"] for frame in media["frames"]}
    if len(preview_ids) != len(media_ids) or set(preview_ids) != media_ids:
        raise ValueError("双目预览与输入码流的帧编号不符")


def point_preview_chunks(index):
    """Yield unique references relative to the preview index, confined to its chunk directory."""
    seen = {}
    for frame in index["frames"]:
        if "points_ref" not in frame:
            continue
        ref = frame["points_ref"]
        if "points" in frame or not isinstance(ref, dict):
            raise ValueError("无效的点云预览分片引用")
        name, digest = ref.get("path"), ref.get("sha256")
        if not isinstance(name, str) or not name.startswith("point-previews/"):
            raise ValueError("无效的点云预览分片路径")
        relative = Path(name)
        if (len(relative.parts) < 2 or ".." in relative.parts or ":" in name or
                relative.as_posix() != name):
            raise ValueError("无效的点云预览分片路径")
        if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise ValueError("无效的点云预览分片散列")
        if name in seen:
            if seen[name] != digest:
                raise ValueError("点云预览分片引用的散列不一致")
            continue
        seen[name] = digest
        yield ref


def freeze_preview(media_ref, media, folder, source_base):
    """Freeze source-matched point or stereo previews for portable replay."""
    references = read_json(ROOT/"media/preview-catalog.json").get(media_ref["sha256"], {})
    local_catalog = ROOT/"build"/"preview-catalog.json"
    if not references and source_base == ROOT and local_catalog.is_file():
        references = read_json(local_catalog).get(media_ref["sha256"], {})
    base = ROOT
    if source_base != ROOT and (source_base/"result.json").is_file():
        previous = inspect(source_base/"result.json")
        saved = previous["artifacts"]
        if ("worker_scenario" in saved and
                read_json(checked_path(saved["worker_scenario"],source_base))["media_manifest"] == media_ref):
            references = {k:saved[k] for k in ("preview_points","stereo_preview") if k in saved}
            base = source_base
    archive = {}
    for kind, ref in references.items():
        source = checked_path(ref, base)
        if kind == "preview_points":
            dest = folder/"preview-points.json"
            for chunk in point_preview_chunks(read_json(source)):
                chunk_source = checked_path(chunk, source.parent)
                target = dest.parent / chunk["path"]
                target.parent.mkdir(exist_ok=True, parents=True)
                shutil.copyfile(chunk_source, target)
                checked_path(chunk, dest.parent)
            shutil.copyfile(source, dest)
        elif kind == "stereo_preview":
            index = read_json(source)
            check_stereo_preview(index, media)
            dest = folder/"preview"/"stereo.json"
            dest.parent.mkdir()
            for frame in index["frames"]:
                for eye in ("left","right"):
                    eye_path = checked_path(frame[eye], source.parent)
                    target = dest.parent / frame[eye]["path"]
                    target.parent.mkdir(exist_ok=True,parents=True)
                    shutil.copyfile(eye_path,target)
                    checked_path(frame[eye], dest.parent)
            shutil.copyfile(source, dest)
        else:
            raise ValueError(f"未知预览类型 {kind}")
        archive[kind] = file_ref(dest, folder)
        if archive[kind]["sha256"] != ref["sha256"]:
            raise ValueError("预览素材冻结失败")
    return archive


def copy_inputs(scenario, folder, source_base=ROOT, *, selected_environment=False):
    """Freeze the exact input manifests. Referenced assets are read-only and checked by digest."""
    files = {}
    for key, name in (("media_manifest","media.json"),("endpoint_config","endpoint"+Path(scenario["endpoint_config"]["path"]).suffix)):
        path = checked_path(scenario[key], source_base, external=source_base==ROOT)
        shutil.copyfile(path, folder/name)
        files[key] = file_ref(folder/name, folder)
        if files[key]["sha256"] != scenario[key]["sha256"]:
            raise ValueError(f"复制时输入发生变化 {path}")
    media = read_json(folder/"media.json")
    validate_schema(BACKEND[scenario["business"]][1], media)
    if "region_map" in media:
        path = checked_path(media["region_map"], source_base, external=source_base==ROOT)
        shutil.copyfile(path, folder/"regions.json")
        files["region_map"] = file_ref(folder/"regions.json",folder)
        if files["region_map"]["sha256"] != media["region_map"]["sha256"]:
            raise ValueError("区域点映射冻结失败")
    if media["business"] != scenario["business"]:
        raise ValueError("素材的业务类型与场景不匹配")
    source_ids = [f["source_frame_id"] for f in media["frames"]]
    if len(set(source_ids)) != len(source_ids):
        raise ValueError("素材的源帧编号不唯一")
    if scenario["window"]["end_ns"] <= scenario["window"]["start_ns"]:
        raise ValueError("统计窗必须具有正时长")
    timing = scenario.get("codec_timing")
    if not timing:
        raise ValueError("请在运行快照中明确给定编解码耗时")
    for frame in media["frames"]:
        if frame["hard_deadline_ns"] < frame["generated_ns"]:
            raise ValueError("硬截止早于帧生成")
        if timing["release_rule"] == "use_recorded_release" and frame.get("release_ns") is None:
            raise ValueError("缺少已记录的释放时刻")
    for stage in ("encode","decode"):
        if timing[stage]["mode"] == "by_source_frame":
            ids = [v["source_frame_id"] for v in timing[stage]["frames"]]
            if len(ids) != len(set(ids)) or set(ids) != set(source_ids):
                raise ValueError(f"逐帧 {stage} 耗时与源帧编号不匹配")
    for name in ("background","impairments"):
        inp = scenario["network"][name]
        if inp["mode"] == "trace":
            ref = inp["trace"]
            # On an archived media rerun the newly selected network comes from the project catalog.
            trace_base = ROOT if selected_environment else source_base
            source = checked_path(ref,trace_base,external=trace_base==ROOT)
            snapshot = folder/(name+source.suffix)
            shutil.copyfile(source,snapshot)
            if file_ref(snapshot,folder)["sha256"] != ref["sha256"]:
                raise ValueError("损伤或竞争流轨迹冻结失败")
    files.update(freeze_preview(scenario["media_manifest"],media,folder,source_base))
    return media, files


def engine_versions():
    omnet = Path(os.environ.get("SIM_OMNET_ROOT","D:/software/omnetpp/omnetpp-6.4.0"))
    inet = Path(os.environ.get("SIM_INET_ROOT","D:/software/omnetpp/inet-4.7.0"))
    def version(path):
        return path.read_text(encoding="utf8").strip() if path.is_file() else "unknown"
    rev = subprocess.run(["git","rev-parse","--short","HEAD"],cwd=ROOT,capture_output=True,text=True)
    source_hash = hashlib.sha256()
    for subdir in ("runner","analysis","models","include","contracts/v1"):
        paths = sorted(p for p in (ROOT/subdir).rglob("*") if p.suffix in {".py",".cc",".cpp",".h",".hpp",".ned",".json"})
        for path in paths:
            source_hash.update(path.relative_to(ROOT).as_posix().encode()+b"\x00"+hashlib.sha256(path.read_bytes()).digest())
    return {"omnetpp_version":version(omnet/"Version"),"inet_version":version(inet/"Version"),
            "model_revision":(rev.stdout.strip() or "unversioned")+"+"+source_hash.hexdigest()[:16]}


def stop_child(proc):
    if proc.poll() is not None:
        return
    if os.name == "nt":
        subprocess.run(["taskkill","/PID",str(proc.pid),"/T","/F"], capture_output=True)
    else:
        os.killpg(proc.pid, signal.SIGTERM)
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()


class Cancelled(Exception):
    exit_code = None


def check_cancel(folder):
    if (folder/"cancel.request").is_file():
        raise Cancelled("用户取消了此次运行")


def wait_for_worker(command, folder, *, live=False, compact=False):
    env = dict(os.environ, PYTHONIOENCODING="utf-8", PYTHONDONTWRITEBYTECODE="1", PYTHONUNBUFFERED="1",
               TEMP=str(folder/"tmp"), TMP=str(folder/"tmp"))
    if live:
        env["SIM_WORKBENCH_LIVE"] = "1"
    else:
        env.pop("SIM_WORKBENCH_LIVE", None)
    env["SIM_WORKBENCH_COMPACT"] = "1" if compact else "0"
    (folder/"tmp").mkdir()
    with (folder/"stdout.txt").open("wb") as stdout, (folder/"stderr.txt").open("wb") as stderr:
        proc = subprocess.Popen(command,cwd=ROOT,env=env,stdout=stdout,stderr=stderr,
                                start_new_session=os.name != "nt")
        try:
            while True:
                check_cancel(folder)
                try:
                    return proc.wait(timeout=.15)
                except subprocess.TimeoutExpired:
                    continue
        except Cancelled as error:
            stop_child(proc)
            error.exit_code = proc.returncode
            raise
        finally:
            stop_child(proc)


def unique_native(folder, pattern):
    matches = list(folder.rglob(pattern))
    if len(matches) != 1 or not matches[0].stat().st_size:
        raise ValueError(f"需要唯一且非空的原始文件 {pattern}，实际 {len(matches)} 个")
    return matches[0]


def discard_compact_intermediates(native):
    names = ("ppp-frames.csv", "queue-summary.csv", "vo-sender.tsv", "vo-receiver.tsv",
             "vo-sender-control.csv", "vo-receiver-control.csv", "vo-budget.csv",
             "rtc-gcc-sender.csv", "rtc-gcc-receiver.csv", "webrtc-tx.tsv", "webrtc-rx.tsv",
             "native.vec", "native.vci", "vo-input.tsv", "webrtc-au-plan.tsv", "fec_lookup.csv", "events.ndjson")
    for name in names:
        (native / name).unlink(missing_ok=True)


def start(args):
    run_id = args.run_id or (datetime.now().strftime("%Y%m%d-%H%M%S")+"-"+uuid4().hex[:8])
    folder = run_directory(run_id)
    folder.mkdir(parents=True,exist_ok=False)
    note(folder,"starting")
    scenario = None
    index = None
    native = folder/"native"
    status, reason, exit_code = "failed", "", None
    for name in ("stdout.txt","stderr.txt"):
        (folder/name).touch()
    try:
        scenario = adjusted_scenario(read_json(args.scenario), args.comparison, args.wait_mode,
                                     args.receive_grace_ms, args.wait_cost_per_ms)
        if args.environment is not None:
            scenario = apply_paper_environment(scenario, args.environment, args.path_offset_ms or 0)
            validate_schema("scenario", scenario)
        elif args.path_offset_ms is not None:
            raise ValueError("指定轨迹起点时需同时选择论文工况 --environment")
        write_json(folder/"scenario.json",scenario)
        business = scenario["business"]
        component = BACKEND[business][0]
        command = [sys.executable,"-B",str(ROOT/"models/apps"/component/f"run_{component}.py"),
                   "--scenario",str(folder/"worker-scenario.json"),"--out",str(folder/"native"),"--run-id",run_id]
        index = dict(schema_version="1.0",provenance="simulation",run_id=run_id,
                     business=business,scenario_id=scenario["scenario_id"],comparison=scenario["comparison"],
                     engine=engine_versions(),command=command,
                     recording_profile="compact" if args.compact else "full")
        source_base = worker_base(args.scenario)
        if source_base != ROOT:
            verify_worker_inputs(args.scenario)
        media,inputs = copy_inputs(scenario, folder, source_base, selected_environment=args.environment is not None)
        cover_receiver_follow_up(scenario, media)
        check_paper_window(scenario)
        write_json(folder/"scenario.json",scenario)
        freeze_worker_inputs(scenario,folder,media,inputs,source_base=source_base)
        if args.live:
            preview_inputs = {key:inputs[key] for key in ("media_manifest","preview_points","stereo_preview")
                              if key in inputs}
            write_json(folder/"live-inputs.json", {"schema_version":"1.0","run_id":run_id,
                       "business":business,"scenario":scenario,**preview_inputs})
        check_cancel(folder)
        note(folder,"running")
        exit_code = wait_for_worker(command, folder, live=args.live, compact=args.compact)
        if exit_code:
            tail = (folder/"stderr.txt").read_text(encoding="utf-8",errors="replace").strip().splitlines()
            raise ValueError(f"仿真进程退出 {exit_code}。{tail[-1] if tail else '见 stdout.txt'}")
        check_cancel(folder)
        queue = unique_native(native, "queue-summary.csv" if args.compact else "core-queue.csv")
        # Keep raw, frame-derived and GUI sources at one path per run, without re-encoding the event log.
        event_path = unique_native(native, "events.ndjson")
        if not args.compact:
            os.replace(event_path,folder/"events.ndjson")
        # The native process has exited. The remaining work is local to this run folder.
        note(folder, "running", "仿真已完成，正在整理归档", phase="archiving")
        summarize_native(folder,scenario,media,run_id,queue,compact=args.compact,
                         on_progress=lambda:check_cancel(folder))
        check_cancel(folder)
        files = {"scalars":unique_native(native,"*.sca"),"events":folder/"events.ndjson",
                 "frames":folder/"frames.ndjson","summary":folder/"summary.json",
                 "queue_stats":folder/"queue-stats.ndjson"}
        if not args.compact:
            files.update(vectors=unique_native(native,"*.vec"), vector_index=unique_native(native,"*.vci"),
                         network_queue=queue, link_frames=unique_native(native,"ppp-frames.csv"))
        activity = native/"network-activity.ndjson"
        if activity.is_file() and activity.stat().st_size:
            files["network_activity"] = activity
        if business == "vobree_uplink":
            files["wait_trace"] = unique_native(native, "vo-wait.csv")
        if args.live:
            files["live_trace"] = unique_native(native, "live.ndjson")
        index["artifacts"] = inputs | {key:file_ref(path,folder) for key,path in files.items()}
        check_cancel(folder)
        status = "completed"
    except (Cancelled, KeyboardInterrupt) as error:
        status,reason = "cancelled", str(error) or "运行已中断"
        if isinstance(error, Cancelled) and error.exit_code is not None:
            exit_code = error.exit_code
    except Exception as error:
        reason = str(error) or type(error).__name__
    if args.compact:
        try:
            discard_compact_intermediates(native)
        except OSError as error:
            with (folder/"stderr.txt").open("a", encoding="utf-8") as log:
                log.write(f"\n轻量记录清理失败：{error}\n")
    if index is not None:
        artifacts = index.setdefault("artifacts",{})
        for key,name in (("scenario_snapshot","scenario.json"),("stdout","stdout.txt"),("stderr","stderr.txt")):
            artifacts[key] = file_ref(folder/name,folder)
        index.update(status=status,exit_code=exit_code)
        if status != "completed":
            index["failure_reason"] = reason
        seal(folder/"result.json",index,"run-result")
    note(folder, status, reason)
    return {"completed":0,"failed":1,"cancelled":2}[status]


def inspect(index_path, *, playback=False):
    """Verify the index and every published artifact before a reader consumes a completed run."""
    index_path = index_path.resolve()
    index = read_json(index_path)
    validate_schema("run-result", index)
    for key,ref in index["artifacts"].items():
        if playback and key == "network_activity":
            continue  # Qt checks this optional artifact and can fall back to media only.
        path = checked_path(ref, index_path.parent)
        if key == "preview_points":
            for chunk in point_preview_chunks(read_json(path)):
                checked_path(chunk, path.parent)
        if key == "stereo_preview":
            preview = read_json(path)
            media_ref = index["artifacts"]["media_manifest"]
            check_stereo_preview(preview, read_json(checked_path(media_ref, index_path.parent)))
            for frame in preview["frames"]:
                for eye in ("left","right"):
                    checked_path(frame[eye],path.parent)
        if key == "worker_scenario":
            verify_worker_inputs(path)
    return index


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    run = sub.add_parser("start")
    run.add_argument("--scenario",type=Path,required=True)
    run.add_argument("--environment", help="论文工况 ID；媒体方向使用原正向服务表，反馈使用反向服务表")
    run.add_argument("--path-offset-ms", type=int, help="论文轨迹起点（毫秒）；默认从头冷启动")
    run.add_argument("--comparison",choices=COMPARISONS)
    run.add_argument("--wait-mode", choices=("adaptive", "adaptive_low", "adaptive_probe", "hold_to_deadline"))
    run.add_argument("--receive-grace-ms", type=int, help="VoBREE 接收宽限，整数毫秒（0–50）")
    run.add_argument("--wait-cost-per-ms", type=float, help="VoBREE 自适应等待代价（完整度比例/ms）")
    run.add_argument("--live", action="store_true", help="按仿真时钟发布用于实时监看的接收与交付事件")
    run.add_argument("--compact", action="store_true", help="仅保留指标、回放和链路动画所需的记录")
    run.add_argument("--run-id")
    cancel = sub.add_parser("cancel")
    cancel.add_argument("--run-id",required=True)
    verify = sub.add_parser("verify")
    verify.add_argument("index",type=Path)
    verify.add_argument("--playback", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    try:
        if args.action == "start":
            return start(args)
        if args.action == "verify":
            result = inspect(args.index, playback=args.playback)
            print(result["run_id"],result["status"])
            return 0
        folder = run_directory(args.run_id)
        if read_json(folder/"status.json")["state"] in ("starting","running"):
            (folder/"cancel.request").touch(exist_ok=True)
        return 0
    except (OSError, ValueError, KeyError) as error:
        print(str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        if not stream.isatty():
            stream.reconfigure(encoding="utf-8")
    raise SystemExit(main())
