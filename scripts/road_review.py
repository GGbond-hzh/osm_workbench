"""Build auditable road-review bundles and import human decisions (stdlib only).

Inputs must be clipped WGS84 GeoJSON. Candidates never count as accepted truth.
Units are OSM way records, not unique named roads; metrics describe the sample.
"""
from __future__ import annotations
import argparse
import collections
import csv
import hashlib
import html
import json
import math
from pathlib import Path
import re
import sys
import unicodedata

RADIUS = 6371008.8
STATES = {"pending", "correct", "incorrect", "unknown"}
EDITABLE = ["matched_reference_id", "position_status", "name_status", "reviewer",
            "evidence_source", "evidence_date", "reason"]
FIXED = ["batch_id", "sample_id", "osm_id", "osm_highway", "osm_name", "osm_ref", "stratum",
         "candidate_state", "candidate_ids", "candidate_name_hint", "candidate_support_percent",
         "candidate_mean_distance_m", "population_in_stratum", "sample_in_stratum"]


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def read_json(path, limit=128 * 1024 * 1024):
    if Path(path).stat().st_size > limit:
        raise ValueError("JSON exceeds size limit")
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def save(path, value):
    with Path(path).open("x", encoding="utf-8") as f:
        json.dump(value, f, ensure_ascii=False, indent=2, allow_nan=False)


def safe_cell(value):
    value = str(value)
    return "'" + value if value.lstrip().startswith(("=", "+", "-", "@")) else value


def csv_write(path, rows):
    with Path(path).open("x", encoding="utf-8-sig", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=FIXED + EDITABLE)
        writer.writeheader()
        writer.writerows(rows)


def normalize(value):
    # No removal of 路/街/大道 suffixes or automatic translations/aliases.
    return "".join(unicodedata.normalize("NFKC", str(value or "")).casefold().split())


def lines(geometry):
    if geometry.get("type") == "LineString":
        values = [geometry["coordinates"]]
    elif geometry.get("type") == "MultiLineString":
        values = geometry["coordinates"]
    else:
        raise ValueError("Only LineString/MultiLineString are supported")
    if not values:
        raise ValueError("Empty road geometry")
    for line in values:
        if len(line) < 2:
            raise ValueError("Road line needs two points")
        for p in line:
            if (len(p) < 2 or any(type(v) not in (int, float) or not math.isfinite(v) for v in p[:2])
                    or not -180 <= p[0] <= 180 or not -75 <= p[1] <= 75):
                raise ValueError("Invalid road coordinates")
    return values


def feature_id(properties, side):
    value = properties.get("osm_id") if side == "osm" else properties.get("ID")
    if value is None or isinstance(value, bool) or not re.fullmatch(r"-?\d+", str(value)):
        raise ValueError(f"{side} road requires an exact integer ID (decimal string preferred)")
    return f"{side}:{value}"


def load_roads(path, side, policy):
    data = read_json(path)
    if data.get("type") != "FeatureCollection" or "crs" in data:
        raise ValueError("Inputs must be RFC7946 WGS84 FeatureCollections without crs")
    if len(data["features"]) > 30000:
        raise ValueError("Too many roads; reduce study area")
    kept, excluded, seen = [], collections.Counter(), set()
    for feature in data["features"]:
        props = feature["properties"]
        ident = feature_id(props, side)
        if ident in seen:
            raise ValueError(f"Duplicate feature ID {ident}; merge parts before review")
        seen.add(ident)
        key = str(props.get("highway") or "") if side == "osm" else str(props.get("GB") or "")
        allowed = policy["osmHighways"] if side == "osm" else policy["referenceCodes"]
        if key not in allowed:
            excluded[key or "(missing)"] += 1
            continue
        line_values = lines(feature["geometry"])
        # Require actual clipping rather than silently sampling outside the declared scope.
        w, s, e, n = policy["coverage"]
        if any(not w-1e-7 <= p[0] <= e+1e-7 or not s-1e-7 <= p[1] <= n+1e-7
               for line in line_values for p in line):
            raise ValueError("Input road extends outside study area; clip inputs first")
        kept.append({"id": ident, "name": str(props.get("name" if side == "osm" else "NAME") or ""),
                     "ref": str(props.get("ref" if side == "osm" else "RN") or ""),
                     "class": key, "geometry": feature["geometry"]})
    return sorted(kept, key=lambda r: r["id"]), dict(excluded)


def validate_policy(policy):
    if policy.get("format") != "osm-road-review-policy" or policy.get("version") != 1:
        raise ValueError("Unsupported review policy")
    b = policy["coverage"]
    if (len(b) != 4 or any(type(v) not in (int, float) or not math.isfinite(v) for v in b)
            or not -180 <= b[0] < b[2] <= 180 or not -75 <= b[1] < b[3] <= 75
            or b[2]-b[0] > 1 or b[3]-b[1] > 1):
        raise ValueError("Review scope must be local, <=1 degree each axis")
    for name in ("osmHighways", "referenceCodes"):
        if not policy.get(name) or any(not isinstance(v, str) or not v for v in policy[name]):
            raise ValueError("Explicit nonempty class eligibility lists required")
    if not 2 <= policy["candidateRadiusMeters"] <= 200 or not 1 <= policy["sampleStepMeters"] <= 50:
        raise ValueError("Invalid candidate radius or sample step")
    if type(policy["samplePerStratum"]) is not int or not 1 <= policy["samplePerStratum"] <= 100:
        raise ValueError("samplePerStratum must be 1..100")
    threshold = policy.get("positionAcceptanceMeters")
    if threshold is not None and (type(threshold) not in (int, float) or not math.isfinite(threshold)
                                  or threshold <= 0 or not policy.get("positionRule", "").strip()):
        raise ValueError("Position acceptance needs a positive threshold and documented rule")


class Matcher:
    def __init__(self, references, policy):
        self.policy = policy
        w, s, e, n = policy["coverage"]
        self.cx, self.cy = (w+e)/2, (s+n)/2
        self.radius = policy["candidateRadiusMeters"]
        self.cell = max(50, self.radius)
        self.grid = collections.defaultdict(list)
        self.comparisons = 0
        self.samples = 0
        entries = 0
        for road in references:
            for a, b in self.segments(road):
                x0, x1 = math.floor((min(a[0], b[0])-self.radius)/self.cell), math.floor((max(a[0], b[0])+self.radius)/self.cell)
                y0, y1 = math.floor((min(a[1], b[1])-self.radius)/self.cell), math.floor((max(a[1], b[1])+self.radius)/self.cell)
                entries += (x1-x0+1)*(y1-y0+1)
                if entries > 2000000:
                    raise ValueError("Reference index too large; reduce scope")
                for x in range(x0,x1+1):
                    for y in range(y0,y1+1):
                        self.grid[x, y].append((road["id"], a, b))
    def project(self, p):
        return ((p[0]-self.cx)*math.pi/180*RADIUS*math.cos(self.cy*math.pi/180),
                (p[1]-self.cy)*math.pi/180*RADIUS)
    def segments(self, road):
        for line in lines(road["geometry"]):
            for pa, pb in zip(line, line[1:]):
                a, b = self.project(pa), self.project(pb)
                if math.dist(a, b) > 1e-6:
                    yield a, b
    def candidates(self, road, reference_lookup):
        support = collections.defaultdict(float)
        weighted = collections.defaultdict(float)
        length = 0
        sample_count = 0
        for a, b in self.segments(road):
            dx, dy = b[0]-a[0], b[1]-a[1]
            size = math.hypot(dx, dy)
            count = math.ceil(size/self.policy["sampleStepMeters"])
            sample_count += count
            self.samples += count
            if sample_count > 10000:
                raise ValueError("Road sampling too large; split study area")
            if self.samples > 2000000:
                raise ValueError("Total road sampling exceeds limit; reduce scope")
            length += size
            for i in range(count):
                p = (a[0]+dx*(i+.5)/count, a[1]+dy*(i+.5)/count)
                best = {}
                for ident, c, d in self.grid.get((math.floor(p[0]/self.cell), math.floor(p[1]/self.cell)), ()):
                    self.comparisons += 1
                    if self.comparisons > 100000000:
                        raise ValueError("Candidate workload exceeds limit; reduce scope")
                    vx, vy = d[0]-c[0], d[1]-c[1]
                    if abs(vx*dx+vy*dy) < .8660254037844386*math.hypot(vx, vy)*size:
                        continue
                    t = max(0, min(1, ((p[0]-c[0])*vx+(p[1]-c[1])*vy)/(vx*vx+vy*vy)))
                    distance = math.hypot(p[0]-c[0]-t*vx, p[1]-c[1]-t*vy)
                    if distance <= self.radius and distance < best.get(ident, math.inf):
                        best[ident] = distance
                for ident, distance in best.items():
                    support[ident] += size/count
                    weighted[ident] += distance*size/count
        candidates = []
        for ident, value in support.items():
            reference = reference_lookup[ident]
            name_hint = ("missing" if not road["name"] or not reference["name"] else
                         "equal-normalized" if normalize(road["name"]) == normalize(reference["name"]) else "different")
            ref_hint = bool(set(re.split(r"[;,；]", normalize(road["ref"]))) &
                            set(re.split(r"[;,；]", normalize(reference["ref"]))) - {""})
            candidates.append({"referenceId": ident, "referenceName": reference["name"],
                               "referenceRef": reference["ref"], "referenceClass": reference["class"],
                               "osmSupportPercent": min(100, 100*value/length),
                               "supportedMeanDistanceMeters": weighted[ident]/value,
                               "nameHint": name_hint, "routeNumberHint": ref_hint})
        candidates.sort(key=lambda c: (-c["osmSupportPercent"], -int(c["routeNumberHint"]),
                                      c["supportedMeanDistanceMeters"], c["referenceId"]))
        return candidates[:3]


def build_bundle(osm_path, reference_path, policy_path, provenance_path, out):
    if Path(out).exists():
        raise FileExistsError("Review output directory already exists")
    sources = {"osm": osm_path, "reference": reference_path, "policy": policy_path, "provenance": provenance_path}
    input_hashes = {k: digest(v) for k,v in sources.items()}
    batch_id = hashlib.sha256(json.dumps(input_hashes, sort_keys=True).encode()).hexdigest()
    policy = read_json(policy_path)
    validate_policy(policy)
    provenance = read_json(provenance_path)
    if provenance.get("coverageWsen") != policy["coverage"]:
        raise ValueError("Provenance and policy coverage disagree")
    osm, excluded_osm = load_roads(osm_path, "osm", policy)
    reference, excluded_reference = load_roads(reference_path, "reference", policy)
    if not osm or not reference:
        raise ValueError("No eligible roads on one side")
    lookup = {r["id"]: r for r in reference}
    matcher = Matcher(reference, policy)
    candidates = []
    for road in osm:
        ranked = matcher.candidates(road, lookup)
        state = "no-candidate" if not ranked else "single-candidate" if len(ranked) == 1 else "multiple-candidates"
        candidates.append({"osmId": road["id"], "class": road["class"], "state": state, "candidates": ranked})
    strata = collections.defaultdict(list)
    for candidate in candidates:
        strata[candidate["class"] + "/" + candidate["state"]].append(candidate)
    rows = []
    for stratum, values in sorted(strata.items()):
        values.sort(key=lambda v: hashlib.sha256((str(policy["seed"])+"/"+v["osmId"]).encode()).hexdigest())
        selected = values[:policy["samplePerStratum"]]
        for item in selected:
            road = next(r for r in osm if r["id"] == item["osmId"])
            first = item["candidates"][0] if item["candidates"] else {}
            row = dict(zip(FIXED, [
                batch_id,
                hashlib.sha256((str(policy["seed"])+"/"+road["id"]).encode()).hexdigest()[:24],
                road["id"], road["class"], road["name"], road["ref"], stratum, item["state"],
                ";".join(c["referenceId"] for c in item["candidates"]), first.get("nameHint", ""),
                str(round(first["osmSupportPercent"], 3)) if first else "",
                str(round(first["supportedMeanDistanceMeters"], 3)) if first else "", str(len(values)), str(len(selected))]))
            row = {k: safe_cell(v) for k, v in row.items()}
            row.update({k: "" for k in EDITABLE})
            row.update(position_status="pending", name_status="pending")
            rows.append(row)
    if any(digest(v) != input_hashes[k] for k,v in sources.items()):
        raise ValueError("An input changed while candidates were generated")
    bundle = {"format": "osm-road-review-bundle", "version": 1, "batchId": batch_id,
              "policy": policy, "provenance": provenance, "inputHashes": input_hashes,
              "populationUnit": "clipped-osm-way-record", "eligibleOsm": len(osm), "eligibleReference": len(reference),
              "excludedOsmByClass": excluded_osm, "excludedReferenceByClass": excluded_reference,
              "osmRoads": osm, "referenceRoads": reference, "candidates": candidates, "sampleRows": rows,
              "limitations": ["Class lists define coarse eligibility, not a one-to-one class equivalence.",
                  "Candidates and normalized-name hints are not accepted truth; all initial labels are pending.",
                  "One reference may match multiple OSM way fragments or parallel carriageways.",
                  "Seeded sampling is uniform without replacement inside highway/candidate-state strata.",
                  "Sample percentages are not population estimates or province-wide accuracy.",
                  "Source dates, scale and coordinate-operation uncertainty remain in provenance."]}
    out = Path(out)
    out.mkdir(parents=True, exist_ok=False)
    save(out/"bundle.json", bundle)
    save(out/"candidates.json", candidates)
    csv_write(out/"review.csv", rows)
    selected_ids = {row["osm_id"] for row in rows}
    map_features = []
    for road in osm + reference:
        if road["id"].startswith("osm:") and road["id"] not in selected_ids:
            continue
        map_features.append({"type": "Feature", "properties": {k: v for k, v in road.items() if k != "geometry"},
                             "geometry": road["geometry"]})
    save(out/"review-map.geojson", {"type": "FeatureCollection", "features": map_features})
    # Freeze content hash separately; import checks this before using any decisions.
    (out/"bundle.sha256").write_text(digest(out/"bundle.json")+"\n", encoding="ascii")
    return bundle


def summarize(bundle_path, review_path, out):
    bundle_path, review_path, out = Path(bundle_path), Path(review_path), Path(out)
    if digest(bundle_path) != bundle_path.with_suffix(".sha256").read_text(encoding="ascii").strip():
        raise ValueError("Bundle content changed; regenerate a separate review bundle")
    bundle = read_json(bundle_path)
    if bundle.get("format") != "osm-road-review-bundle" or bundle.get("version") != 1:
        raise ValueError("Unsupported bundle")
    validate_policy(bundle["policy"])
    expected = {row["sample_id"]: row for row in bundle["sampleRows"]}
    if len(expected) != len(bundle["sampleRows"]):
        raise ValueError("Duplicate sample IDs in bundle")
    totals = {kind: collections.Counter({s: 0 for s in STATES}) for kind in ("position", "name")}
    strata = collections.defaultdict(lambda: {kind: collections.Counter({s: 0 for s in STATES}) for kind in totals})
    reference_ids = {r["id"] for r in bundle["referenceRoads"]}
    reviewed = set()
    decisions = []
    with review_path.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        if reader.fieldnames != FIXED + EDITABLE:
            raise ValueError("Review CSV header changed")
        for row in reader:
            if None in row or any(v is None for v in row.values()):
                raise ValueError("Malformed CSV row")
            ident = row["sample_id"]
            if ident in reviewed or ident not in expected:
                raise ValueError("Unknown or duplicate review sample")
            reviewed.add(ident)
            original = expected[ident]
            def unchanged(key):
                if row[key] == original[key]:
                    return True
                if key in ("candidate_support_percent", "candidate_mean_distance_m") and row[key] and original[key]:
                    try:
                        return math.isfinite(float(row[key])) and float(row[key]) == float(original[key])
                    except ValueError:
                        return False
                return False
            if any(not unchanged(k) for k in FIXED):
                raise ValueError("Immutable sample/candidate columns changed")
            statuses = [row[k+"_status"] for k in totals]
            if any(value not in STATES for value in statuses):
                raise ValueError("Invalid review status")
            if row["matched_reference_id"] and row["matched_reference_id"] not in reference_ids:
                raise ValueError("Selected reference ID is outside bundle")
            if any(value != "pending" for value in statuses):
                if not all(row[k].strip() for k in ("reviewer", "evidence_source", "reason")):
                    raise ValueError("Every reviewed row needs reviewer, evidence source and reason")
                if row["evidence_date"] and not re.fullmatch(r"\d{4}-\d{2}-\d{2}", row["evidence_date"]):
                    raise ValueError("Evidence date must be YYYY-MM-DD or blank when unknown")
                if row["evidence_date"]:
                    import datetime
                    datetime.date.fromisoformat(row["evidence_date"])
            if row["position_status"] in ("correct", "incorrect"):
                if bundle["policy"].get("positionAcceptanceMeters") is None:
                    raise ValueError("Position acceptance threshold/rule has not been configured")
            if "correct" in statuses and not row["matched_reference_id"]:
                raise ValueError("A correct label requires an identified reference road")
            for kind in totals:
                state = row[kind+"_status"]
                totals[kind][state] += 1
                strata[row["stratum"]][kind][state] += 1
            decisions.append({key: row[key] for key in
                ("sample_id", "osm_id", "osm_name", "matched_reference_id", *EDITABLE[1:])})
    if reviewed != set(expected):
        raise ValueError("CSV must preserve every sampled row; use pending for unfinished items")
    metrics = {}
    for kind, counts in totals.items():
        decided = counts["correct"] + counts["incorrect"]
        metrics[kind] = {"counts": dict(counts), "decidable": decided,
                         "samplePassPercent": 100*counts["correct"]/decided if decided else None,
                         "decidableSamplePercent": 100*decided/len(expected) if expected else None}
    result = {"format": "osm-road-review-results", "version": 1,
              "bundleSha256": digest(bundle_path), "reviewsSha256": digest(review_path),
              "populationUnit": bundle["populationUnit"], "eligibleOsm": bundle["eligibleOsm"],
              "sampleSize": len(expected), "metrics": metrics,
              "perStratum": {k: {kind: dict(v) for kind, v in value.items()} for k, value in strata.items()},
              "allReviewsCompleted": all(not counts["pending"] for counts in totals.values()),
              "provinceInferenceSupported": False, "independentlyAuditedTruth": False,
              "positionRule": bundle["policy"].get("positionRule"),
              "positionAcceptanceMeters": bundle["policy"].get("positionAcceptanceMeters"),
              "decisions": decisions,
              "reviewers": sorted({row["reviewer"] for row in decisions if row["reviewer"]}),
              "limitations": bundle["limitations"], "provenance": bundle["provenance"]}
    out.mkdir(parents=True, exist_ok=False)
    save(out/"review-results.json", result)
    content = '<!doctype html><meta charset="utf-8"><title>道路样本核验结果</title>'
    content += '<style>body{font:16px sans-serif;max-width:950px;margin:40px auto;line-height:1.8}td,th{border:1px solid #ccc;padding:10px}table{border-collapse:collapse}</style>'
    content += '<h1>道路样本核验结果</h1><p>单位为裁剪后的 OSM 路径记录。候选匹配不自动计为正确。以下是可判定样本的审核通过比例，未推断湖北全省准确率。</p>'
    content += '<p><strong>位置可判定 '+str(metrics["position"]["decidable"])+' / '+str(len(expected))+'；名称可判定 '+str(metrics["name"]["decidable"])+' / '+str(len(expected))+'。通过比例只描述可判定子集，不代表全部抽样记录。</strong></p>'
    content += '<p>审核记录填写人：'+html.escape('；'.join(result["reviewers"]) or '尚无')+'。填写审核状态包括“无法判断”，不代表全部事实已查明，也不等同于实地测量。</p>'
    content += '<table><tr><th>指标</th><th>正确</th><th>错误</th><th>无法判断</th><th>待审核</th><th>可判定样本通过比例</th><th>可判定样本占比</th></tr>'
    for kind, label in (("position", "位置"), ("name", "名称")):
        m = metrics[kind]; c = m["counts"]
        percentage = lambda v: f'{v:.2f}%' if v is not None else 'N/A（尚无可判定样本）'
        content += f'<tr><td>{label}</td><td>{c["correct"]}</td><td>{c["incorrect"]}</td><td>{c["unknown"]}</td><td>{c["pending"]}</td><td>{percentage(m["samplePassPercent"])}</td><td>{percentage(m["decidableSamplePercent"])}</td></tr>'
    content += '</table><p>分层抽样中各层抽样比例可能不同；以上为已审核样本的原始比例，不是加权总体估计，也未提供总体置信区间。未知和待审核均未当作错误或正确。</p>'
    content += '<h2>来源及局限</h2><pre style="white-space:pre-wrap">'+html.escape(json.dumps(bundle["provenance"],ensure_ascii=False,indent=2))+'</pre>'
    content += '<h2>逐条结论与证据</h2><p>官方网页发布日期、参考文件修改日期和实地观测日期应分别解读。具体日期含义见逐条理由和原始证据。</p><table><tr><th>OSM / 名称</th><th>位置 / 名称状态</th><th>对应参考</th><th>审核依据</th></tr>'
    for row in decisions:
        content += '<tr><td>'+html.escape(row["osm_id"]+' / '+row["osm_name"])+'</td><td>'+html.escape(row["position_status"]+' / '+row["name_status"])+'</td><td>'+html.escape(row["matched_reference_id"])+'</td><td style="overflow-wrap:anywhere">'+html.escape(row["reason"])+ '<br>'+html.escape(row["evidence_source"])+'</td></tr>'
    content += '</table>'
    (out/"review-results.html").write_text(content, encoding="utf-8")
    return result


def review_page(bundle_path, output):
    bundle_path, output = Path(bundle_path), Path(output)
    if digest(bundle_path) != bundle_path.with_suffix(".sha256").read_text(encoding="ascii").strip():
        raise ValueError("Bundle content changed")
    bundle = read_json(bundle_path)
    validate_policy(bundle["policy"])
    ids = {row["osm_id"] for row in bundle["sampleRows"]}
    data = {"rows": bundle["sampleRows"], "policy": bundle["policy"], "columns": FIXED+EDITABLE,
            "fixed": FIXED, "editable": EDITABLE, "reference": bundle["referenceRoads"],
            "osm": [road for road in bundle["osmRoads"] if road["id"] in ids],
            "candidates": [row for row in bundle["candidates"] if row["osmId"] in ids]}
    payload = json.dumps(data, ensure_ascii=False, allow_nan=False).replace("<", "\\u003c").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")
    template = Path(__file__).with_name("road_review_page.html").read_text(encoding="utf-8")
    with output.open("x", encoding="utf-8") as f:
        f.write(template.replace("__ROAD_REVIEW_DATA__", payload))
    return {"samples": len(data["rows"]), "output": str(output)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare = commands.add_parser("prepare")
    for key in ("osm", "reference", "policy", "provenance"):
        prepare.add_argument("--"+key, type=Path, required=True)
    prepare.add_argument("--output-dir", type=Path, required=True)
    review = commands.add_parser("summarize")
    review.add_argument("--bundle", type=Path, required=True)
    review.add_argument("--reviews", type=Path, required=True)
    review.add_argument("--output-dir", type=Path, required=True)
    page = commands.add_parser("page")
    page.add_argument("--bundle", type=Path, required=True)
    page.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        if args.command == "prepare":
            result = build_bundle(args.osm,args.reference,args.policy,args.provenance,args.output_dir)
            print(json.dumps({"eligibleOsm":result["eligibleOsm"],"eligibleReference":result["eligibleReference"],
                              "samples":len(result["sampleRows"]),"output":str(args.output_dir)},ensure_ascii=False))
        elif args.command == "summarize":
            result = summarize(args.bundle,args.reviews,args.output_dir)
            print(json.dumps({"sampleSize":result["sampleSize"],"metrics":result["metrics"]},ensure_ascii=False))
        else:
            print(json.dumps(review_page(args.bundle,args.output),ensure_ascii=False))
        return 0
    except (ValueError,OSError,KeyError,TypeError,OverflowError,csv.Error) as error:
        print(f'Review failed: {error}',file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
