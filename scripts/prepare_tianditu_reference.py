"""Prepare existing Tianditu LRDL ZIPs for offline, tiled reference-road scoring.

Requires installed GDAL Python bindings. Does not download, run Git, or change
input ZIPs. The output directory must not already exist. Reference observation
dates remain unknown; 100 m is a configurable project tolerance, not a standard.
"""
from __future__ import annotations

import argparse
import collections
import csv
import hashlib
import json
import math
from pathlib import Path
import sys


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def save(path, value):
    with Path(path).open("x", encoding="utf-8") as stream:
        json.dump(value, stream, ensure_ascii=False, indent=2, allow_nan=False)


def canonical_geometry(geometry):
    def line(coords):
        values = tuple(tuple(p[:2]) for p in coords)
        return min(values, values[::-1])
    obj = json.loads(geometry.ExportToJson())
    if obj["type"] == "LineString":
        return (line(obj["coordinates"]),)
    if obj["type"] == "MultiLineString":
        return tuple(sorted(line(v) for v in obj["coordinates"]))
    raise ValueError("LRDL contains non-linear geometry")


def normalize_clipped_roads(data):
    """Keep road line parts; clipping can also create zero-length point contacts."""
    def parts(geometry):
        kind = geometry.get("type")
        if kind == "LineString":
            return [geometry["coordinates"]]
        if kind == "MultiLineString":
            return geometry["coordinates"]
        if kind == "GeometryCollection":
            return [line for child in geometry["geometries"] for line in parts(child)]
        if kind in ("Point", "MultiPoint"):
            return []  # Tangency to a clipping rectangle contributes no road length.
        raise ValueError(f"Unexpected clipped road geometry: {kind}")
    features, dropped, flattened = [], 0, 0
    for feature in data["features"]:
        geometry = feature["geometry"]
        lines = parts(geometry)
        if not lines:
            dropped += 1
            continue
        flattened += geometry["type"] == "GeometryCollection"
        copied = dict(feature)
        copied["geometry"] = ({"type": "LineString", "coordinates": lines[0]} if len(lines) == 1
                              else {"type": "MultiLineString", "coordinates": lines})
        features.append(copied)
    return {"type": "FeatureCollection", "features": features}, {"pointContactsRemoved": dropped,
            "geometryCollectionsFlattened": flattened}


def prepare(args):
    from osgeo import gdal, ogr, osr
    gdal.UseExceptions()
    ogr.UseExceptions()
    out = args.output_dir.resolve()
    if out.exists():
        raise ValueError("Output directory already exists; use a new task directory")
    audit = json.loads(args.inspection.read_text(encoding="utf-8-sig"))
    policy = json.loads(args.policy.read_text(encoding="utf-8-sig"))
    with args.sheets.open(encoding="utf-8-sig", newline="") as stream:
        sheets = list(csv.DictReader(stream))
    if not sheets or len({r["sheet"] for r in sheets}) != len(sheets):
        raise ValueError("No sheets or duplicate sheet identifiers")
    archives = {Path(r["path"]).name: r for r in audit["archives"]}
    for name in sorted({r["archive"] for r in sheets}):
        if name not in archives or digest(archives[name]["path"]) != archives[name]["sha256"]:
            raise ValueError(f"Archive changed or not inspected: {name}")
    if not policy["osmHighways"] or not policy["referenceCodes"]:
        raise ValueError("Explicit nonempty road class filters are required")
    out.mkdir(parents=True, exist_ok=False)
    cells_dir = out / "regions"
    cells_dir.mkdir()
    source_srs, target_srs = osr.SpatialReference(), osr.SpatialReference()
    source_srs.ImportFromEPSG(4490)
    target_srs.ImportFromEPSG(4326)
    for srs in (source_srs, target_srs):
        srs.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    transform = osr.CoordinateTransformation(source_srs, target_srs)
    gpkg = ogr.GetDriverByName("GPKG").CreateDataSource(str(out / "reference-roads.gpkg"))
    layer = gpkg.CreateLayer("roads", target_srs, ogr.wkbMultiLineString, ["SPATIAL_INDEX=YES"])
    for key in ("sheet", "GB", "RN", "NAME", "source_id"):
        layer.CreateField(ogr.FieldDefn(key, ogr.OFTString))
    counts, duplicates, seen, read_count = collections.Counter(), 0, set(), 0
    layer.StartTransaction()
    for row in sheets:
        tile = row["sheet"]
        archive = Path(archives[row["archive"]]["path"]).as_posix()
        source_path = f"/vsizip/{{/vsizip/{archive}/{tile}.zip}}/{tile}/lrdl.shp"
        data = gdal.OpenEx(source_path, gdal.OF_VECTOR, open_options=["ENCODING=GB18030"])
        source_layer = data.GetLayer(0)
        if source_layer.GetFeatureCount() != int(row["road_records"]):
            raise ValueError(f"Unexpected LRDL record count: {tile}")
        for feature in source_layer:
            read_count += 1
            code = str(feature.GetField("GB"))
            counts[code] += 1
            if code not in policy["referenceCodes"]:
                continue
            geometry = feature.GetGeometryRef().Clone()
            if geometry.IsEmpty() or geometry.Transform(transform) != 0:
                raise ValueError(f"Empty/failed coordinate transformation: {tile}/{feature.GetFID()}")
            key = canonical_geometry(geometry)
            signature = hashlib.sha256(repr(key).encode("ascii")).digest()
            if signature in seen:
                duplicates += 1
                continue
            seen.add(signature)
            record = ogr.Feature(layer.GetLayerDefn())
            for name, value in (("sheet", tile), ("GB", code), ("RN", feature.GetField("RN")),
                                ("NAME", feature.GetField("NAME")), ("source_id", feature.GetField("ID"))):
                record.SetField(name, str(value or ""))
            record.SetGeometry(ogr.ForceToMultiLineString(geometry))
            layer.CreateFeature(record)
        print(json.dumps({"sheet": tile, "read": read_count, "eligibleUnique": len(seen)}), flush=True)
        data = None
    layer.CommitTransaction()
    gpkg = None
    # Split sheets uniformly; the denser grid keeps urban sampling within budget.
    # A 110 m halo exceeds the largest tested matching tolerance (100 m).
    # Read from the merged layer so roads across a sheet seam are available.
    regions = []
    cleanup = collections.Counter()
    for row in sheets:
        w, s, e, n = [float(row[k]) for k in ("west", "south", "east", "north")]
        if e-w != 1.5 or n-s != 1:
            raise ValueError("Expected nominal 1:250,000 sheet bounds")
        for x in range(args.divisions):
            for y in range(args.divisions):
                dx, dy = 1.5/args.divisions, 1/args.divisions
                bounds = [w+x*dx, s+y*dy, w+(x+1)*dx, s+(y+1)*dy]
                lon_margin = 110 / (111195 * math.cos(math.radians((s+n)/2)))
                lat_margin = 110 / 111195
                halo = [bounds[0]-lon_margin, bounds[1]-lat_margin,
                        bounds[2]+lon_margin, bounds[3]+lat_margin]
                ident = f"{row['sheet']}-{x}-{y}"
                destination = cells_dir / f"{ident}.geojson"
                converted = gdal.VectorTranslate(str(destination), str(out / "reference-roads.gpkg"),
                    format="GeoJSON", layers=["roads"], spatFilter=halo,
                    options=["-clipsrc", *map(str, halo)], layerCreationOptions=["RFC7946=YES"])
                if converted is None:
                    raise ValueError(f"Failed to prepare reference region: {ident}")
                converted = None
                data, changes = normalize_clipped_roads(json.loads(destination.read_text(encoding="utf-8")))
                cleanup.update(changes)
                # This is the just-created intermediate, not a user input file.
                destination.write_text(json.dumps(data, ensure_ascii=False, allow_nan=False), encoding="utf-8")
                regions.append({"id": ident, "path": f"regions/{ident}.geojson", "coverage": bounds})
    metadata = {"scaleDenominator": 250000, "referenceObservationDate": None,
        "metadataModifiedDate": "2019-12-13 (not a survey date)",
        "sourceCrsInterpretation": "custom CGCS_2000 WKT interpreted as EPSG:4490",
        "coordinateOperation": "CGCS2000 to WGS84 ballpark; accuracy unknown",
        "roadClassification": "broad motor-road eligibility, not equivalent functional classes",
        "referenceCodes": policy["referenceCodes"], "classificationSources": policy["classificationSources"],
        "matchingHaloMeters": 110, "provinceAreaCoverageVerified": False,
        "toleranceMeaning": "project reference-conformance rule, not source precision or surveyed error"}
    for tolerance in (20, 50, 100):
        save(out / f"manifest-{tolerance}m.json", {"format": "osm-quality-evidence", "version": 1,
            "roadReference": {"source": "用户下载的天地图 1:25万公众版 LRDL，道路参照符合率",
                "observedAt": None, "observationDateStatus": "unknown", "independent": True,
                "crs": "EPSG:4326", "scoreAccuracy": True, "osmHighways": policy["osmHighways"],
                "toleranceMeters": tolerance, "sampleStepMeters": 5, "regions": regions,
                "sourceMetadata": metadata}})
    provenance = {"format": "tianditu-reference-preparation", "version": 1,
        "archives": list(archives.values()), "sheetCount": len(sheets), "regionCount": len(regions),
        "recordsRead": read_count, "referenceCodeCounts": dict(counts), "uniqueEligibleRecords": len(seen),
        "exactDuplicateGeometriesRemoved": duplicates, "sourceMetadata": metadata,
        "clippingCleanup": dict(cleanup),
        "policySha256": digest(args.policy), "gdalVersion": gdal.VersionInfo("--version"),
        "outputs": {p.relative_to(out).as_posix(): digest(p) for p in cells_dir.glob("*.geojson")}}
    for archive in archives.values():
        if digest(archive["path"]) != archive["sha256"]:
            raise ValueError("Source archive changed during processing")
    save(out / "provenance.json", provenance)
    print(json.dumps({"output": str(out), "sheets": len(sheets), "regions": len(regions),
                      "eligibleUnique": len(seen), "duplicates": duplicates}), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inspection", required=True, type=Path)
    parser.add_argument("--sheets", required=True, type=Path)
    parser.add_argument("--policy", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--divisions", type=int, choices=(2, 4), default=4)
    args = parser.parse_args()
    try:
        prepare(args)
        return 0
    except (OSError, ValueError, KeyError, RuntimeError) as error:
        print(f"Preparation failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
