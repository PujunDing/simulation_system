"""Rebuild the consecutive start of mid280/62101 from the measured Octree archive."""
import csv
import hashlib
import json
from decimal import Decimal
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
OUT = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))
from models.apps.vobree.import_regions import HEAD_HEIGHT_FRACTION, frame_points, np, score_view, trial_cameras


def read_csv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def write(path, obj, *, compact=False):
    data = json.dumps(obj, ensure_ascii=False, indent=None if compact else 2,
                      separators=(",", ":") if compact else None) + "\n"
    path.write_bytes(data.encode("utf8"))


def reference(path):
    return dict(path=path.relative_to(ROOT).as_posix(), sha256=hashlib.sha256(path.read_bytes()).hexdigest())


def ns(ms):
    return round(Decimal(ms) * 1_000_000)


def make_frame(row, blocks, archive):
    fid = int(row["content_frame"])
    pack = ROOT / f"media/longdress-pack/{fid}.pack"
    data = (archive / "streams" / pack.name).read_bytes()
    if pack.exists() and pack.read_bytes() != data:
        raise ValueError(f"Conflicting encoded pack for frame {fid}")
    if not pack.exists():
        pack.write_bytes(data)
    units = []
    for b in blocks:
        if int(b["content_frame"]) != fid:
            continue
        length = int(b["source_bytes"])
        units.append(dict(unit_id=int(b["block_id"]), offset_bytes=int(b["pack_offset"]),
                          length_bytes=length, source_symbols=(length + 1199) // 1200, sha256=b["sha256"],
                          score=float(b["score"]), cell_xyz=[int(b["cell_" + axis]) for axis in "xyz"]))
    if sum(u["length_bytes"] for u in units) != len(data) or int(row["source_bytes"]) != len(data):
        raise ValueError(f"Inconsistent archive byte count for frame {fid}")
    return dict(source_frame_id=fid, generated_ns=ns(row["gen_ms"]), release_ns=ns(row["release_ms"]),
                hard_deadline_ns=ns(Decimal(row["gen_ms"]) + Decimal(row["hard_ms"])),
                pack=reference(pack), units=units)


def point_evidence(frame):
    xyz, rgb, gids = frame_points(frame)
    if len(xyz) != 572000:
        raise ValueError(f"Unexpected decoded point count in {frame['source_frame_id']}")
    units = frame["units"]
    head = np.array([(u["cell_xyz"][1] + .5) * 64 for u in units]) >= (
        xyz[:, 1].max() - HEAD_HEIGHT_FRACTION * np.ptp(xyz[:, 1]))
    counts = score_view(xyz, rgb, trial_cameras()[0], gids, head)["visible_counts"]
    regions = [dict(unit_id=u["unit_id"], critical_points=int(n) if h else 0,
                    ordinary_points=0 if h else int(n)) for u, n, h in zip(units, counts, head)]
    points = []
    for pos, unit in enumerate(units):
        picks = np.flatnonzero(gids == pos)[::64]
        points.extend([*map(int, p), *map(int, c), unit["unit_id"]] for p, c in zip(xyz[picks], rgb[picks]))
    return (dict(source_frame_id=frame["source_frame_id"], units=regions),
            dict(source_frame_id=frame["source_frame_id"], points=points))


def main():
    config = ROOT / "configs/vobree"
    origin = json.loads((config / "origin.json").read_bytes())
    for name in ("block_index", "release_table"):
        ref = origin[name]
        if hashlib.sha256(Path(ref["path"]).read_bytes()).hexdigest() != ref["sha256"]:
            raise ValueError(f"Source changed: {name}")
    block_index = Path(origin["block_index"]["path"])
    blocks = read_csv(block_index)
    capture = read_csv(Path(origin["release_table"]["path"]))
    frames = [make_frame(row, blocks, block_index.parent) for row in capture[:12]]
    if [f["source_frame_id"] for f in frames] != list(range(1051, 1063)):
        raise ValueError("The first twelve source frames must be contiguous")
    regions, samples = zip(*(point_evidence(f) for f in frames))
    region_file, point_file = OUT / "regions.json", OUT / "preview-points.json"
    write(region_file, dict(schema_version="1.0", view="front_0deg", frames=regions))
    write(point_file, dict(schema_version="1.0", source="Every 64th point in each independently decoded Octree "
                          "group, starting at its first point; XYZ in Longdress voxel coordinates, RGB uint8.",
                          frames=samples), compact=True)
    media = json.loads((config / "media.json").read_bytes())
    media.update(asset_id="vobree-octree-1051-1062", frames=frames, region_map=reference(region_file))
    media_file = OUT / "media.json"
    write(media_file, media)
    scenario = json.loads((config / "environments/scenario-mid280.json").read_bytes())
    scenario.update(scenario_id="vobree-mid280-continuous-wait", media_manifest=reference(media_file))
    scenario["window"]["end_ns"] = ns(capture[12]["gen_ms"])
    scenario["codec_timing"]["encode"]["frames"] = [
        dict(source_frame_id=f["source_frame_id"], duration_ns=f["release_ns"] - f["generated_ns"]) for f in frames]
    write(OUT / "scenario-mid280.json", scenario)
    catalog_file = ROOT / "media/preview-catalog.json"
    catalog = json.loads(catalog_file.read_bytes())
    catalog[scenario["media_manifest"]["sha256"]] = dict(preview_points=reference(point_file))
    write(catalog_file, catalog)


if __name__ == "__main__":
    main()
