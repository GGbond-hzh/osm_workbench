"""Validation of untrusted metadata, scoring arithmetic and non-destructive writes."""
import importlib.util
import argparse
import copy
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock
import zlib

SPEC = importlib.util.spec_from_file_location(
    "quality_validation", Path(__file__).resolve().parents[1] / "scripts/quality_validation.py")
qa = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(qa)


def vi(value):
    result = bytearray()
    while value > 127:
        result.append((value & 127) | 128)
        value >>= 7
    return bytes(result + bytes([value]))


def field(number, value):
    if isinstance(value, bytes):
        return vi(number * 8 + 2) + vi(len(value)) + value
    return vi(number * 8) + vi(value)


def fileblock(payload, compressed=False):
    blob = (field(2, len(payload)) + field(3, zlib.compress(payload))) if compressed else field(1, payload)
    header = field(1, b"OSMHeader") + field(3, len(blob))
    return struct.pack(">I", len(header)) + header + blob


class QualityValidationTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / "test.pbf"

    def test_raw_and_zlib_header_with_signed_bbox(self):
        def zz(n):
            return (n << 1) ^ (n >> 63)
        bbox = b"".join(field(i, zz(n * 10**9)) for i, n in enumerate((-2, 3, 5, -4), 1))
        data = (field(1, bbox) + field(4, b"OsmSchema-V0.6") + field(16, b"test-writer")
                + field(32, 1790454171) + field(33, 796) + field(34, b"https://example.invalid/updates"))
        for compressed in (False, True):
            self.path.write_bytes(fileblock(data, compressed) + b"not-inspected-body")
            result = qa.pbf_header(self.path)
            self.assertEqual(result["bboxWsenClaim"], [-2, -4, 3, 5])
            self.assertEqual(result["replicationTimestampUtcClaim"], "2026-09-26T20:22:51Z")
            self.assertEqual(result["replicationSequenceClaim"], 796)
            self.assertEqual(result["extractionStrategy"], "unknown")
            self.assertFalse(result["snapshotIndependentlyVerified"])

    def test_missing_snapshot_is_not_inferred_from_filename(self):
        self.path = self.path.with_name("hubei-260926.osm.pbf")
        self.path.write_bytes(fileblock(field(16, b"writer")))
        self.assertNotIn("replicationTimestampUtcClaim", qa.pbf_header(self.path))

    def test_bad_or_ambiguous_headers_fail(self):
        oversized = struct.pack(">I", 65536)
        wrong_type = field(1, b"OSMData") + field(3, 1)
        payload = field(16, b"writer")
        duplicate = field(1, payload) + field(3, zlib.compress(payload))
        bad_zlib = field(2, len(payload) - 1) + field(3, zlib.compress(payload))
        unsupported = field(2, 1) + field(7, b"x")
        data = [b"", b"\0\0\0", oversized, fileblock(payload)[:-1],
                struct.pack(">I", len(wrong_type)) + wrong_type + b"x"]
        for blob in (duplicate, bad_zlib, unsupported):
            header = field(1, b"OSMHeader") + field(3, len(blob))
            data.append(struct.pack(">I", len(header)) + header + blob)
        data.append(fileblock(field(32, 1) + field(32, 2)))
        data.append(fileblock(field(1, field(1, 0))))  # Incomplete bbox.
        for item in data:
            with self.subTest(item=item[:30]):
                self.path.write_bytes(item)
                with self.assertRaises(ValueError):
                    qa.pbf_header(self.path)

    def test_protobuf_bounds(self):
        for data in (b"\x80", b"\x80" * 10, b"\xff" * 9 + b"\x02", b"\x00", b"\x0a\x02a", b"\x0b"):
            with self.subTest(data=data), self.assertRaises(ValueError):
                list(qa.fields(data))

    def test_fixed_time_requires_timezone_and_valid_calendar(self):
        self.assertEqual(qa.utc_timestamp("2026-10-31T08:00:00+08:00"), "2026-10-31T00:00:00.000Z")
        self.assertEqual(qa.utc_timestamp("2026-10-31T00:00:00.123Z"), "2026-10-31T00:00:00.123Z")
        for value in ("2026-10-31", "2026-10-31T00:00:00", "2026-02-30T00:00:00Z", "2026-10-31T00:00:00+99:00",
                      "2026-10-31T00:00:00+00:99", "2026-10-31T24:00:00Z"):
            with self.subTest(value=value), self.assertRaises(ValueError):
                qa.utc_timestamp(value)

    def test_totals_match_known_weighting_and_na_renormalization(self):
        dimensions = [{"available": True, "score": s} for s in (60, 100, 90, 20)]
        self.assertAlmostEqual(qa.weighted_total(dimensions, [.4, .25, .2, .15]), 70)
        dimensions[3] = {"available": False, "score": None}
        self.assertAlmostEqual(qa.weighted_total(dimensions, [.4, .25, .2, .15]), 67 / .85)
        self.assertAlmostEqual(qa.weighted_total(dimensions, [1e306] * 4), 250 / 3)
        for weights in ([1, 2], [0, 1, 1, 1], [float("nan")] * 4, [True] * 4, [1e308, 1e-308, 1, 1]):
            with self.subTest(weights=weights), self.assertRaises(ValueError):
                qa.weighted_total(dimensions, weights)
        dimensions[0]["score"] = float("inf")
        with self.assertRaises(ValueError):
            qa.weighted_total(dimensions, [1] * 4)

    def test_scenarios_do_not_modify_original_weights(self):
        dimensions = [{"available": True, "score": s} for s in (60, 100, 90, 20)]
        weights = [.4, .25, .2, .15]
        scenarios = qa.weight_scenarios(dimensions, weights)
        self.assertEqual(len(scenarios), 10)
        self.assertEqual(weights, [.4, .25, .2, .15])
        self.assertEqual(scenarios[1]["total"], 67.5)
        self.assertLess(scenarios[-1]["total"], scenarios[0]["total"])

    def test_existing_file_cannot_be_overwritten_even_if_used_as_input(self):
        self.path.write_bytes(fileblock(field(16, b"test-writer")))
        before = self.path.read_bytes()
        self.assertEqual(qa.main(["pbf-header", str(self.path), "--output", str(self.path)]), 1)
        self.assertEqual(self.path.read_bytes(), before)
        output = self.path.with_suffix(".json")
        self.assertEqual(qa.main(["pbf-header", str(self.path), "--output", str(output)]), 0)
        self.assertEqual(json.loads(output.read_text())["sha256"], qa.sha256(self.path))
        self.assertEqual(qa.main(["pbf-header", str(self.path), "--output", str(output)]), 1)

    def snapshot(self):
        dimensions = [{"available": True, "score": 100, "weight": w,
                       "metrics": [{"checked": 3, "failed": 0, "score": 100}]}
                      for w in (.4, .25, .2, .15)]
        dimensions[3].update(score=50, metrics=[])
        return {"elementCount": 3, "timestampCount": 3, "futureTimestampCount": 0,
                "ageDistribution": {"recent": 3, "intermediate": 0, "old": 0, "future": 0, "unknown": 0},
                "availableDimensions": 4, "dimensions": dimensions, "total": 92.5,
                "evaluatedAtUtc": "2026-11-13T00:00:00.000Z", "freshnessHalfLifeDays": 365,
                "attributeProfile": "roads", "requiredTagGroups": ["name|ref"],
                "profileElementCount": 1, "externalEvidence": {},
                "referenceDiagnostics": {"causeVerified": False, "categories": [
                    {"checked": 3 if i == 0 else 0, "missing": 0,
                     "missingSamples": [], "samplesTruncated": False} for i in range(4)]}}

    def test_snapshot_rejects_inconsistent_counters_and_rounded_totals(self):
        good = self.snapshot()
        qa.validate_snapshot(good)
        changes = [("elementCount", 4), ("timestampCount", 2), ("futureTimestampCount", 1),
                   ("availableDimensions", 3), ("total", 92.6)]
        for key, value in changes:
            current = copy.deepcopy(good)
            current[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                qa.validate_snapshot(current)
        current = copy.deepcopy(good)
        current["referenceDiagnostics"]["categories"][0]["missing"] = 1
        with self.assertRaises(ValueError):
            qa.validate_snapshot(current)

    def test_reference_score_uses_assessed_length_and_rejects_count_average(self):
        current = self.snapshot()
        current["accuracyEvidence"] = {"kind": "reference-road-conformance"}
        current["dimensions"][1].update(score=25, metrics=[])
        current["total"] = 73.75
        current["externalEvidence"] = {"affectsRuleTotal": True, "roadComparison": {
            "scoreAccuracyRequested": True, "matchedOsmLengthMeters": 50,
            "osmLengthMeters": 300, "assessedOsmLengthMeters": 200, "osmAgreementPercent": 25}}
        qa.validate_snapshot(current)
        current["externalEvidence"]["roadComparison"]["osmAgreementPercent"] = 50
        with self.assertRaisesRegex(ValueError, "length-weighted"):
            qa.validate_snapshot(current)

    def test_sweep_fails_when_cli_ignores_time_and_preserves_existing_run(self):
        self.path.write_bytes(b"input data")
        cli = Path(self.temp.name) / "fake-cli.exe"
        cli.write_bytes(b"placeholder, never executed")
        args = argparse.Namespace(input=self.path, cli=cli, at="2026-11-13T00:00:00Z", profile="roads",
                                  half_lives="180,365", timeout=10, output_dir=Path(self.temp.name) / "runs")

        def fake_run(command, **kwargs):
            current = self.snapshot()
            current["freshnessHalfLifeDays"] = float(command[command.index("--quality-half-life-days") + 1])
            qa.write_json(Path(command[-1]), {"schemaVersion": 2, "rulesVersion": "osm-quality-4", "current": current})
            return argparse.Namespace(returncode=0, stdout=b"test log", stderr=b"")

        with mock.patch.object(qa.subprocess, "run", side_effect=fake_run) as process:
            result = qa.sensitivity(args)
            self.assertEqual(process.call_count, 2)
            self.assertEqual(len(result["runs"]), 2)
            self.assertFalse(result["parameterCalibrationCompleted"])
            self.assertFalse(result["externalTruthVerified"])
            with self.assertRaises(FileExistsError):
                qa.sensitivity(args)
        args.output_dir = Path(self.temp.name) / "wrong-time"
        args.at = "2026-11-14T00:00:00Z"
        with mock.patch.object(qa.subprocess, "run", side_effect=fake_run), self.assertRaises(ValueError):
            qa.sensitivity(args)
        self.assertFalse((args.output_dir / "sensitivity.json").exists())


if __name__ == "__main__":
    unittest.main()
