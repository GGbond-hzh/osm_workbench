"""Run and independently check the real CLI's opt-in road-reference scores.

Local only; no Git or network operations. Each run uses a fresh output directory.
"""
from __future__ import annotations
import argparse
import html
import json
from pathlib import Path
import subprocess
import sys

from quality_validation import sha256, utc_timestamp, validate_snapshot, write_json


def run(args):
    source = args.input.resolve(strict=True)
    cli = args.cli.resolve(strict=True)
    at = utc_timestamp(args.at)
    manifests = [p.resolve(strict=True) for p in args.manifest]
    out = args.output_dir.resolve()
    source_hash, cli_hash = sha256(source), sha256(cli)
    out.mkdir(parents=True, exist_ok=False)
    runs = []
    reference_hashes = {}
    for index, path in enumerate(manifests, 1):
        config = json.loads(path.read_text(encoding="utf-8-sig"))["roadReference"]
        if config.get("scoreAccuracy") is not True:
            raise ValueError("Manifest must explicitly enable roadReference.scoreAccuracy")
        digest = sha256(path)
        for cell in config.get("regions", [config]):
            reference = (path.parent / cell["path"]).resolve(strict=True)
            reference_hashes[str(reference)] = sha256(reference)
        report_path = out / f"run-{index}.json"
        command = [str(cli), str(source), "--quality-profile", "roads", "--quality-at", at,
                   "--quality-evidence", str(path), "--quality-report", str(report_path)]
        print(json.dumps({"state": "running", "toleranceMeters": config["toleranceMeters"],
                          "manifest": str(path)}, ensure_ascii=False), flush=True)
        process = subprocess.run(command, capture_output=True, timeout=args.timeout, check=False)
        (out / f"run-{index}.stdout.log").write_bytes(process.stdout)
        (out / f"run-{index}.stderr.log").write_bytes(process.stderr)
        if process.returncode:
            raise ValueError(f"CLI failed ({process.returncode}); inspect {out / f'run-{index}.stderr.log'}")
        root = json.loads(report_path.read_text(encoding="utf-8"))
        if root.get("rulesVersion") != "osm-quality-5-reference":
            raise ValueError("CLI did not enable reference accuracy mode")
        current = root["current"]
        validate_snapshot(current)
        if current["evaluatedAtUtc"] != at:
            raise ValueError("CLI ignored the fixed evaluation time")
        roads = current["externalEvidence"]["roadComparison"]
        if current["accuracyEvidence"].get("absoluteTruthVerified") is not False:
            raise ValueError("Report must not claim surveyed truth")
        if current["externalEvidence"]["manifestSha256"] != digest:
            raise ValueError("Manifest changed during evaluation")
        for cell in roads.get("regions", [roads]):
            if reference_hashes[str(Path(cell["referenceFilePath"]).resolve())] != cell["fileSha256"]:
                raise ValueError("Reference digest disagrees with the CLI")
        row = {"toleranceMeters": roads["toleranceMeters"], "report": report_path.name,
               "reportSha256": sha256(report_path), "command": command,
               "dimensionScores": [d["score"] for d in current["dimensions"]], "total": current["total"],
               "roadComparison": roads, "provisional": current["provisional"]}
        runs.append(row)
        print(json.dumps({"state": "checked", "toleranceMeters": row["toleranceMeters"],
                          "dimensionScores": row["dimensionScores"], "total": row["total"]}), flush=True)
    if sha256(source) != source_hash or sha256(cli) != cli_hash:
        raise ValueError("Input or executable changed during evaluation")
    if any(sha256(Path(path)) != digest for path, digest in reference_hashes.items()):
        raise ValueError("Reference changed during evaluation")
    result = {"format": "osm-reference-scoring-validation", "version": 1,
              "source": str(source), "sourceSha256": source_hash, "cliSha256": cli_hash,
              "evaluatedAtUtc": at, "absoluteTruthVerified": False, "runs": runs}
    write_json(out / "validation.json", result)
    def number(value):
        return "N/A" if value is None else f"{value:.2f}"
    rows = "".join(f'<tr><td>{r["toleranceMeters"]:g} m</td>'
                   + "".join(f'<td>{number(s)}</td>' for s in r["dimensionScores"])
                   + f'<td>{number(r["total"])}</td><td><a href="{r["report"]}">完整 JSON</a></td></tr>'
                   for r in runs)
    details = ""
    for r in runs:
        road = r["roadComparison"]
        coverage = road.get("inputRoadCoverage", {})
        details += f'<h2>{r["toleranceMeters"]:g} 米容差</h2><p>参照长度：{road["referenceLengthMeters"]/1000:,.2f} km；'
        details += f'可评估 OSM 道路：{road.get("assessedOsmLengthMeters",road["osmLengthMeters"])/1000:,.2f} km；'
        details += f'匹配长度：{road["matchedOsmLengthMeters"]/1000:,.2f} km。</p>'
        details += f'<p>分块：{road.get("regionCount",1)}；参考道路被 OSM 覆盖：{number(road["referenceCoveragePercent"])}%。</p>'
        if coverage:
            details += f'<p>图幅范围覆盖当前筛选道路：{number(coverage["coveredPercent"])}%；'
            details += f'图幅范围外道路：{coverage["outsideCoverageLengthMeters"]/1000:,.2f} km。此数不是行政区面积覆盖率。</p>'
        details += f'<p>{html.escape(road["limitations"])}</p>'
    page = '''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>湖北道路参照评分验证</title>
<style>body{font:16px/1.7 "Microsoft YaHei",sans-serif;color:#20314b;max-width:1100px;margin:36px auto;padding:0 24px}
table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}th,td{border:1px solid #ccd5df;padding:12px}th{background:#edf3fa}
.note{padding:18px;background:#fff4dd;border-left:4px solid #d89926}code{overflow-wrap:anywhere}</style>
<h1>湖北 OSM：天地图道路参照符合率</h1>
<p class="note">准确性分数已经采用外部道路参照，并参与四维加权总分。
该分数反映声明道路类型、覆盖范围和容差下的几何符合程度；不代表全部地物或实地真值准确率。</p>
<p>评分公式：准确性 = 匹配的 OSM 道路长度 ÷ 可评估 OSM 道路长度 × 100%。
分块按长度汇总；方向差 ≤30°，采样步长 5 米，反向视为同向。
20/50/100 米是项目对比参数，不是国家标准精度或该数据标称精度。</p>
<table><tr><th>容差</th><th>完整性</th><th>准确性（参照）</th><th>一致性</th><th>时效性</th><th>参考总分</th><th>明细</th></tr>'''
    page += rows + "</table>" + details
    page += '''<h2>解释范围</h2><p>已按预先配置的机动车道路类型筛选，步道、内部服务道路、农用路等默认排除。
该宽泛筛选不代表双方等级已一一对应。完整性、一致性和时效性仍评价整份输入，因此总分属于范围受限的参考分。</p>
<p>天地图参照比例尺 1:25万；2019-12-13 为元数据修改日期，观测日期未知。
CGCS2000 按 EPSG:4490 解释后使用精度未知的近似操作转换至 WGS84。
地图概括、双向道路表达、时间变化和邻近道路误匹配都可能影响符合率；未匹配不自动证明 OSM 错误。</p>
<p>原坐标与路径合法性检查保存在各份 JSON 的 accuracyEvidence.intrinsicRuleChecks 中，未与外部参照分数混合平均。</p>'''
    page += f'<p>评价时点：{html.escape(at)}；输入 SHA-256：<code>{source_hash}</code>。</p></html>'
    with (out / "湖北道路参照评分报告.html").open("x", encoding="utf-8") as stream:
        stream.write(page)
    print(json.dumps({"state": "complete", "output": str(out)}, ensure_ascii=False), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--manifest", required=True, type=Path, action="append")
    parser.add_argument("--at", required=True)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--timeout", default=1800, type=int)
    try:
        run(parser.parse_args())
        return 0
    except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        print(f"Reference scoring failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
