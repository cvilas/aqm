import unittest
from unittest import mock

from src.main import _SENSOR_TIMEOUT_S, Monitor


class FakeSensor:
    def __init__(self) -> None:
        self.starts = 0
        self.ready = True
        self.error = None
        self.pressure_hpa = None

    def start(self) -> None:
        self.starts += 1
        self.pressure_hpa = None

    def is_data_ready(self) -> bool:
        if self.error:
            raise self.error
        return self.ready

    def read(self) -> dict:
        return {"co2": 500}

    def set_ambient_pressure(self, pressure_hpa: int) -> None:
        if self.error:
            raise self.error
        self.pressure_hpa = pressure_hpa


class MonitorTest(unittest.TestCase):
    def setUp(self) -> None:
        patcher = mock.patch("src.main.time.monotonic", side_effect=lambda: self.now)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.now = 0.0
        self.sensor = FakeSensor()
        self.monitor = Monitor(self.sensor, None, None)
        self.assertEqual(self.monitor.poll()["co2"], 500)

    def test_brief_silence_holds_last_reading(self) -> None:
        self.sensor.ready = False
        self.now += _SENSOR_TIMEOUT_S - 1
        self.assertEqual(self.monitor.poll()["co2"], 500)
        self.assertEqual(self.sensor.starts, 1)

    def test_prolonged_silence_blanks_reading_and_restarts_sensor(self) -> None:
        self.monitor.pressure_hpa = 990
        self.monitor.poll()
        self.sensor.ready = False
        self.now += _SENSOR_TIMEOUT_S + 1
        self.assertNotIn("co2", self.monitor.poll())
        self.assertEqual(self.sensor.starts, 2)
        self.assertEqual(self.sensor.pressure_hpa, 990)  # restored after the reset

    def test_bus_error_is_survived_and_pressure_retried(self) -> None:
        self.monitor.pressure_hpa = 990
        self.sensor.error = OSError(121, "Remote I/O error")
        self.assertEqual(self.monitor.poll()["co2"], 500)
        self.sensor.error = None
        self.monitor.poll()
        self.assertEqual(self.sensor.pressure_hpa, 990)


if __name__ == "__main__":
    unittest.main()
