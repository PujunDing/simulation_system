"""Build the 80 s 4K stereo preset by repeating the measured closed-GOP H.265 clip."""
import argparse
import json
from fractions import Fraction
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from media.build_sunflower_trace import FPS, GOP
from runner.run import check_stereo_preview
from runner.store import checked_path, file_ref, read_json, seal, validate_schema, write_json

BUILD = ROOT / "build"
OUT = BUILD / "stereo-long"
SOURCE = ROOT / "configs/webrtc/scenario-head-motion-h265.json"
CATALOG = BUILD / "preview-catalog.json"
CLIP_FRAMES = 120
CYCLES = 20


def scheduled_frames(source, cycles):
    """Repeat a closed GOP clip on one continuous 30 fps simulation clock."""
    original = source["frames"]
    time_base = Fraction(source["time_base"]["num"], source["time_base"]["den"])
    ticks_per_frame = 1 / (FPS * time_base)
    if ticks_per_frame.denominator != 1 or len(original) != CLIP_FRAMES:
        raise ValueError("The long stereo preset requires the published 120-frame clip")
    for i, frame in enumerate(original):
        sync = i % GOP == 0
        if (frame["source_frame_id"] != i or frame["pts"] != i * ticks_per_frame
                or frame["dts"] != frame["pts"] or frame["random_access"] != sync
                or frame["reference_ids"] != ([] if sync else [i - 1])):
            raise ValueError(f"Unexpected frame clock or GOP dependency in source AU {i}")
    frames = []
    for i, frame in enumerate(original * cycles):
        generated = round(Fraction(i * 1_000_000_000, FPS))
        deadline_slack = frame["hard_deadline_ns"] - frame["generated_ns"]
        frames.append({
            "source_frame_id": i, "generated_ns": generated,
            "hard_deadline_ns": generated + deadline_slack, "pts": i * int(ticks_per_frame),
            "dts": i * int(ticks_per_frame), "encoded_bytes": frame["encoded_bytes"],
            "random_access": frame["random_access"],
            "reference_ids": [] if frame["random_access"] else [i - 1],
        })
    return frames


def probe_packets(binary, path):
    info = json.loads(subprocess.check_output([
        binary, "-v", "error", "-show_data_hash", "sha256", "-show_entries",
        "stream=width,height,codec_name,time_base:packet=pts,dts,size,flags,data_hash",
        "-of", "json", str(path),
    ]))
    if info["streams"] != [{"codec_name": "hevc", "width": 3840, "height": 2160,
                            "time_base": "1/90000"}]:
        raise ValueError(f"Expected one 3840×2160 H.265 track at a 90 kHz clock in {path}")
    return info["packets"]


def verify_loop_packets(ffprobe, source, target, frames):
    original = probe_packets(ffprobe, source)
    repeated = probe_packets(ffprobe, target)
    if len(original) != CLIP_FRAMES or len(repeated) != len(frames):
        raise ValueError("Coded packets do not cover the full measured clip and repeated sequence")
    for i, (frame, packet) in enumerate(zip(frames, repeated)):
        base = original[i % CLIP_FRAMES]
        expected = dict(base, pts=frame["pts"], dts=frame["dts"])
        if ("data_hash" not in base or packet != expected or int(packet["size"]) != frame["encoded_bytes"]
                or ("K" in packet["flags"]) != frame["random_access"]):
            raise ValueError(f"Stream copy changed data, flags or timing in AU {i}")


def write_loop_preview(source_index, source_media, media, folder):
    index = read_json(source_index)
    check_stereo_preview(index, source_media)
    original = {frame["source_frame_id"]: frame for frame in index["frames"]}
    folder.mkdir(parents=True, exist_ok=True)
    for frame in original.values():
        for eye in ("left", "right"):
            ref = frame[eye]
            source = checked_path(ref, source_index.parent)
            # Current preview index uses one file per eye directly alongside the index.
            if Path(ref["path"]).name != ref["path"]:
                raise ValueError(f"Unexpected stereo preview path {ref['path']}")
            shutil.copyfile(source, folder / ref["path"])
    preview = folder / "preview.json"
    index = {
        "provenance": "decoded_stereo_video", "asset_id": media["asset_id"],
        "encoded_video_sha256": media["media"]["sha256"],
        "frames": [dict(original[frame["source_frame_id"] % CLIP_FRAMES], source_frame_id=frame["source_frame_id"])
                   for frame in media["frames"]],
    }
    check_stereo_preview(index, media)
    write_json(preview, index, compact=True)
    return preview


def build(ffmpeg, ffprobe):
    scenario = read_json(SOURCE)
    source_media = read_json(checked_path(scenario["media_manifest"], ROOT))
    validate_schema("stereo-video", source_media)
    source = checked_path(source_media["media"], ROOT)
    source_entry = read_json(ROOT / "media/preview-catalog.json")[scenario["media_manifest"]["sha256"]]
    source_preview = checked_path(source_entry["stereo_preview"], ROOT)
    frames = scheduled_frames(source_media, CYCLES)
    OUT.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=OUT) as work:
        staged = Path(work) / "h265.mp4"
        subprocess.run([ffmpeg, "-nostdin", "-loglevel", "error", "-stream_loop", str(CYCLES - 1),
                        "-i", str(source), "-map", "0:v:0", "-an", "-c:v", "copy", "-movflags", "+faststart",
                        "-video_track_timescale", "90000", str(staged)], check=True)
        verify_loop_packets(ffprobe, source, staged, frames)
        video = staged.replace(OUT / "h265.mp4")
    media = dict(source_media, asset_id="head-motion-sbs4k-h265-80s", media=file_ref(video, ROOT), frames=frames)
    manifest = OUT / "media.json"
    seal(manifest, media, "stereo-video")
    preview = write_loop_preview(source_preview, source_media, media, OUT / "eyes")
    scenario.update(scenario_id="webrtc-" + media["asset_id"], media_manifest=file_ref(manifest, ROOT))
    scenario["window"]["end_ns"] = len(frames) * 1_000_000_000 // FPS
    catalog = read_json(CATALOG) if CATALOG.is_file() else {}
    ref = file_ref(preview, ROOT)
    catalog = {key: value for key, value in catalog.items()
               if value.get("stereo_preview", {}).get("path") != ref["path"]}
    catalog[scenario["media_manifest"]["sha256"]] = {"stereo_preview": ref}
    write_json(CATALOG, catalog)
    seal(OUT / "scenario.json", scenario, "scenario")
    print(f"{len(frames)} AUs, {sum(frame['encoded_bytes'] for frame in frames)} coded bytes\n{OUT / 'scenario.json'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    args = parser.parse_args()
    build(args.ffmpeg, args.ffprobe)


if __name__ == "__main__":
    main()
