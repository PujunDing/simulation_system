"""Build a sustained VoBREE input from already measured, encoded Longdress frames."""

import argparse
from collections import Counter
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from runner.store import checked_path, file_ref, read_json, seal, write_json

BUILD = ROOT / "build"
BASE = ROOT / "configs/vobree/continuous/scenario-mid280.json"
CATALOG = ROOT / "media/preview-catalog.json"
LOCAL_CATALOG = BUILD / "preview-catalog.json"
TIMESTAMPS = ("generated_ns", "release_ns", "hard_deadline_ns")
PREVIEW_STRIDE = 8


def sampled_preview(points):
    """Retain the first saved point and every eighth point thereafter within each group."""
    counts = Counter()
    result = []
    for point in points:
        unit = point[-1]
        if counts[unit] % PREVIEW_STRIDE == 0:
            result.append(point)
        counts[unit] += 1
    return result


def build(out, cycles, register_preview):
    scenario = read_json(BASE)
    media = read_json(checked_path(scenario["media_manifest"], ROOT))
    catalog = read_json(CATALOG)
    region_map = read_json(checked_path(media["region_map"], ROOT))
    preview_ref = catalog[scenario["media_manifest"]["sha256"]]["preview_points"]
    preview = read_json(checked_path(preview_ref, ROOT))
    source_frames = media["frames"]
    base_units = {row["source_frame_id"]: row["units"] for row in region_map["frames"]}
    base_points = {row["source_frame_id"]: sampled_preview(row["points"]) for row in preview["frames"]}
    period = scenario["window"]["end_ns"]
    if scenario["window"]["start_ns"] != 0 or not source_frames or period <= source_frames[-1]["generated_ns"]:
        raise ValueError("Expected a nonempty origin-relative source cycle")
    for source in source_frames:
        checked_path(source["pack"], ROOT)

    frames, masks, samples, original_ids = [], [], [], []
    for cycle in range(cycles):
        offset = cycle * period
        for source in source_frames:
            frame_id = len(frames)
            content_id = source["source_frame_id"]
            timestamps = {field: source[field] + offset for field in TIMESTAMPS}
            frames.append({**source, **timestamps, "source_frame_id": frame_id})
            masks.append({"source_frame_id": frame_id, "units": base_units[content_id]})
            samples.append({"source_frame_id": frame_id, "points": base_points[content_id]})
            original_ids.append(content_id)

    out.mkdir(parents=True, exist_ok=True)
    regions_path = out / "regions.json"
    preview_path = out / "preview-points.json"
    media_path = out / "media.json"
    write_json(regions_path, {**region_map, "frames": masks})
    write_json(preview_path, {
        "schema_version": preview["schema_version"],
        "source": "Deterministic display samples from the 12 frozen Longdress Octree frames. "
                  "Retain the first point and every eighth saved point thereafter per delivery group.",
        "frames": samples,
    })
    write_json(out / "content-map.json", {
        "origin": scenario["media_manifest"], "cycle_ns": period, "cycles": cycles,
        "source_to_content": original_ids,
    })
    seal(media_path, {
        **media, "asset_id": f"vobree-longdress-loop-{len(frames)}",
        "frames": frames, "region_map": file_ref(regions_path, ROOT),
    }, "point-cloud")
    scenario.update(
        scenario_id="vobree-longdress-loop",
        media_manifest=file_ref(media_path, ROOT),
    )
    scenario["window"]["end_ns"] = cycles * period
    for stage in ("encode", "decode"):
        timing = scenario["codec_timing"][stage]
        if timing["mode"] == "by_source_frame":
            original = {row["source_frame_id"]: row for row in timing["frames"]}
            timing["frames"] = [{**original[content_id], "source_frame_id": frame_id}
                                for frame_id, content_id in enumerate(original_ids)]
    destination = out / "scenario-mid280.json"
    seal(destination, scenario, "scenario")
    if register_preview:
        ref = file_ref(preview_path, ROOT)
        registered = read_json(LOCAL_CATALOG) if LOCAL_CATALOG.is_file() else {}
        catalog = {key: value for key, value in registered.items()
                   if value.get("preview_points", {}).get("path") != ref["path"]}
        catalog[scenario["media_manifest"]["sha256"]] = {"preview_points": ref}
        write_json(LOCAL_CATALOG, catalog)
    print(f"{len(frames)} frames, {cycles * period / 1e9:.3f} s\n{destination}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cycles", type=int, default=30, help="Repeat the measured 12-frame sequence 1–75 times")
    parser.add_argument("--out", type=Path, default=BUILD / "long-vobree", help="Output under the project's build directory")
    parser.add_argument("--register-preview", action="store_true",
                        help="Register the point preview so new run archives can carry it")
    args = parser.parse_args()
    destination = args.out.resolve()
    if not 1 <= args.cycles <= 75:
        parser.error("--cycles must be between 1 and 75")
    if destination == BUILD or not destination.is_relative_to(BUILD):
        parser.error("--out must identify a subdirectory of the project's build directory")
    build(destination, args.cycles, args.register_preview)


if __name__ == "__main__":
    main()
