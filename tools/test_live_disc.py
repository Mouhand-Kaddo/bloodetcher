import unittest

from live_disc import MENU, MENU_AT, SIZE, live_disc


class LiveDisc(unittest.TestCase):
    def test_every_piece_is_in_its_place(self):
        disc = live_disc()
        self.assertEqual(len(disc), SIZE)
        self.assertEqual(disc[510:512], b"\x55\xaa")
        self.assertEqual(disc[MENU_AT : MENU_AT + len(MENU)], MENU)
        self.assertEqual(disc[20 * 2048 + 33 : 20 * 2048 + 38], b".disk")
