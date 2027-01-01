#!/usr/bin/env python3
"""cpu_reservation_list.py on a made-up image: the holders found, a reservation outside every function reported, and the
words that only look like one left alone."""
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpu_reservation_list as tool  # noqa: E402

BASE = 0x82000000
LWARX, LDARX, STWCX, STDCX = 0x7D404828, 0x7D4048A8, 0x7D40492D, 0x7D4049AD
LWZX, NOP, BLR = 0x7D40482E, 0x60000000, 0x4E800020


class Reservations(unittest.TestCase):
    def test_words(self):
        self.assertTrue(all(tool.is_reservation(w) for w in (LWARX, LDARX, STWCX, STDCX)))
        self.assertFalse(any(tool.is_reservation(w) for w in (LWZX, NOP, BLR, 0x00000028)))

    def test_holders_and_outside(self):
        words = [NOP, LWARX, STWCX, BLR,  # 82000000
                 LWZX, BLR,  # 82000010
                 LDARX, STDCX, BLR,  # 82000018
                 LWARX]  # 82000024: in no function
        image = struct.pack(f'>{len(words)}I', *words)
        functions = {BASE: range(BASE, BASE + 0x10, 4), BASE + 0x10: range(BASE + 0x10, BASE + 0x18, 4),
                     BASE + 0x18: range(BASE + 0x18, BASE + 0x24, 4)}
        holders, outside = tool.reservations(image, functions, [(0, image)])
        self.assertEqual(holders, [BASE, BASE + 0x18])
        self.assertEqual(outside, [BASE + 0x24])

    def test_sections_bound_the_scan(self):
        image = struct.pack('>4I', NOP, BLR, LWARX, BLR)
        self.assertEqual(tool.reservations(image, {BASE: (BASE, BASE + 4)}, [(0, image[:8])]), ([], []))
        self.assertEqual(tool.reservations(image, {BASE: (BASE, BASE + 4)}, [(8, image[8:])]), ([], [BASE + 8]))


if __name__ == '__main__':
    unittest.main()
