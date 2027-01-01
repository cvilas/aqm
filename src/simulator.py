"""Stand-in for the SEN66 driver, for development without hardware."""

import math
import time


class SimulatedSEN66:
    def start(self) -> None:
        pass

    def is_data_ready(self) -> bool:
        return True

    def read(self) -> dict[str, float | None]:
        t = time.monotonic()
        pm = 1 + abs(math.sin(t / 60))
        gas = abs(math.sin(t / 90))
        return {
            "pm1_0": round(3 * pm, 1),
            "pm2_5": round(5 * pm, 1),
            "pm4_0": round(7 * pm, 1),
            "pm10_0": round(10 * pm, 1),
            "humidity": round(45 + 10 * math.sin(t / 300), 1),
            "temperature": round(22 + 2 * math.sin(t / 600), 1),
            "voc_index": round(100 + 50 * gas, 1),
            "nox_index": round(20 + 10 * gas, 1),
            "co2": round(600 + 200 * math.sin(t / 120)),
        }

    def set_ambient_pressure(self, pressure_hpa: int) -> None:
        pass

    def close(self) -> None:
        pass
