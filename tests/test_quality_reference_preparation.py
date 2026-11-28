"""Clipped road preparation must preserve lines and discard only point contacts."""
import copy
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location("prepare_tianditu_reference",
    Path(__file__).resolve().parents[1] / "scripts/prepare_tianditu_reference.py")
prepare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(prepare)


class ClippedReferenceTests(unittest.TestCase):
    def test_collection_retains_every_line_without_changing_input(self):
        line = {"type": "LineString", "coordinates": [[114, 30], [114.1, 30]]}
        source = {"type": "FeatureCollection", "features": [{"type": "Feature", "properties": {"id": "1"},
            "geometry": {"type": "GeometryCollection", "geometries": [line,
                {"type": "Point", "coordinates": [114, 30]},
                {"type": "MultiLineString", "coordinates": [[[114.2, 30], [114.3, 30]]]}]}}]}
        before = copy.deepcopy(source)
        result, counts = prepare.normalize_clipped_roads(source)
        self.assertEqual(source, before)
        self.assertEqual(result["features"][0]["geometry"]["coordinates"],
                         [line["coordinates"], [[114.2, 30], [114.3, 30]]])
        self.assertEqual(counts, {"pointContactsRemoved": 0, "geometryCollectionsFlattened": 1})

    def test_point_only_contact_is_zero_length(self):
        result, counts = prepare.normalize_clipped_roads({"features": [{"geometry": {
            "type": "Point", "coordinates": [114, 30]}}]})
        self.assertEqual(result["features"], [])
        self.assertEqual(counts["pointContactsRemoved"], 1)

    def test_unexpected_polygon_is_rejected(self):
        with self.assertRaises(ValueError):
            prepare.normalize_clipped_roads({"features": [{"geometry": {
                "type": "Polygon", "coordinates": [[[114, 30], [114.1, 30], [114, 30]]]}}]})


if __name__ == "__main__":
    unittest.main()
