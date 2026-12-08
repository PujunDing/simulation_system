"""R02/R07: continuous source order and frame timing use the encoded dataset records."""

from configs.vobree.long.assemble_dataset import scheduled_sequence


def test_full_sequence_replays_the_original_order_at_fifteen_fps():
    records = [dict(source_frame_id=i, pack={"sha256": str(i)}, units=[{"unit_id": i}], regions=[])
               for i in range(1051, 1351)]
    release_delay = 27_224_100
    frames, regions, aliases = scheduled_sequence(records, 4, release_delay)

    assert len(frames) == len(regions) == len(aliases) == 1200
    assert [source for _, source in aliases] == list(range(1051, 1351)) * 4
    assert len({f["source_frame_id"] for f in frames}) == len(frames)
    assert frames[300]["generated_ns"] == 20_000_000_000
    assert frames[-1]["generated_ns"] == 79_933_333_333
    assert all(f["release_ns"] - f["generated_ns"] == release_delay for f in frames)
    assert all(f["hard_deadline_ns"] - f["release_ns"] == 150_000_000 for f in frames)
    assert frames[299]["pack"]["sha256"] == "1350"
    assert frames[300]["units"] == [{"unit_id": 1051}]


def test_single_pass_retains_original_source_identifiers():
    records = [dict(source_frame_id=i, pack={}, units=[], regions=[]) for i in (1051, 1052, 1053)]
    frames, regions, aliases = scheduled_sequence(records, 1, 25_000_000)
    assert [f["source_frame_id"] for f in frames] == [1051, 1052, 1053]
    assert [r["source_frame_id"] for r in regions] == [1051, 1052, 1053]
    assert aliases == [[1051, 1051], [1052, 1052], [1053, 1053]]
