"""The transport inputs must exactly match MP4 video sample tables, before RTP fragmentation."""
import csv
import hashlib
import json
import struct
from pathlib import Path

import pytest

from runner.store import validate_schema

ROOT = Path(__file__).resolve().parents[2]


def read_json(path):
    return json.loads(path.read_bytes())


def checked(base, reference):
    path = base / reference["path"]
    assert hashlib.sha256(path.read_bytes()).hexdigest() == reference["sha256"]
    return path


def child(blob, name):
    """Return a named direct ISO BMFF box from these small, single-track test movies."""
    offset = 0
    while offset + 8 <= len(blob):
        size, kind = struct.unpack_from(">I4s", blob, offset)
        assert 8 <= size <= len(blob) - offset
        if kind == name:
            return blob[offset + 8:offset + size]
        offset += size
    raise AssertionError(f"missing MP4 box {name!r}")


@pytest.mark.parametrize("codec", ["h264", "h265"])
@pytest.mark.parametrize("sample", ["measured", "head-motion"])
def test_published_stereo_access_units(codec, sample):
    scenario = read_json(ROOT / f"configs/webrtc/scenario-{sample}-{codec}.json")
    validate_schema("scenario", scenario)
    environments = ROOT / "configs/vobree/environments"
    catalog = read_json(environments / "catalog.json")
    assert scenario["paper_environment"] == catalog["default"]
    entry = next(e for e in catalog["entries"] if e["id"] == catalog["default"])
    paper = read_json(environments / entry["scenario"])
    assert scenario["network"]["bottleneck_direction"] == "downlink"
    assert scenario["network"]["downlink"] == paper["network"]["uplink"]
    assert scenario["network"]["impairments"] == paper["network"]["impairments"]
    assert scenario["network"]["impairments"]["trace"]["sha256"] == entry["trace_sha256"]
    assert scenario["endpoint_config"] == read_json(ROOT / "configs/webrtc/scenario-gcc.json")["endpoint_config"]
    media = read_json(checked(ROOT, scenario["media_manifest"]))
    validate_schema("stereo-video", media)
    assert media["provenance"] == "measured_trace"
    assert media["payload_mode"] == "encoded_bytes"
    assert (media["encoded_width_px"], media["encoded_height_px"]) == (3840, 2160)
    assert media["codec"] == codec
    frames = media["frames"]
    assert len(frames) == (60 if sample == "measured" else 120)
    blob = checked(ROOT, media["media"]).read_bytes()
    for name in [b"moov", b"trak", b"mdia", b"minf", b"stbl"]:
        blob = child(blob, name)
    sizes = child(blob, b"stsz")
    default_size, count = struct.unpack_from(">II", sizes, 4)
    assert (default_size, count) == (0, len(frames))
    assert [f["encoded_bytes"] for f in frames] == list(struct.unpack_from(f">{count}I", sizes, 12))
    sync = child(blob, b"stss")
    sync_count, = struct.unpack_from(">I", sync, 4)
    sync_indices = [v - 1 for v in struct.unpack_from(f">{sync_count}I", sync, 8)]
    assert sync_indices == [i for i, frame in enumerate(frames) if frame["random_access"]]
    assert sync_indices == list(range(0, len(frames), 15))
    stts = child(blob, b"stts")
    runs, sample_count, duration = struct.unpack_from(">III", stts, 4)
    assert (runs, sample_count) == (1, len(frames))
    for i, f in enumerate(frames):
        assert f["pts"] == f["dts"] == duration * i
        assert f["reference_ids"] == ([] if i in sync_indices else [i-1])
        assert f["generated_ns"] < scenario["window"]["end_ns"]
        assert f["hard_deadline_ns"] <= sum(scenario["window"][k] for k in ["end_ns", "follow_up_ns"])
    catalog = read_json(ROOT / "media/preview-catalog.json")
    preview = checked(ROOT, catalog[scenario["media_manifest"]["sha256"]]["stereo_preview"])
    index = read_json(preview)
    assert (index["provenance"], index["asset_id"]) == ("decoded_stereo_video", media["asset_id"])
    assert index["encoded_video_sha256"] == media["media"]["sha256"]
    assert [f["source_frame_id"] for f in index["frames"]] == list(range(len(frames)))
    for frame in index["frames"]:
        assert checked(preview.parent, frame["left"]).read_bytes() != checked(preview.parent, frame["right"]).read_bytes()
    if sample == "head-motion":
        folder = (ROOT / media["media"]["path"]).parent
        provenance = read_json(folder / "provenance.json")
        pose_file = checked(folder, {"path": "head-poses.csv", "sha256": provenance["poses_sha256"]})
        with pose_file.open(encoding="utf-8", newline="") as stream:
            poses = list(csv.DictReader(stream))
        assert [int(p["frame"]) for p in poses] == list(range(len(frames)))
        for pose, frame in zip(poses, frames):
            assert round(float(pose["time_s"]) * 1_000_000_000) == frame["generated_ns"]
            assert float(pose["interocular_distance_m"]) == 0.064
        yaw = [float(p["yaw_deg"]) for p in poses]
        assert max(yaw) - min(yaw) > 120


@pytest.mark.parametrize("bad_stage", ["encoder", "probe"])
def test_failed_second_codec_keeps_both_published_inputs(tmp_path, monkeypatch, bad_stage):
    import shutil
    from types import SimpleNamespace
    from media import build_sunflower_trace as generator

    # Use a private copy of a valid publication, independent of other tests/runs.
    for folder in ["media/sunflower-sbs", "configs/webrtc"]:
        shutil.copytree(ROOT / folder, tmp_path / folder)
    shutil.copy2(ROOT / "media/preview-catalog.json", tmp_path / "media")
    def snapshot():
        return {p.relative_to(tmp_path):hashlib.sha256(p.read_bytes()).digest()
                for folder in [tmp_path/"configs", tmp_path/"media"] for p in folder.rglob("*") if p.is_file()}
    before = snapshot()
    seen = []

    def fake_encode(args, codec, target):
        seen.append(codec)
        target.write_bytes(b"new media, only safe in staging")
        if codec == "h265" and bad_stage == "encoder":
            raise RuntimeError("injected encoder failure")

    def fake_probe(binary, target, fields):
        codec = target.stem
        if codec == "h265" and bad_stage == "probe":
            raise RuntimeError("injected probe failure")
        frames = read_json(ROOT / f"configs/webrtc/measured-{codec}.json")["frames"]
        if fields == "frame=pict_type":
            return {"frames":[{"pict_type": "I" if f["random_access"] else "P"} for f in frames]}
        return {"streams":[dict(width=3840, height=2160, codec_name="h264", time_base="1/90000")],
                "packets":[dict(pts=f["pts"], dts=f["dts"], flags="K" if f["random_access"] else "_",
                                size=f["encoded_bytes"]) for f in frames]}

    def fake_preview(binary, target, media, folder):
        shutil.copytree(ROOT / "media/sunflower-sbs" / folder.name, folder)
        index = folder / "preview.json"
        previous = read_json(index)
        previous["encoded_video_sha256"] = media["media"]["sha256"]
        generator.save(index, previous)
        return index

    monkeypatch.setattr(generator, "encode", fake_encode)
    monkeypatch.setattr(generator, "probe", fake_probe)
    monkeypatch.setattr(generator, "preview", fake_preview)
    with pytest.raises(RuntimeError, match=f"injected {bad_stage} failure"):
        generator.rebuild(SimpleNamespace(ffprobe="probe", ffmpeg="encode"), tmp_path)
    assert seen == ["h264", "h265"]
    assert snapshot() == before


def test_partial_publish_restores_replaced_files(tmp_path, monkeypatch):
    from media import build_sunflower_trace as generator

    stage = tmp_path / "stage"
    stage.mkdir()
    live = tmp_path / "live"
    live.mkdir()
    for name in ["1", "2", "3"]:
        (stage/name).write_bytes(b"new")
    for name in ["1", "3"]:
        (live/name).write_bytes(b"old")
    original_replace = Path.replace
    def fail_last(path, target):
        if path == stage/"3":
            raise PermissionError("injected publication failure")
        return original_replace(path, target)

    monkeypatch.setattr(Path, "replace", fail_last)
    with pytest.raises(PermissionError, match="injected publication failure"):
        generator.publish(stage, live, tmp_path/"backup")
    assert {p.name:p.read_bytes() for p in live.iterdir()} == {"1":b"old", "3":b"old"}
