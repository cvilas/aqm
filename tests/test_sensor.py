import struct
import unittest

from src.sensor import _crc8, _decode, _strip_crc


class SensorTest(unittest.TestCase):
    def test_crc(self) -> None:
        self.assertEqual(_crc8(b"\xbe\xef"), 0x92)  # example in Sensirion datasheets
        self.assertEqual(_strip_crc(b"\xbe\xef\x92"), b"\xbe\xef")
        with self.assertRaises(ValueError):
            _strip_crc(b"\xbe\xef\x93")

    def test_decode(self) -> None:
        data = struct.pack(">4H4hH", 12, 34, 56, 0xFFFF, 4567, -1000, 1000, 0x7FFF, 650)
        expected = {
            "pm1_0": 1.2,
            "pm2_5": 3.4,
            "pm4_0": 5.6,
            "pm10_0": None,
            "humidity": 45.67,
            "temperature": -5.0,
            "voc_index": 100.0,
            "nox_index": None,
            "co2": 650,
        }
        self.assertEqual(_decode(data), expected)


if __name__ == "__main__":
    unittest.main()
