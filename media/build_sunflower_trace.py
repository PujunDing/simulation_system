"""Build the measured 4K half-SBS workloads from the licensed Sunflower stereo master."""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from fractions import Fraction
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from runner.environments import CATALOG, apply_paper_environment
from runner.store import validate_schema

CONFIG = ROOT / "configs" / "webrtc"
SOURCE_SHA256 = "41fea1959dfa5f5c85f0ff024a5520305c41d8ce465f91c4f1479ee1080d7aea"
NFRAMES = 60
START_S = 85
FPS = 30
GOP = 15
DEADLINE_NS = 140_000_000


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def reference(path, base=ROOT):
    return {"path": path.relative_to(base).as_posix(), "sha256": digest(path)}


def save(path, data):
    path.write_bytes((json.dumps(data, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))


def load(path):
    return json.loads(path.read_bytes())


def probe(ffprobe, file, fields):
    cmd = [ffprobe, "-v", "error", "-select_streams", "v:0",
           "-show_entries", fields, "-of", "json", str(file)]
    return json.loads(subprocess.check_output(cmd))


def encoder_options(codec):
    """Shared encoding settings for both 4K SBS samples."""
    params = f"bframes=0:ref=1:open-gop=0:scenecut=0:keyint={GOP}:min-keyint={GOP}"
    if codec == "h264":
        options = ["-c:v", "libx264", "-x264-params", params, "-threads", "3"]
    else:
        options = ["-c:v", "libx265", "-x265-params", params + ":pools=3:frame-threads=1:log-level=error",
                   "-tag:v", "hvc1"]
    return [*options, "-preset", "veryfast", "-pix_fmt", "yuv420p", "-crf", "26",
            "-maxrate", "12M", "-bufsize", "1M", "-video_track_timescale", "90000",
            "-movflags", "+faststart"]


def encode(args, codec, target):
    # Master is full-resolution top/bottom; left eye is on top. Preserve each
    # full view with horizontal anamorphic packing, restored in the preview.
    graph = ("[0:v]split=2[l][r];[l]crop=3840:2160:0:0,scale=1920:2160[lhs];"
             "[r]crop=3840:2160:0:2160,scale=1920:2160[rhs];"
             "[lhs][rhs]hstack,setsar=1[out]")
    cmd = [args.ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-threads", "3",
           "-ss", str(START_S), "-i", str(args.source), "-filter_complex_threads", "3",
           "-filter_complex", graph, "-map", "[out]", "-an", "-frames:v", str(NFRAMES),
           *encoder_options(codec), str(target)]
    subprocess.run(cmd, check=True)


def manifest(ffprobe, codec, target, stage, *, frame_count=NFRAMES, asset_prefix="bbb-sunflower-sbs4k"):
    info = probe(ffprobe, target, "stream=width,height,codec_name,time_base:packet=pts,dts,size,flags")
    stream = info["streams"][0]
    if (stream["width"], stream["height"], stream["codec_name"]) != (3840, 2160, {"h264":"h264", "h265":"hevc"}[codec]):
        raise ValueError("Encoded stream format differs from declared profile")
    packets = info["packets"]
    picture_types = probe(ffprobe, target, "frame=pict_type")["frames"]
    if len(packets) != frame_count or len(picture_types) != frame_count:
        raise ValueError("Both coded samples and decoded frames must cover the full clip")
    base = Fraction(stream["time_base"])
    frames = []
    for i, pkt in enumerate(packets):
        pts, dts = int(pkt["pts"]), int(pkt["dts"])
        sync = "K" in pkt["flags"]
        if (pts != dts or pts * base != Fraction(i, FPS) or sync != (i % GOP == 0)
                or picture_types[i]["pict_type"] != ("I" if sync else "P")):
            raise ValueError(f"Unexpected GOP or media clock at AU {i}")
        generated = round(pts * base * 1_000_000_000)
        frames.append(dict(source_frame_id=i, generated_ns=generated, hard_deadline_ns=generated+DEADLINE_NS,
                           pts=pts, dts=dts, encoded_bytes=int(pkt["size"]), random_access=sync,
                           reference_ids=[] if sync else [i-1]))
    return dict(schema_version="1.0", provenance="measured_trace", payload_mode="encoded_bytes",
                business="webrtc_stereo_downlink", asset_id=f"{asset_prefix}-{codec}", codec=codec,
                media=reference(target, stage), layout="side_by_side", track_count=1, eye_order="left_right",
                encoded_width_px=3840, encoded_height_px=2160,
                eye_rects={eye:dict(x_px=x, y_px=0, width_px=1920, height_px=2160)
                           for eye, x in [("left", 0), ("right", 1920)]},
                display_refresh_hz=90, time_base=dict(num=base.numerator, den=base.denominator), frames=frames)


def preview(ffmpeg, target, media, folder):
    folder.mkdir(parents=True, exist_ok=True)
    graph = ("[0:v]split=2[l][r];[l]crop=1920:2160:0:0,scale=320:180,setsar=1[left];"
             "[r]crop=1920:2160:1920:0,scale=320:180,setsar=1[right]")
    cmd = [ffmpeg, "-nostdin", "-loglevel", "error", "-y", "-threads", "2", "-i", str(target),
           "-filter_complex_threads", "2", "-filter_complex", graph]
    for eye in ("left", "right"):
        cmd.extend(["-map", f"[{eye}]", "-q:v", "6", "-threads", "1", "-start_number", "0",
                    str(folder / f"%03d-{eye}.jpg")])
    subprocess.run(cmd, check=True)
    frames = []
    for f in media["frames"]:
        i = f["source_frame_id"]
        frames.append({"source_frame_id": i, **{eye:reference(folder / f"{i:03d}-{eye}.jpg", folder)
                                              for eye in ("left", "right")}})
    index = folder / "preview.json"
    save(index, dict(provenance="decoded_stereo_video", asset_id=media["asset_id"],
                     encoded_video_sha256=media["media"]["sha256"], frames=frames))
    return index


def write_scenario(codec, media_path, stage, *, sample="measured"):
    media = load(media_path)
    scenario = load(CONFIG / "scenario-gcc.json")
    # Keep the existing Sunflower scenario IDs for archived runs and GUI callers.
    scenario_id = (f"webrtc-sunflower-sbs4k-{codec}" if sample == "measured"
                   else f"webrtc-{media['asset_id']}")
    scenario.update(scenario_id=scenario_id, media_manifest=reference(media_path, stage),
                    window=dict(start_ns=0, end_ns=len(media["frames"])*1_000_000_000//FPS,
                                follow_up_ns=DEADLINE_NS+10_000_000))
    selected = apply_paper_environment(scenario, load(CATALOG)["default"])
    validate_schema("scenario", selected)
    save(media_path.with_name(f"scenario-{sample}-{codec}.json"), selected)


def build_files(args, stage, catalog):
    assemble_sample(args, stage, catalog, encode, directory="sunflower-sbs", sample="measured",
                    asset_prefix="bbb-sunflower-sbs4k", frame_count=NFRAMES)


def assemble_sample(args, stage, catalog, encode_sample, *, directory, sample, asset_prefix, frame_count):
    """Generate both encodings, AU manifests, display previews and runner scenarios as a unit."""
    output = stage / "media" / directory
    config = stage / "configs/webrtc"
    output.mkdir(parents=True)
    config.mkdir(parents=True)
    for codec in ("h264", "h265"):
        target = output / f"{codec}.mp4"
        encode_sample(args, codec, target)
        media = manifest(args.ffprobe, codec, target, stage, frame_count=frame_count, asset_prefix=asset_prefix)
        validate_schema("stereo-video", media)
        media_path = config / f"{sample}-{codec}.json"
        save(media_path, media)
        index = preview(args.ffmpeg, target, media, output / f"{codec}-eyes")
        # Rebuilding with another FFmpeg version can change sample sizes and SHA.
        # Retire the prior mapping for this index so stale manifests cannot match new eyes.
        ref = reference(index, stage)
        catalog = {k:v for k,v in catalog.items() if v.get("stereo_preview", {}).get("path") != ref["path"]}
        catalog[digest(media_path)] = {"stereo_preview":ref}
        write_scenario(codec, media_path, stage, sample=sample)
    save(stage / "media/preview-catalog.json", catalog)


def publish(stage, live, backup):
    """Publish changed bytes with same-volume replacements, restoring originals on failure."""
    replaced = []
    # Publish dependencies before their indexes, then the two scenario entry points.
    files = sorted((path for path in stage.rglob("*") if path.is_file()),
                   key=lambda p: (p.name.startswith("scenario-"), p.suffix == ".json", p))
    try:
        for path in files:
            relative = path.relative_to(stage)
            dest = live / relative
            prior = None
            if dest.exists():
                if digest(path) == digest(dest):
                    continue
                prior = backup / relative
                prior.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(dest, prior)
            dest.parent.mkdir(parents=True, exist_ok=True)
            path.replace(dest)
            replaced.append((dest, prior))
    except BaseException:
        for dest, prior in reversed(replaced):
            if prior is None:
                dest.unlink()
            else:
                prior.replace(dest)
        raise


def rebuild(args, live=ROOT, *, build=build_files):
    scratch = live / "build"
    scratch.mkdir(exist_ok=True)
    # Closing this file releases the OS lock even if the encoder process fails.
    with (scratch / "stereo-media-build.lock").open("a+b") as lock:
        lock.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        with tempfile.TemporaryDirectory(prefix="stereo-media-", dir=scratch) as work:
            stage = Path(work) / "staged"
            build(args, stage, load(live / "media/preview-catalog.json"))
            publish(stage, live, Path(work) / "rollback")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Original 3840x4320 Sunflower 30 fps above/below MP4")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    args = parser.parse_args()
    if digest(args.source) != SOURCE_SHA256:
        raise ValueError("Input differs from the published stereo master used for this trace")
    rebuild(args)


if __name__ == "__main__":
    main()
