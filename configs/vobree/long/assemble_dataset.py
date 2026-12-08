"""Assemble real, distinct Longdress encodes into continuous 15 fps VoBREE presets."""

import argparse
from pathlib import Path
from statistics import median
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from runner.environments import apply_paper_environment
from runner.store import checked_path, file_ref, read_json, seal, write_json

BUILD = ROOT / "build"
DATASET = BUILD / "longdress-dataset"
BASE = ROOT / "configs/vobree/continuous/scenario-mid280.json"
CATALOG = BUILD / "preview-catalog.json"
FIRST, LAST = 1051, 1350
POINT_TARGET = 572_000
FPS = 15
NS_PER_SECOND = 1_000_000_000


def frame_time(index):
    return (index * NS_PER_SECOND + FPS // 2) // FPS


def scheduled_sequence(records, cycles, release_delay_ns):
    """Preserve the given order and measured pack references on the simulation clock."""
    frames, regions, aliases = [], [], []
    for index, record in enumerate(records * cycles):
        original_id = record["source_frame_id"]
        frame_id = original_id if cycles == 1 else index
        generated = frame_time(index)
        release = generated + release_delay_ns
        frames.append({"source_frame_id": frame_id, "generated_ns": generated,
                       "release_ns": release, "hard_deadline_ns": release + 150_000_000,
                       "pack": record["pack"], "units": record["units"]})
        regions.append({"source_frame_id": frame_id, "units": record["regions"]})
        aliases.append([frame_id, original_id])
    return frames, regions, aliases


def read_encoded_frames(dataset, first, count):
    records = []
    for frame_id in range(first, first + count):
        record = read_json(dataset / "frames" / f"{frame_id}.json")
        if (record["source_frame_id"] != frame_id or record["input_points"] != POINT_TARGET
                or record["decoded_points"] != POINT_TARGET):
            raise ValueError(f"Longdress frame {frame_id} does not match the encoding work point")
        pack = checked_path(record["pack"], ROOT)
        if sum(u["length_bytes"] for u in record["units"]) != pack.stat().st_size:
            raise ValueError(f"Longdress frame {frame_id} has inconsistent coded group sizes")
        checked_path(record["points_ref"], dataset)
        records.append(record)
    return records


def assemble(dataset, records, cycles):
    scenario = read_json(BASE)
    timing = scenario["codec_timing"]
    release_delay = int(median(row["duration_ns"] for row in timing["encode"]["frames"]))
    timing["release_rule"] = "model_from_generation"
    timing["encode"] = {
        "mode": "fixed", "duration_ns": release_delay, "basis": "estimated",
        "source_note": "Fixed replay release delay from the median of the original preencoded 12-frame trace. "
                       "Octree packs were prepared offline.",
    }
    frames, regions, aliases = scheduled_sequence(records, cycles, release_delay)
    first = records[0]["source_frame_id"]
    count = len(records)
    window_ns = frame_time(len(frames))
    out = dataset / f"sequence-{count}x{cycles}"
    out.mkdir(parents=True, exist_ok=True)
    preview = dataset / f"preview-{first}-{count}x{cycles}.json"
    write_json(preview, {
        "schema_version": "1.0", "source": "Each 16th decoded point per Longdress Octree group.",
        "frames": [{"source_frame_id": r["source_frame_id"], "points_ref": r["points_ref"]}
                   for r in records],
        "aliases": aliases,
    }, compact=True)
    region_map = out / "regions.json"
    write_json(region_map, {"schema_version": "1.0", "view": "front_0deg", "frames": regions}, compact=True)
    media = out / "media.json"
    media_id = f"vobree-longdress-{first}-{count}x{cycles}"
    seal(media, {"schema_version": "1.0", "provenance": "measured_trace",
                 "business": "vobree_uplink", "asset_id": media_id, "codec": "octree",
                 "unit_kind": "fec_group", "payload_mode": "encoded_bytes",
                 "frames": frames, "region_map": file_ref(region_map, ROOT)}, "point-cloud")
    write_json(out / "content-map.json", {"source_dataset": "8i Longdress, longdress.zip",
               "distinct_frames": count, "cycles": cycles, "simulation_fps": FPS,
               "input_points_per_frame": POINT_TARGET, "content_frames": [original for _, original in aliases]})

    full_sequence = first == FIRST and count == LAST - FIRST + 1
    receiver_wait = {"mode": "adaptive_probe", "extra_ns": 0} if full_sequence else {
        "mode": "adaptive_low", "extra_ns": 0, "min_collection_ns": 120_000_000,
    }
    scenario.update(scenario_id=media_id, media_manifest=file_ref(media, ROOT),
                    endpoint_config=file_ref(Path(__file__).with_name("endpoint-budget.json"), ROOT),
                    receiver_wait=receiver_wait)
    scenario["window"]["end_ns"] = window_ns
    scenario = apply_paper_environment(scenario, "step400", 45000)
    destination = out / "scenario.json"
    seal(destination, scenario, "scenario")
    catalog = read_json(CATALOG) if CATALOG.is_file() else {}
    ref = file_ref(preview, ROOT)
    catalog = {key: value for key, value in catalog.items()
               if value.get("preview_points", {}).get("path") != ref["path"]}
    catalog[scenario["media_manifest"]["sha256"]] = {"preview_points": ref}
    write_json(CATALOG, catalog)
    print(f"{count} distinct frames, {len(frames)} scheduled frames, {window_ns / NS_PER_SECOND:g} s\n{destination}")
    return destination


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dataset", type=Path, default=DATASET)
    parser.add_argument("--start", type=int, default=FIRST)
    parser.add_argument("--frames", type=int, default=LAST - FIRST + 1)
    parser.add_argument("--cycles", type=int, nargs="+", default=[4])
    args = parser.parse_args()
    dataset = args.dataset.resolve()
    if not dataset.is_relative_to(BUILD) or dataset == BUILD:
        parser.error("--dataset must identify a child directory of the project's build directory")
    if not FIRST <= args.start <= LAST or not 1 <= args.frames <= LAST - args.start + 1:
        parser.error(f"Select a consecutive frame range within {FIRST}–{LAST}")
    if any(c < 1 or c * args.frames > FPS * 100 for c in args.cycles):
        parser.error("Each sequence must fit in the 100 s playback window")
    records = read_encoded_frames(dataset, args.start, args.frames)
    for cycles in dict.fromkeys(args.cycles):
        assemble(dataset, records, cycles)


if __name__ == "__main__":
    main()
