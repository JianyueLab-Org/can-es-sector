"""python -X utf8 -m unittest discover -s tools"""
import collections
import tempfile
import unittest
from pathlib import Path

import build_es


class SameNameFixes(unittest.TestCase):
    """Terminal fixes reuse names: MP1 is a fix of both ZPPP and ZUCK."""

    def setUp(self):
        self.sec = build_es.Sector("ZPKM")

    def test_keeps_every_place_of_a_name(self):
        kunming, chongqing = (25.490083, 103.095639), (29.421694, 106.409861)
        self.sec.add_point("MP1", (*kunming, "FIX", ""))
        self.sec.add_point("MP1", (*chongqing, "FIX", ""))
        self.sec.add_point("MP1", (*kunming, "FIX", ""))
        self.assertEqual(self.sec.fix_points(), [("MP1", kunming), ("MP1", chongqing)])

    def test_one_place_with_rounding_noise_is_listed_once(self):
        self.sec.add_point("PM403", (25.737333, 103.312333, "FIX", ""))
        self.sec.add_point("PM403", (25.737340, 103.312340, "FIX", ""))
        self.assertEqual(len(self.sec.fix_points()), 1)


class RunwayPairs(unittest.TestCase):
    R01 = ("01", 30.290417, 104.417528, 25, "---")
    R19 = ("19", 30.323833, 104.433222, 205, "---")
    R11 = ("11", 30.315139, 104.459889, 115, "---")

    def test_two_way_runway_is_paired_once(self):
        self.assertEqual(build_es.runway_pairs("ZUTF", [self.R01, self.R19]), [(self.R01, self.R19)])

    def test_one_way_runway_gets_its_closed_end(self):
        (a, b), = build_es.runway_pairs("ZUTF", [self.R11])
        self.assertEqual((a, b[0], b[3]), (self.R11, "29", 295))
        self.assertAlmostEqual(build_es.dist_km(a[1:3], b[1:3]), 3.8, delta=0.02)

    def test_unknown_single_end_is_left_out(self):
        self.assertEqual(build_es.runway_pairs("ZZZZ", [self.R11]), [])


class TowerVolumes(unittest.TestCase):
    def test_tower_takes_the_volume_named_after_it(self):
        sectors = {"NCA": ("ZSCN_APP", ["ZSCN_APP", "ZSCN_TWR"]), "CNT": ("ZSCN_TWR", [])}
        volumes, holders = build_es.tower_volumes(sectors)
        self.assertEqual(volumes, {"NCA": ["ZSCN_APP"], "CNT": ["ZSCN_TWR"]})
        self.assertEqual(holders, {"CNT": "NCA"})

    def test_split_tower_without_a_volume_stays_empty(self):
        sectors = {"AAT": ("ZBAA_TWR", ["ZBAA_TWR"]), "AATE": ("ZBAA_E_TWR", [])}
        self.assertEqual(build_es.tower_volumes(sectors), ({"AAT": ["ZBAA_TWR"], "AATE": []}, {}))


def tag_types():
    types = collections.OrderedDict()
    for l in build_es.build_tags().splitlines():
        f = l.split(":")
        if f[0] == "TAGTYPE":
            items = types[f[1]] = []
        elif f[0] == "TAGITEM" and f[1] not in ("0", "33"):  # new line, separator
            items.append((int(f[1]), f[7]))
    return types


class TagContent(unittest.TestCase):
    TOPSKY, OWN = "TopSky plugin", "JurinasSector"

    def test_no_item_twice_in_a_tag(self):
        for tag, items in tag_types().items():
            twice = [i for i, n in collections.Counter(items).items() if n > 1]
            self.assertEqual(twice, [], f"tag type {tag}")

    def test_flight_rules_once(self):
        for tag, items in tag_types().items():
            self.assertFalse({(5, self.TOPSKY), (199, self.TOPSKY)} <= set(items), f"tag type {tag}")

    def test_assigned_code_on_a_mismatch_once(self):
        for tag, items in tag_types().items():
            self.assertFalse({(259, self.TOPSKY), (6, self.OWN)} <= set(items), f"tag type {tag}")

    def test_detailed_tag_keeps_every_part_of_the_text(self):
        self.assertLessEqual({(c, self.TOPSKY) for c in (193, 194, 195, 278)}, set(tag_types()["2"]))

    def test_detailed_tag_keeps_the_code_menu(self):
        self.assertIn("TAGITEM:6::0:1:62:81:JurinasSector:0:1:TopSky plugin:TopSky plugin:1", build_es.build_tags())


class ListColumns(unittest.TestCase):
    def test_entry_and_exit_points_use_their_own_items(self):
        with tempfile.TemporaryDirectory() as d:
            src = Path(d) / "Lists.txt"
            src.write_text("SIL\nm_Column:COPN:7:1:126:0:0:1:TopSky plugin:::0:0.0\nEND\n"
                           "SEL\nm_Column:COPX:7:1:44:0:0:1:TopSky plugin:::0:0.0\nEND\n", encoding="utf-8")
            text = build_es.lists_text(src)
        self.assertIn("m_Column:COPN:7:1:10004:", text)
        self.assertIn("m_Column:COPX:7:1:10005:", text)


if __name__ == "__main__":
    unittest.main()
