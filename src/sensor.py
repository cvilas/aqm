"""
Blocking I2C driver for the Sensirion SEN66 air quality sensor.

Protocol: 16-bit commands, and 16-bit data words each followed by a CRC-8.
Reference: docs/sen66/PS_DS_SEN6x.pdf and third_party/sen66/sen66_i2c.c

Not thread-safe: a command and its response are separate bus transactions, so
calls must not overlap. Methods raise OSError on bus errors, and read methods
raise ValueError on a CRC mismatch.
"""

import struct
import time

from smbus2 import SMBus, i2c_msg

_ADDRESS = 0x6B

_CMD_START_MEASUREMENT = 0x0021
_CMD_STOP_MEASUREMENT = 0x0104
_CMD_GET_DATA_READY = 0x0202
_CMD_READ_VALUES = 0x0300
_CMD_SET_AMBIENT_PRESSURE = 0x6720
_CMD_DEVICE_RESET = 0xD304

_COMMAND_DELAY_S = 0.02
_RESET_DELAY_S = 1.2
_START_DELAY_S = 1.1  # first data is ready after this

_PRESSURE_RANGE_HPA = (700, 1200)

# Measured values in wire order: name, scale divisor, 'value unavailable' marker
_FIELDS = (
    ("pm1_0", 10, 0xFFFF),  # ug/m3
    ("pm2_5", 10, 0xFFFF),  # ug/m3
    ("pm4_0", 10, 0xFFFF),  # ug/m3
    ("pm10_0", 10, 0xFFFF),  # ug/m3
    ("humidity", 100, 0x7FFF),  # %RH
    ("temperature", 200, 0x7FFF),  # deg C
    ("voc_index", 10, 0x7FFF),
    ("nox_index", 10, 0x7FFF),
    ("co2", 1, 0xFFFF),  # ppm
)
_WIRE_FORMAT = ">4H4hH"


def _crc8(data: bytes) -> int:
    """CRC-8 with polynomial 0x31 and initial value 0xFF."""
    crc = 0xFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc << 1) ^ (0x31 if crc & 0x80 else 0)
            crc &= 0xFF
    return crc


def _strip_crc(raw: bytes) -> bytes:
    """Verify and remove the CRC that follows every 2 data bytes."""
    data = bytearray()
    for i in range(0, len(raw), 3):
        word = raw[i : i + 2]
        if _crc8(word) != raw[i + 2]:
            raise ValueError(f"SEN66 CRC mismatch in word {i // 3}")
        data += word
    return bytes(data)


def _decode(data: bytes) -> dict[str, float | None]:
    """Convert measured values from wire format. Unavailable values are None."""
    return {
        name: None if raw == unavailable else raw if divisor == 1 else round(raw / divisor, 2)
        for (name, divisor, unavailable), raw in zip(
            _FIELDS, struct.unpack(_WIRE_FORMAT, data), strict=True
        )
    }


class SEN66:
    def __init__(self, bus: int = 1) -> None:
        self._bus = SMBus(bus)

    def start(self) -> None:
        """Reset the sensor and start measuring. Clears the ambient pressure setting."""
        self._write(_CMD_DEVICE_RESET, delay_s=_RESET_DELAY_S)
        self._write(_CMD_START_MEASUREMENT, delay_s=_START_DELAY_S)

    def is_data_ready(self) -> bool:
        return bool(self._query(_CMD_GET_DATA_READY, n_words=1)[1])

    def read(self) -> dict[str, float | None]:
        """Return the latest measurement, keyed by the names in _FIELDS."""
        return _decode(self._query(_CMD_READ_VALUES, n_words=len(_FIELDS)))

    def set_ambient_pressure(self, pressure_hpa: int) -> None:
        """Set the pressure for CO2 compensation, clamped to the supported 700-1200 hPa."""
        low, high = _PRESSURE_RANGE_HPA
        value = struct.pack(">H", max(low, min(high, pressure_hpa)))
        self._write(_CMD_SET_AMBIENT_PRESSURE, value + bytes([_crc8(value)]))

    def close(self) -> None:
        try:
            self._write(_CMD_STOP_MEASUREMENT)
        finally:
            self._bus.close()

    def _write(self, command: int, payload: bytes = b"", delay_s: float = _COMMAND_DELAY_S) -> None:
        self._bus.i2c_rdwr(i2c_msg.write(_ADDRESS, struct.pack(">H", command) + payload))
        time.sleep(delay_s)

    def _query(self, command: int, n_words: int) -> bytes:
        self._write(command)
        response = i2c_msg.read(_ADDRESS, n_words * 3)
        self._bus.i2c_rdwr(response)
        return _strip_crc(bytes(response))
