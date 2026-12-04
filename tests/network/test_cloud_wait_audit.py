from analysis.audit_cloud_wait import audit_frame


def fixture(deliver_ms, close_ms):
    ms = 1_000_000
    units = [{"unit_id": i, "source_symbols": k, "length_bytes": b}
             for i, k, b in [(1, 1, 100), (2, 2, 200), (3, 1, 300)]]
    events = []
    def event(t, kind, **details):
        events.append(dict(sim_time_ns=t*ms, seq=len(events), event_type=kind, details=details))
    for t, role, uid, symbol in [(0, "metadata", None, None), (1, "source", 1, 0),
                                 (2, "source", 2, 0), (3, "source", 2, 0),
                                 (4, "repair", 2, 2), (9, "source", 3, 0)]:
        event(t, "packet_received", role=role, unit_id=uid, symbol_index=symbol, packet_id=len(events))
    event(1, "unit_recovered", unit_id=1, source_bytes=100, method="received")
    event(deliver_ms, "frame_delivered", unit_ids=[1], source_bytes=100)
    event(close_ms, "frame_closed", reason="test")
    f = dict(tx_frame_id=0, source_frame_id=7, generated_ns=0, release_ns=0, hard_deadline_ns=8*ms,
             frame_closed_ns=close_ms*ms, delivered_ns=deliver_ms*ms, close_reason="test",
             source_bytes=100, total_source_bytes=600, unit_ids=[1])
    return f, units, events


def test_waiting_changes_potential_only_for_decodable_units():
    f, units, events = fixture(3, 3)
    r = audit_frame(f, units, events, 11_000_000)
    assert (r["received_after_close"], r["received_after_hard"]) == (2, 1)
    assert r["first_received_ns"] == 0
    assert r["last_received_ns"] == 9_000_000
    b = r["bytes"]
    assert b["delivered_by_hard"] == b["recovered_by_hard"] == b["delivered_final"] == 100
    assert (b["wait_to_hard_replay"], b["wait_to_observation_end_replay"]) == (300, 600)
    assert r["percent"]["wait_to_hard_replay"] == 50


def test_late_frame_delivery_keeps_earlier_unit_recovery_separate():
    f, units, events = fixture(10, 10)
    r = audit_frame(f, units, events, 11_000_000)
    assert (r["bytes"]["delivered_by_hard"], r["bytes"]["recovered_by_hard"],
            r["bytes"]["delivered_final"]) == (0, 100, 100)


def test_missing_metadata_and_incomplete_follow_up():
    f, units, events = fixture(3, 3)
    f.update(source_bytes=0, unit_ids=[], delivered_ns=None)
    events = [e for e in events if e["event_type"] not in ("frame_delivered", "unit_recovered")
              and e["details"].get("role") != "metadata" and e["sim_time_ns"] <= 5_000_000]
    r = audit_frame(f, units, events, 5_000_000)
    assert r["bytes"]["wait_to_hard_replay"] is None
    assert r["bytes"]["wait_to_observation_end_replay"] == 0


def test_region_counts_distinguish_timely_frame_and_recovered_unit():
    f, units, events = fixture(10, 10)
    region = [{"unit_id": i, "critical_points": c, "ordinary_points": n}
              for i,c,n in [(1,2,0),(2,1,5),(3,1,5)]]
    r = audit_frame(f, units, events, 11_000_000, region)
    critical = r["regions"]["critical"]
    assert critical["total_points"] == 4
    assert critical["percent"]["delivered_by_hard"] == 0
    assert critical["percent"]["recovered_by_hard"] == 50
    assert critical["percent"]["wait_to_hard_replay"] == 75
    assert r["regions"]["ordinary"]["percent"]["delivered_final"] == 0
