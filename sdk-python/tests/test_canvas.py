# SPDX-License-Identifier: MIT
import unittest
from io import BytesIO

from PIL import Image

from cardkit import Canvas, normalize_color


class CanvasTests(unittest.TestCase):
    def test_clear_and_commit_background(self):
        c = Canvas(4, 3)
        c.clear((255, 0, 0, 128))
        frame = c.commit()
        self.assertEqual((frame.width, frame.height), (4, 3))
        self.assertEqual(len(frame.bgra), 4 * 3 * 4)
        # premultiplied: R=255 becomes R*128/255=128; BGRA order is B,G,R,A.
        self.assertEqual(tuple(frame.bgra[0:4]), (0, 0, 128, 128))

    def test_clear_opaque_and_fill_rect(self):
        c = Canvas(8, 6).clear((0, 0, 0, 255)).fill_rect(2, 1, 3, 2, (0, 255, 0, 255))
        frame = c.commit()
        def px(x, y):
            i = (y * 8 + x) * 4
            return tuple(frame.bgra[i:i + 4])
        self.assertEqual(px(0, 0), (0, 0, 0, 255))
        self.assertEqual(px(2, 1), (0, 255, 0, 255))
        self.assertEqual(px(4, 2), (0, 255, 0, 255))
        self.assertEqual(px(5, 2), (0, 0, 0, 255))

    def test_text_draws_visible_pixels(self):
        c = Canvas(160, 48).clear((0, 0, 0, 255))
        before = bytes(c.commit().bgra)
        c.text(4, 4, '12:34', size=28, color=(255, 255, 255, 255))
        after = bytes(c.commit().bgra)
        self.assertNotEqual(before, after)
        changed = sum(1 for i in range(0, len(after), 4) if after[i:i + 4] != before[i:i + 4])
        self.assertGreater(changed, 20)

    def test_image_paste_and_alpha(self):
        # 1x1 opaque blue overlay at (1,1) on transparent canvas.
        overlay = Image.new('RGBA', (1, 1), (0, 0, 255, 255))
        c = Canvas(3, 3).image(1, 1, overlay)
        frame = c.commit()
        i = (1 * 3 + 1) * 4
        self.assertEqual(tuple(frame.bgra[i:i + 4]), (255, 0, 0, 255))  # BGRA: blue=255
        self.assertEqual(tuple(frame.bgra[0:4]), (0, 0, 0, 0))

    def test_image_from_bytes(self):
        buf = BytesIO()
        Image.new('RGBA', (2, 2), (255, 255, 0, 255)).save(buf, format='PNG')
        c = Canvas(2, 2).image(0, 0, buf.getvalue())
        frame = c.commit()
        self.assertEqual(tuple(frame.bgra[0:4]), (0, 255, 255, 255))  # BGRA yellow

    def test_colors_and_validation(self):
        self.assertEqual(normalize_color('#112233'), (17, 34, 51, 255))
        self.assertEqual(normalize_color('#11223344'), (17, 34, 51, 68))
        self.assertEqual(normalize_color((1, 2, 3)), (1, 2, 3, 255))
        with self.assertRaises(ValueError): normalize_color((1, 2))
        self.assertEqual(normalize_color((1, 2, 3), alpha=128), (1, 2, 3, 128))
        with self.assertRaises(ValueError): normalize_color((1, 2, 3), alpha=300)
        with self.assertRaises(ValueError): normalize_color((1, 2, 3), alpha=-1)
        with self.assertRaises(ValueError): Canvas(0, 1)

    def test_alpha_premultiplication_rounding(self):
        c = Canvas(1, 1).clear((100, 50, 25, 128))
        p = c.commit().bgra
        self.assertEqual(tuple(p[:4]), ((25 * 128 + 127) // 255, (50 * 128 + 127) // 255, (100 * 128 + 127) // 255, 128))


if __name__ == '__main__':
    unittest.main()
