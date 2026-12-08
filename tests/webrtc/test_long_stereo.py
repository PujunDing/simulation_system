"""R03/T03. Long VR input retains real coded AU sizes, closed GOPs, and both eye views."""
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory

from PIL import Image

from media.build_long_stereo_trace import scheduled_frames, write_loop_preview
from runner.run import check_stereo_preview
from runner.store import checked_path, read_json, validate_schema

ROOT = Path(__file__).resolve().parents[2]


def test_h265_loop_preserves_timestamps_dependencies_and_preview_pairs():
    source = read_json(ROOT / "configs/webrtc/head-motion-h265.json")
    source_preview = ROOT / "media/head-motion-sbs/h265-eyes/preview.json"
    frames = scheduled_frames(source, 20)
    assert len(frames) == 2400
    assert sum(frame["encoded_bytes"] for frame in frames) == 85_179_520
    assert sum(frame["random_access"] for frame in frames) == 160
    for i, frame in enumerate(frames):
        original = source["frames"][i % 120]
        assert frame["source_frame_id"] == i
        assert frame["pts"] == frame["dts"] == i * 3000
        assert frame["generated_ns"] == round(i * 1_000_000_000 / 30)
        assert frame["hard_deadline_ns"] - frame["generated_ns"] == 140_000_000
        assert frame["encoded_bytes"] == original["encoded_bytes"]
        assert frame["reference_ids"] == ([] if i % 15 == 0 else [i - 1])
    assert frames[-1]["generated_ns"] == 79_966_666_667

    media = {**source, "asset_id": "head-motion-sbs4k-h265-loop", "frames": frames}
    validate_schema("stereo-video", media)
    with TemporaryDirectory(dir=ROOT / "build") as folder:
        output = write_loop_preview(source_preview, source, media, Path(folder))
        preview = read_json(output)
        check_stereo_preview(preview, media)
        original = read_json(source_preview)
        assert len(list(output.parent.glob("*.jpg"))) == 240
        for row in preview["frames"]:
            expected = original["frames"][row["source_frame_id"] % 120]
            for eye in ("left", "right"):
                assert row[eye] == expected[eye]
        for i in (0, 119, 120, 1200, 2280, 2399):
            row = preview["frames"][i]
            assert row["left"]["sha256"] != row["right"]["sha256"]
            for eye in ("left", "right"):
                with Image.open(BytesIO(checked_path(row[eye], output.parent).read_bytes())) as image:
                    assert image.size == (320, 180)
