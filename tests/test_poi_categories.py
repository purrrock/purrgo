#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Категории простого поиска: poi_categories_gen.h должен совпадать с features.csv и poi_categories.csv."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools" / "map-compiler"
sys.path.insert(0, str(TOOLS))

import gen_poi_categories as gen  # noqa: E402

HEADER = "Code;PG_class;STYLE;LOD;Layer;OSM_Tags;Description;Enabled;Icon;SearchCategory\n"
CATS = "Category;Title\nfood;Еда / Food\nfuel;АЗС / Fuel\n"


class PoiCategoriesTest(unittest.TestCase):
    def _generate(self, features_rows: str, cats: str = CATS) -> str:
        with tempfile.TemporaryDirectory() as t:
            f = Path(t) / "features.csv"
            c = Path(t) / "poi_categories.csv"
            f.write_text(HEADER + features_rows, encoding="utf-8")
            c.write_text(cats, encoding="utf-8")
            return gen.generate(str(f), str(c))

    def test_header_is_up_to_date(self) -> None:
        r = subprocess.run([sys.executable, str(TOOLS / "gen_poi_categories.py"), "--check"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_every_poi_code_has_a_category(self) -> None:
        codes = gen.load_code_categories(str(TOOLS / "features.csv"))
        self.assertTrue(codes)
        self.assertEqual(codes[152], gen.EXCLUDED)
        self.assertNotIn(gen.EXCLUDED, [c for k, c in codes.items() if k != 152])

    def test_mask_is_built_from_codes(self) -> None:
        text = self._generate(
            "133;POI_SMALL;S;1;pois;amenity=cafe;a;1;;food\n"
            "149;POI_SMALL;S;1;pois;amenity=pub;b;1;;food\n"
            "145;POI_SMALL;S;1;pois;amenity=fuel;c;1;;fuel\n"
            "152;POI_SMALL;S;1;pois;barrier=*;d;1;;-\n"
            "1;ROAD_MAJOR;S;3;roads;highway=motorway;e;1;;\n")
        self.assertIn("0x0000000000200020ULL", text)   # 133, 149
        self.assertIn("0x0000000000020000ULL", text)   # 145

    def test_errors(self) -> None:
        ok = ("133;P;S;1;pois;amenity=cafe;a;1;;food\n"
              "145;P;S;1;pois;amenity=fuel;c;1;;fuel\n")
        bad = {
            "missing category": ok + "146;P;S;1;pois;highway=bus_stop;x;1;;\n",
            "unknown category": ok + "146;P;S;1;pois;highway=bus_stop;x;1;;bus\n",
            "code in two categories": ok + "133;P;S;1;pois;amenity=pub;x;1;;fuel\n",
            "category on non-poi layer": ok + "1;R;S;3;roads;highway=motorway;x;1;;food\n",
            "category without codes": "133;P;S;1;pois;amenity=cafe;a;1;;food\n",
        }
        for name, rows in bad.items():
            with self.subTest(name), self.assertRaises(gen.CategoryError):
                self._generate(rows)


if __name__ == "__main__":
    unittest.main()
