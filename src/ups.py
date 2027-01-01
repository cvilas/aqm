"""
Blocking driver for the INA219 battery monitor on the Waveshare UPS HAT (C).

Register settings are from the vendor demo, docs/ups/demo.py (16 V, 5 A range).
Methods raise OSError on bus errors.
"""

from smbus2 import SMBus

_ADDRESS = 0x43  # not the INA219 default of 0x40

_REG_CONFIG = 0x00
_REG_BUS_VOLTAGE = 0x02
_REG_CURRENT = 0x04
_REG_CALIBRATION = 0x05

_CALIBRATION = 26868
_CURRENT_LSB_MA = 0.1524
_BUS_VOLTAGE_LSB_V = 0.004

_CONFIG = (
    (0x00 << 13)  # 16 V bus range
    | (0x01 << 11)  # 80 mV shunt range
    | (0x0D << 7)  # bus ADC: 12 bit, 32 samples
    | (0x0D << 3)  # shunt ADC: 12 bit, 32 samples
    | 0x07  # continuous shunt and bus conversion
)

# State of charge is approximated as linear in battery voltage
_EMPTY_V = 3.0
_FULL_V = 4.2


class UPS:
    def __init__(self, bus: int = 1) -> None:
        self._bus = SMBus(bus)
        try:
            self._write(_REG_CALIBRATION, _CALIBRATION)
            self._write(_REG_CONFIG, _CONFIG)
        except OSError:
            self._bus.close()
            raise

    def read(self) -> dict[str, float]:
        # A sharp load can reset the INA219, which zeroes calibration and hence current
        self._write(_REG_CALIBRATION, _CALIBRATION)
        voltage = (self._read(_REG_BUS_VOLTAGE) >> 3) * _BUS_VOLTAGE_LSB_V
        current = self._read(_REG_CURRENT, signed=True) * _CURRENT_LSB_MA
        charge = (voltage - _EMPTY_V) / (_FULL_V - _EMPTY_V)
        return {
            "bus_voltage_v": round(voltage, 3),
            "current_ma": round(current, 1),
            "percent": round(100 * max(0.0, min(1.0, charge)), 1),
        }

    def close(self) -> None:
        self._bus.close()

    def _read(self, register: int, signed: bool = False) -> int:
        data = self._bus.read_i2c_block_data(_ADDRESS, register, 2)
        return int.from_bytes(data, "big", signed=signed)

    def _write(self, register: int, value: int) -> None:
        self._bus.write_i2c_block_data(_ADDRESS, register, list(value.to_bytes(2, "big")))
