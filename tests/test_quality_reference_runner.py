"""Reference run finalization checks path handling, file hashes and report output."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

scripts = Path(__file__).resolve().parents[1] / "scripts"
sys.path.insert(0, str(scripts))
spec = importlib.util.spec_from_file_location("run_reference_scoring", scripts / "run_reference_scoring.py")
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class ReferenceRunTests(unittest.TestCase):
    def test_success_finalizes_hash_audit_and_both_reports(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source, cli, reference, manifest = [root / p for p in ("source.pbf", "cli.exe", "road.geojson", "manifest.json")]
            source.write_bytes(b"unchanged test source")
            cli.write_bytes(b"fake CLI; subprocess is mocked")
            reference.write_text("{}", encoding="utf-8")
            manifest.write_text(json.dumps({"roadReference": {"scoreAccuracy": True,
                "path": reference.name, "toleranceMeters": 100}}), encoding="utf-8")
            out = root / "results"
            args = argparse.Namespace(input=source, cli=cli, manifest=[manifest],
                at="2026-11-22T00:00:00Z", output_dir=out, timeout=10)
            roads = {"toleranceMeters": 100, "referenceLengthMeters": 100,
                "osmLengthMeters": 100, "matchedOsmLengthMeters": 50,
                "referenceCoveragePercent": 50, "limitations": "<unsafe source text>",
                "referenceFilePath": str(reference), "fileSha256": runner.sha256(reference)}
            # Scoring arithmetic has its own tests. This test isolates run orchestration.
            def fake_cli(command, **kwargs):
                report = {"rulesVersion": "osm-quality-5-reference", "current": {
                    "evaluatedAtUtc": "2026-11-22T00:00:00.000Z",
                    "accuracyEvidence": {"absoluteTruthVerified": False},
                    "externalEvidence": {"manifestSha256": runner.sha256(manifest), "roadComparison": roads},
                    "dimensions": [{"score": s} for s in (60, 50, 90, 20)], "total": 57.5, "provisional": True}}
                Path(command[-1]).write_text(json.dumps(report), encoding="utf-8")
                return types.SimpleNamespace(returncode=0, stdout=b"ok", stderr=b"")
            with mock.patch.object(runner.subprocess, "run", side_effect=fake_cli), \
                    mock.patch.object(runner, "validate_snapshot"):
                runner.run(args)
            audit = json.loads((out / "validation.json").read_text(encoding="utf-8"))
            self.assertEqual(audit["sourceSha256"], runner.sha256(source))
            self.assertEqual(len(audit["runs"]), 1)
            page = (out / "湖北道路参照评分报告.html").read_text(encoding="utf-8")
            self.assertIn("&lt;unsafe source text&gt;", page)
            self.assertNotIn("<unsafe source text>", page)
            with self.assertRaises(FileExistsError):
                runner.run(args)


if __name__ == "__main__":
    unittest.main()
