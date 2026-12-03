"""Offline provenance and parameter sensitivity checks; Python 3.10+, stdlib only.

This is a validation aid for osm_cli, not an external ground-truth evaluator.
PBF field numbers follow openstreetmap/OSM-binary's fileformat/osmformat.proto.
"""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import zlib

MAX_BLOB = 32 * 1024 * 1024
UTC = dt.timezone.utc


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def varint(data: bytes, offset: int) -> tuple[int, int]:
    value = 0
    for shift in range(0, 70, 7):
        if offset >= len(data):
            raise ValueError("Truncated protobuf varint")
        byte = data[offset]
        offset += 1
        if shift == 63 and byte > 1:
            raise ValueError("Protobuf varint exceeds 64 bits")
        value |= (byte & 127) << shift
        if not byte & 128:
            return value, offset
    raise ValueError("Invalid protobuf varint")


def fields(data: bytes):
    offset = 0
    while offset < len(data):
        key, offset = varint(data, offset)
        number, wire = key >> 3, key & 7
        if not 0 < number < 2**29:
            raise ValueError("Invalid protobuf field number")
        if wire == 0:
            value, offset = varint(data, offset)
        elif wire in (1, 2, 5):
            if wire == 2:
                size, offset = varint(data, offset)
            else:
                size = 8 if wire == 1 else 4
            end = offset + size
            if end > len(data):
                raise ValueError("Truncated protobuf field")
            value, offset = data[offset:end], end
        else:
            raise ValueError("Unsupported protobuf wire type")
        yield number, wire, value


def single(items, number, wire, default=None):
    found = [(w, v) for n, w, v in items if n == number]
    if len(found) > 1 or (found and found[0][0] != wire):
        raise ValueError(f"Invalid or duplicate field {number}")
    return found[0][1] if found else default


def read_exact(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("Truncated PBF header")
    return data


def pbf_header(path: Path) -> dict:
    """Read the first block only. Header claims are not independently verified."""
    with path.open("rb") as stream:
        size = struct.unpack(">I", read_exact(stream, 4))[0]
        if not 0 < size < 64 * 1024:
            raise ValueError("PBF BlobHeader size outside supported limits")
        header = list(fields(read_exact(stream, size)))
        if single(header, 1, 2) != b"OSMHeader":
            raise ValueError("First PBF block must be OSMHeader")
        blob_size = single(header, 3, 0, 0)
        if not 0 < blob_size <= MAX_BLOB:
            raise ValueError("PBF Blob size outside supported limits")
        blob = list(fields(read_exact(stream, blob_size)))
    payloads = [(n, w, v) for n, w, v in blob if n in (1, 3, 4, 5, 6, 7)]
    if len(payloads) != 1 or payloads[0][1] != 2:
        raise ValueError("PBF Blob must contain exactly one payload")
    compression, _, payload = payloads[0]
    if compression == 1:
        raw = payload
    elif compression == 3:
        declared = single(blob, 2, 0, 0)
        if not 0 < declared <= MAX_BLOB:
            raise ValueError("Invalid PBF raw_size")
        decoder = zlib.decompressobj()
        raw = decoder.decompress(payload, declared + 1)
        if len(raw) != declared or not decoder.eof or decoder.unused_data or decoder.unconsumed_tail:
            raise ValueError("PBF zlib stream or raw_size mismatch")
    else:
        raise ValueError("Header compression unsupported; only raw/zlib are accepted")
    items = list(fields(raw))
    text = lambda n: single(items, n, 2, b"").decode("utf-8")
    result = {
        "writingProgram": text(16), "sourceClaim": text(17),
        "replicationBaseUrlClaim": text(34),
        "requiredFeatures": [v.decode("utf-8") for n, w, v in items if n == 4 and w == 2],
        "optionalFeatures": [v.decode("utf-8") for n, w, v in items if n == 5 and w == 2],
        "snapshotIndependentlyVerified": False, "extractionStrategy": "unknown",
        "limitations": ["Only the first PBF block was inspected; this is not full-file format validation.",
                        "Header metadata are file claims; hash identifies bytes, not authenticity.",
                        "Bounding box is not the extraction polygon; filename is not snapshot evidence.",
                        "No missing-reference cause is inferred and no quality penalty is removed."],
    }
    seconds = single(items, 32, 0)
    if seconds is not None:
        seconds = seconds if seconds < 2**63 else seconds - 2**64
        result["replicationTimestampUtcClaim"] = (dt.datetime(1970, 1, 1, tzinfo=UTC)
                                                   + dt.timedelta(seconds=seconds)).isoformat().replace("+00:00", "Z")
    result["replicationSequenceClaim"] = single(items, 33, 0)
    bbox = single(items, 1, 2)
    if bbox is not None:
        box = list(fields(bbox))
        coords = []
        for number in (1, 4, 2, 3):
            value = single(box, number, 0)
            if value is None:
                raise ValueError("Incomplete PBF HeaderBBox")
            coords.append(((value >> 1) ^ -(value & 1)) / 1e9)
        west, south, east, north = coords
        if not (-180 <= west <= east <= 180 and -90 <= south <= north <= 90):
            raise ValueError("Invalid PBF HeaderBBox coordinates")
        result["bboxWsenClaim"] = coords
    return result


def utc_timestamp(value: str) -> str:
    if not re.fullmatch(r"\d{4}-\d{2}-\d{2}T[0-2]\d:[0-5]\d:[0-5]\d(?:\.\d{1,3})?(?:Z|[+-](?:[01]\d|2[0-3]):[0-5]\d)", value):
        raise ValueError("Evaluation time must include seconds and an explicit timezone")
    at = dt.datetime.fromisoformat(value.replace("Z", "+00:00")).astimezone(UTC)
    return at.isoformat(timespec="milliseconds").replace("+00:00", "Z")


def finite_number(value, positive=False):
    if type(value) not in (int, float) or not math.isfinite(value) or (positive and value <= 0):
        raise ValueError("Expected a finite" + (" positive" if positive else "") + " number")
    return float(value)


def weighted_total(dimensions: list, weights: list) -> float:
    if len(dimensions) != 4 or len(weights) != 4:
        raise ValueError("Exactly four dimensions/weights are required")
    weights = [finite_number(w, positive=True) for w in weights]
    scale = max(weights)
    weights = [w / scale for w in weights]
    if any(w == 0 for w in weights):
        raise ValueError("Weights underflow after normalization")
    used, terms = [], []
    for dimension, weight in zip(dimensions, weights):
        if type(dimension.get("available")) is not bool:
            raise ValueError("Dimension availability must be a boolean")
        if dimension["available"]:
            score = finite_number(dimension.get("score"))
            if not 0 <= score <= 100:
                raise ValueError("Score outside 0..100")
            used.append(weight)
            terms.append(score * weight)
    if not used:
        raise ValueError("No available dimensions")
    return math.fsum(terms) / math.fsum(used)


def weight_scenarios(dimensions: list, baseline: list) -> list:
    scenarios = [("configured", baseline), ("equal", [1.0] * 4)]
    # One-at-a-time +/-20%, not an exhaustive search or empirically optimal weights.
    for i in range(4):
        for factor in (0.8, 1.2):
            weights = list(baseline)
            weights[i] *= factor
            scenarios.append((f"dimension-{i + 1}-x{factor}", weights))
    return [{"scenario": name, "weights": weights, "total": weighted_total(dimensions, weights)}
            for name, weights in scenarios]


def validate_snapshot(current: dict):
    """Check exported counters without relying on the CLI's display rounding."""
    def count(value):
        if type(value) is not int or value < 0:
            raise ValueError("Counts must be non-negative integers")
        return value

    elements, timestamps, future = [count(current[k]) for k in
                                   ("elementCount", "timestampCount", "futureTimestampCount")]
    buckets = [count(current["ageDistribution"][k]) for k in
               ("recent", "intermediate", "old", "future", "unknown")]
    if not elements or not future <= timestamps <= elements or sum(buckets) != elements:
        raise ValueError("Element/time counts are inconsistent")
    if sum(buckets[:4]) != timestamps or buckets[3] != future:
        raise ValueError("Age buckets disagree with timestamp coverage")
    dimensions = current["dimensions"]
    if any(not d["available"] and d["score"] is not None for d in dimensions):
        raise ValueError("An unassessed dimension must have a null score")
    weights = [d["weight"] for d in dimensions]
    total = weighted_total(dimensions, weights)
    if abs(total - finite_number(current["total"])) > 1e-8:
        raise ValueError("CLI total differs from independently recomputed total")
    if current["availableDimensions"] != sum(d["available"] for d in dimensions):
        raise ValueError("Available dimension count mismatch")
    reference_accuracy = current.get("accuracyEvidence", {}).get("kind") == "reference-road-conformance"
    for index, dimension in enumerate(dimensions[:3]):
        if index == 1 and reference_accuracy:
            roads = current["externalEvidence"]["roadComparison"]
            denominator = finite_number(roads.get("assessedOsmLengthMeters", roads["osmLengthMeters"]))
            matched = finite_number(roads["matchedOsmLengthMeters"])
            assessed = roads["osmAgreementPercent"] is not None
            if (not roads["scoreAccuracyRequested"] or not current["externalEvidence"]["affectsRuleTotal"]
                    or dimension["available"] != assessed or dimension["metrics"]):
                raise ValueError("Reference accuracy mode or availability is inconsistent")
            if assessed:
                if denominator <= 0 or not 0 <= matched <= denominator + 1e-6:
                    raise ValueError("Invalid matched/assessed reference lengths")
                score = 100 * matched / denominator
                if (abs(score - dimension["score"]) > 1e-8
                        or abs(score - roads["osmAgreementPercent"]) > 1e-8):
                    raise ValueError("Reference accuracy differs from length-weighted agreement")
            continue
        scores = []
        for metric in dimension["metrics"]:
            checked, failed = count(metric["checked"]), count(metric["failed"])
            if failed > checked:
                raise ValueError("Failed count exceeds checked count")
            if checked:
                score = 100 * (1 - failed / checked)
                if abs(score - finite_number(metric["score"])) > 1e-8:
                    raise ValueError("Metric score disagrees with its counts")
                scores.append(score)
            elif metric["score"] is not None:
                raise ValueError("An unassessed metric must have a null score")
        if dimension["available"] != bool(scores):
            raise ValueError("Dimension availability disagrees with metrics")
        if scores and abs(math.fsum(scores) / len(scores) - dimension["score"]) > 1e-8:
            raise ValueError("Dimension score disagrees with its metrics")
    if dimensions[3]["available"] != bool(timestamps):
        raise ValueError("Timeliness availability disagrees with time coverage")
    if "referenceDiagnostics" in current:
        diagnostic = current["referenceDiagnostics"]
        categories = diagnostic["categories"]
        if len(categories) != 4 or diagnostic["causeVerified"] is not False:
            raise ValueError("Unsupported reference diagnostics")
        for category in categories:
            checked, missing = count(category["checked"]), count(category["missing"])
            samples = category["missingSamples"]
            if missing > checked or len(samples) != min(missing, 20):
                raise ValueError("Invalid reference diagnostic counts or sample limit")
            if category["samplesTruncated"] is not (missing > len(samples)):
                raise ValueError("Invalid reference sample truncation flag")
            if any(not isinstance(s[k], str) or not re.fullmatch(r"-?\d+", s[k])
                   for s in samples for k in ("parentId", "targetId")):
                raise ValueError("Reference sample IDs must be decimal strings")
        refs = dimensions[0]["metrics"][0]
        if (sum(count(c["checked"]) for c in categories) != refs["checked"]
                or sum(count(c["missing"]) for c in categories) != refs["failed"]):
            raise ValueError("Reference categories disagree with aggregate counts")


def write_json(path: Path, value):
    # Never silently overwrite user files or a previous validation run.
    with path.open("x", encoding="utf-8") as stream:
        json.dump(value, stream, ensure_ascii=False, indent=2, allow_nan=False)
        stream.write("\n")


def sensitivity(args) -> dict:
    at = utc_timestamp(args.at)
    half_lives = [finite_number(float(v), positive=True) for v in args.half_lives.split(",")]
    if not 1 <= len(half_lives) <= 12 or len(set(half_lives)) != len(half_lives):
        raise ValueError("Specify 1..12 distinct half-lives")
    source, cli = args.input.resolve(strict=True), args.cli.resolve(strict=True)
    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=False)
    source_hash, cli_hash = sha256(source), sha256(cli)
    runs, baseline = [], None
    for index, half_life in enumerate(half_lives):
        report_path = out / f"run-{index + 1}.json"
        command = [str(cli), str(source), "--quality-profile", args.profile,
                   "--quality-at", at, "--quality-half-life-days", str(half_life),
                   "--quality-report", str(report_path)]
        process = subprocess.run(command, capture_output=True, timeout=args.timeout, check=False)
        (out / f"run-{index + 1}.stdout.log").write_bytes(process.stdout)
        (out / f"run-{index + 1}.stderr.log").write_bytes(process.stderr)
        if process.returncode:
            raise ValueError(f"CLI failed ({process.returncode}); inspect {out}")
        root = json.loads(report_path.read_text(encoding="utf-8"))
        if root.get("schemaVersion") != 2 or root.get("rulesVersion") != "osm-quality-4":
            raise ValueError("Unsupported quality report version")
        current = root["current"]
        validate_snapshot(current)
        dimensions = current["dimensions"]
        weights = [d["weight"] for d in dimensions]
        if current["evaluatedAtUtc"] != at or current["freshnessHalfLifeDays"] != half_life:
            raise ValueError("CLI ignored the requested time or half-life")
        if baseline is not None:
            keys = ("elementCount", "timestampCount", "futureTimestampCount", "ageDistribution",
                    "attributeProfile", "requiredTagGroups", "profileElementCount", "externalEvidence", "referenceDiagnostics")
            if any(current[k] != baseline[k] for k in keys) or dimensions[:3] != baseline["dimensions"][:3]:
                raise ValueError("Non-temporal checks changed across half-life runs")
        else:
            baseline = current
        scenarios = weight_scenarios(dimensions, weights)
        totals = [s["total"] for s in scenarios]
        runs.append({"report": report_path.name, "reportSha256": sha256(report_path),
                     "halfLifeDays": half_life, "evaluatedAtUtc": at, "command": command,
                     "dimensionScores": [d["score"] for d in dimensions],
                     "weightScenarios": scenarios, "testedTotalRange": [min(totals), max(totals)]})
    if sha256(source) != source_hash or sha256(cli) != cli_hash:
        raise ValueError("Input or executable changed during validation")
    result = {"format": "osm-quality-sensitivity", "version": 1,
              "source": str(source), "sourceSha256": source_hash, "cliSha256": cli_hash,
              "parameterCalibrationCompleted": False, "externalTruthVerified": False,
              "limitations": ["Sensitivity measures score dependence on chosen parameters, not factual accuracy.",
                              "Weight scenarios reuse fixed dimension scores; each half-life reruns the real CLI.",
                              "No optimal parameters or confidence level can be inferred without reviewed labels.",
                              "OSM edit age is not the time since a real-world survey."], "runs": runs}
    write_json(out / "sensitivity.json", result)
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    header = commands.add_parser("pbf-header", help="Inspect header claims and compute full-file SHA-256")
    header.add_argument("input", type=Path)
    header.add_argument("--output", required=True, type=Path)
    sweep = commands.add_parser("sensitivity", help="Rerun the actual CLI at a fixed evaluation time")
    sweep.add_argument("input", type=Path)
    sweep.add_argument("--cli", required=True, type=Path)
    sweep.add_argument("--at", required=True)
    sweep.add_argument("--profile", choices=("general", "roads", "buildings", "poi"), default="roads")
    sweep.add_argument("--half-lives", default="180,365,730")
    sweep.add_argument("--timeout", type=int, default=600)
    sweep.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "pbf-header":
            path = args.input.resolve(strict=True)
            before = path.stat()
            result = pbf_header(path)
            result.update({"format": "osm-pbf-header-audit", "version": 1,
                           "source": str(path), "fileSize": before.st_size, "sha256": sha256(path)})
            after = path.stat()
            if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
                raise ValueError("Input changed during header audit")
            write_json(args.output, result)
        else:
            if args.timeout <= 0:
                raise ValueError("Timeout must be positive")
            sensitivity(args)
        print("Local validation written; no network or Git operations were performed.")
        return 0
    except (OSError, ValueError, KeyError, TypeError, OverflowError, zlib.error, subprocess.TimeoutExpired) as error:
        print(f"Validation failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
