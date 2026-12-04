"""Validate versioned interchange examples offline. No simulated traffic is produced."""

import hashlib
import json
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator

CONTRACTS = Path(__file__).resolve().parents[1] / "contracts"
SCHEMA_NAMES = (
    "scenario", "point-cloud", "stereo-video", "event", "run-result",
    "frame-record", "queue-stats", "summary",
)
EXAMPLES = {
    "scenario-vobree": "scenario",
    "scenario-webrtc": "scenario",
    "point-cloud": "point-cloud",
    "stereo-video": "stereo-video",
    "event": "event",
    "run-result": "run-result",
    "frame-record": "frame-record",
    "queue-stats": "queue-stats",
    "summary": "summary",
}


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def validator(schema_name):
    schema = read_json(CONTRACTS / "v1" / (schema_name + ".schema.json"))
    return Draft202012Validator(schema)


def example(name):
    return read_json(CONTRACTS / "examples" / (name + ".json"))


class SchemasAndExamples(unittest.TestCase):
    def test_schemas_conform_to_draft(self):
        for name in SCHEMA_NAMES:
            with self.subTest(schema=name):
                schema = validator(name).schema
                self.assertEqual(schema["$schema"], Draft202012Validator.META_SCHEMA["$id"])
                Draft202012Validator.check_schema(schema)

    def test_declared_examples_conform(self):
        for name, schema in EXAMPLES.items():
            with self.subTest(example=name):
                instance = example(name)
                validator(schema).validate(instance)
                self.assertEqual(instance["provenance"], "synthetic_fixture")

    def test_same_sbs_contract_accepts_both_prototype_codecs(self):
        for codec in ("h264", "h265"):
            with self.subTest(codec=codec):
                media = example("stereo-video")
                media["codec"] = codec
                validator("stereo-video").validate(media)

    def test_marking_only_control_reuses_fifo_shape(self):
        scenario = example("scenario-webrtc")
        scenario["comparison"] = "B_marked_fifo"
        validator("scenario").validate(scenario)

    def test_size_traces_validate_without_encoded_media_files(self):
        for name in ("point-cloud", "stereo-video"):
            with self.subTest(media=name):
                trace = example("trace/" + name)
                validator(name).validate(trace)
                self.assertEqual(trace["provenance"], "synthetic_trace")
                self.assertEqual(trace["payload_mode"], "trace_only")
                self.assertNotIn("media", trace)
                for frame in trace["frames"]:
                    self.assertNotIn("pack", frame)
                    self.assertNotIn("release_ns", frame)

    def test_numeric_scenarios_allow_fixed_and_per_frame_service_times(self):
        for name in ("vobree", "webrtc"):
            with self.subTest(scenario=name):
                scenario = example("trace/scenario-" + name)
                validator("scenario").validate(scenario)
                timing = scenario["codec_timing"]
                self.assertEqual(timing["release_rule"], "model_from_generation")
                self.assertEqual(timing["encode"]["mode"], "fixed")
                expected = "fixed" if name == "vobree" else "by_source_frame"
                self.assertEqual(timing["decode"]["mode"], expected)
                for stage in ("encode", "decode"):
                    self.assertEqual(timing[stage]["basis"], "estimated")


class RejectedInputs(unittest.TestCase):
    def assert_rejected(self, fixture, field, value):
        instance = example(fixture)
        instance[field] = value
        errors = list(validator(EXAMPLES[fixture]).iter_errors(instance))
        self.assertTrue(errors, f"{fixture} accepted invalid {field}={value!r}")

    def test_wrong_protocol_profile(self):
        self.assert_rejected("scenario-vobree", "profile", example("scenario-webrtc")["profile"])

    def test_comparison_typo(self):
        self.assert_rejected("scenario-webrtc", "comparison", "silent_fallback")

    def test_wrong_codec(self):
        self.assert_rejected("stereo-video", "codec", "octree")

    def test_two_tracks_cannot_stand_for_sbs(self):
        self.assert_rejected("stereo-video", "track_count", 2)

    def test_wrong_layout(self):
        self.assert_rejected("stereo-video", "layout", "mono")

    def test_missing_point_frame_list(self):
        media = example("point-cloud")
        del media["frames"]
        self.assertFalse(validator("point-cloud").is_valid(media))

    def test_unknown_result_status(self):
        self.assert_rejected("run-result", "status", "complete_despite_errors")

    def test_zero_exit_without_results_is_incomplete(self):
        record = example("run-result")
        record.update(status="completed", exit_code=0)
        record.pop("failure_reason", None)
        self.assertFalse(validator("run-result").is_valid(record))

    def test_wrr_requires_both_classes(self):
        scenario = example("scenario-vobree")
        del scenario["network"]["wrr_weights"]
        self.assertFalse(validator("scenario").is_valid(scenario))

    def test_negative_event_time(self):
        self.assert_rejected("event", "sim_time_ns", -1)

    def test_cloud_cannot_emit_stereo_display_slot(self):
        event = example("event")
        event["event_type"] = "display_slot"
        event.pop("tx_frame_id")
        event.pop("source_frame_id")
        event["details"] = {"outcome": "initial_wait"}
        validator("event").validate(event)
        event.update(business="vobree_uplink", direction="uplink")
        self.assertFalse(validator("event").is_valid(event))

    def test_mean_jitter_distinguishes_zero_samples_from_zero_variation(self):
        summary = example("summary")
        observed = {"value": 0, "sample_count": 1}
        summary["mean_frame_jitter_ms"] = observed
        validator("summary").validate(summary)
        observed["sample_count"] = 0
        self.assertFalse(validator("summary").is_valid(summary))

    def test_partial_frame_only_deliverable_for_the_cloud_business(self):
        frame = example("frame-record")
        frame.update(mode="partial", delivered_ns=frame["frame_closed_ns"], source_bytes=8, unit_ids=[0])
        validator("frame-record").validate(frame)
        del frame["unit_ids"]
        frame.update(business="webrtc_stereo_downlink", decode_ready_ns=None, first_display_ns=None)
        self.assertFalse(validator("frame-record").is_valid(frame))

    def test_queue_counters_have_unsigned_units(self):
        self.assert_rejected("queue-stats", "dequeued_wire_bytes", -1)

    def test_codec_cost_cannot_be_negative_or_undocumented(self):
        for key in ("negative_cost", "unknown_basis", "no_source"):
            with self.subTest(case=key):
                scenario = example("trace/scenario-vobree")
                stage = scenario["codec_timing"]["encode"]
                if key == "negative_cost":
                    stage["duration_ns"] = -1
                elif key == "unknown_basis":
                    stage["basis"] = "unknown"
                else:
                    del stage["source_note"]
                self.assertFalse(validator("scenario").is_valid(scenario))

    def test_sbs_cannot_use_independent_point_batch_decoding(self):
        scenario = example("trace/scenario-webrtc")
        scenario["codec_timing"]["decode_granularity"] = "ready_batch"
        self.assertFalse(validator("scenario").is_valid(scenario))


class ScenarioLinks(unittest.TestCase):
    def fixture_bytes(self, reference, base):
        # Only bundled fixtures are inspected. Results of a real study have their own archive.
        path = (base / reference["path"]).resolve()
        self.assertTrue(path.is_relative_to((CONTRACTS / "examples").resolve()))
        data = path.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), reference["sha256"])
        return data

    def test_scenarios_bind_same_business_and_exact_manifest_bytes(self):
        # A schema alone cannot compare an external manifest digest or its business.
        for name in ("scenario-vobree", "scenario-webrtc", "trace/scenario-vobree", "trace/scenario-webrtc"):
            with self.subTest(scenario=name):
                scenario = example(name)
                media = json.loads(self.fixture_bytes(scenario["media_manifest"], CONTRACTS.parent))
                self.fixture_bytes(scenario["endpoint_config"], CONTRACTS.parent)
                self.assertEqual(media["business"], scenario["business"])

    def test_cloud_unit_offsets_address_claimed_bytes(self):
        for frame in example("point-cloud")["frames"]:
            packed = self.fixture_bytes(frame["pack"], CONTRACTS.parent)
            for unit in frame["units"]:
                begin = unit["offset_bytes"]
                end = begin + unit["length_bytes"]
                self.assertLessEqual(end, len(packed))
                self.assertEqual(hashlib.sha256(packed[begin:end]).hexdigest(), unit["sha256"])

    def test_failed_index_references_its_scenario_and_logs(self):
        record = example("run-result")
        artifacts = record["artifacts"]
        base = CONTRACTS / "examples"
        for ref in artifacts.values():
            self.fixture_bytes(ref, base)
        scenario = read_json(base / artifacts["scenario_snapshot"]["path"])
        for key in ("business", "scenario_id", "comparison"):
            self.assertEqual(scenario[key], record[key])

    def test_sbs_fixture_uses_one_full_width_pair(self):
        media = example("stereo-video")
        self.fixture_bytes(media["media"], CONTRACTS.parent)
        left, right = (media["eye_rects"][eye] for eye in ("left", "right"))
        self.assertEqual(left["x_px"], 0)
        self.assertEqual(left["width_px"], right["x_px"])
        self.assertEqual(right["x_px"] + right["width_px"], media["encoded_width_px"])
        for rect in (left, right):
            self.assertEqual(rect["y_px"], 0)
            self.assertEqual(rect["height_px"], media["encoded_height_px"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
