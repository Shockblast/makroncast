"""Small synthetic unit tests for pure cooker helpers (no game assets)."""

import unittest

from cook.mcmd2 import _bits_v3, _group_runs


class CookUnitsTest(unittest.TestCase):
    def test_mcmd2_bits_v3(self):
        self.assertEqual(_bits_v3(b"\x01"), b"\x00\x01")
        self.assertEqual(_bits_v3(b"\x12\x34\x56\x78"),
                         b"\x34\x12\x78\x56")

    def test_mcmd2_group_runs(self):
        groups = _group_runs(["a0", "a1", "b0", "a2"])
        self.assertEqual(groups, [("a", [0, 1]), ("a", [3]), ("b", [2])])

    def test_mcmd2_group_runs_single(self):
        self.assertEqual(_group_runs(["idle0", "idle1", "idle2"]),
                         [("idle", [0, 1, 2])])


if __name__ == "__main__":
    unittest.main()
