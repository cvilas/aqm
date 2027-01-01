"""
Air quality monitor: reads the sensors at 1 Hz and serves a live web dashboard.

Failure modes and recovery:
  - Sensor error or silence: values go blank, and the sensor is restarted every
    _SENSOR_TIMEOUT_S until it recovers.
  - Pressure fetch error: the last known pressure stays in use, and the fetch is retried.
  - Anything unexpected: the process exits, or stops notifying the systemd
    watchdog, and systemd restarts it (see aqm.service).
"""

import argparse
import asyncio
import contextlib
import logging
import math
import os
import signal
import socket
import time
from datetime import datetime

import aiohttp

from .pressure import fetch_surface_pressure
from .web.server import WebServer

logger = logging.getLogger("aqm")

_SAMPLE_INTERVAL_S = 1
_SENSOR_TIMEOUT_S = 10
# Pressure drifts by a few hPa an hour at most, and each alters CO2 by about 0.1%
_PRESSURE_INTERVAL_S = 60 * 60
_PRESSURE_RETRY_INTERVAL_S = 5 * 60
_DEFAULT_PRESSURE_HPA = 1013  # SEN66 power-on default


class Monitor:
    """Owns the I2C devices. poll() is the only method that uses the bus while running."""

    def __init__(self, sensor, ups, location: tuple[float, float] | None) -> None:
        self._sensor = sensor
        self._ups = ups
        self._location = location
        self._reading: dict = {}
        self._deadline = -math.inf  # restart the sensor if there is no reading by this time
        self._sensor_pressure_hpa = _DEFAULT_PRESSURE_HPA
        self.pressure_hpa = _DEFAULT_PRESSURE_HPA

    def poll(self) -> dict:
        """Return a frame for the dashboard. Blocks on I2C; calls must not overlap.

        Measurements are absent while the sensor is unavailable, and individually
        None until the sensor has warmed up. "ups" is None if it is unavailable.
        """
        try:
            self._poll_sensor()
        except (OSError, ValueError) as exc:
            logger.warning("Sensor error: %s", exc)

        latitude, longitude = self._location or (None, None)
        return {
            "ts": datetime.now().isoformat(timespec="seconds"),
            **self._reading,
            "ups": self._poll_ups(),
            "pressure_hpa": self.pressure_hpa,
            "pressure_lat": latitude,
            "pressure_lon": longitude,
        }

    def close(self) -> None:
        for device in (self._sensor, self._ups):
            if device is not None:
                with contextlib.suppress(OSError):
                    device.close()

    def _poll_sensor(self) -> None:
        if time.monotonic() > self._deadline:
            logger.info("Starting sensor")
            self._reading = {}
            self._deadline = time.monotonic() + _SENSOR_TIMEOUT_S
            self._sensor.start()
            self._sensor_pressure_hpa = _DEFAULT_PRESSURE_HPA
        if self._sensor_pressure_hpa != self.pressure_hpa:
            self._sensor.set_ambient_pressure(self.pressure_hpa)
            self._sensor_pressure_hpa = self.pressure_hpa
        if self._sensor.is_data_ready():
            self._reading = self._sensor.read()
            self._deadline = time.monotonic() + _SENSOR_TIMEOUT_S

    def _poll_ups(self) -> dict | None:
        if self._ups is None:
            return None
        try:
            return self._ups.read()
        except OSError as exc:
            logger.warning("UPS error: %s", exc)
            return None


def _notify_watchdog() -> None:
    """Tell systemd that the process is healthy. No-op when not run by systemd."""
    if address := os.environ.get("NOTIFY_SOCKET"):
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
            sock.sendto(b"WATCHDOG=1", address)


async def _sample_loop(monitor: Monitor, server: WebServer) -> None:
    loop = asyncio.get_running_loop()
    while True:
        start = loop.time()
        server.push(await asyncio.to_thread(monitor.poll))
        _notify_watchdog()
        await asyncio.sleep(max(0, start + _SAMPLE_INTERVAL_S - loop.time()))


async def _pressure_loop(monitor: Monitor, location: tuple[float, float]) -> None:
    while True:
        try:
            monitor.pressure_hpa = await fetch_surface_pressure(*location)
            logger.info("Ambient pressure: %d hPa", monitor.pressure_hpa)
            interval = _PRESSURE_INTERVAL_S
        except (aiohttp.ClientError, asyncio.TimeoutError, KeyError, TypeError, ValueError) as exc:
            logger.warning("Pressure fetch failed, keeping %d hPa: %r", monitor.pressure_hpa, exc)
            interval = _PRESSURE_RETRY_INTERVAL_S
        await asyncio.sleep(interval)


async def _run(
    monitor: Monitor, host: str, port: int, location: tuple[float, float] | None
) -> None:
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        loop.add_signal_handler(sig, asyncio.current_task().cancel)

    server = WebServer()
    try:
        await server.start(host, port)
        loops = [_sample_loop(monitor, server)]
        if location:
            loops.append(_pressure_loop(monitor, location))
        await asyncio.gather(*loops)
    finally:
        await server.stop()


def _create_devices(simulate: bool) -> tuple:
    """Return (sensor, ups). The UPS is optional and None if not found."""
    if simulate:
        from .simulator import SimulatedSEN66

        return SimulatedSEN66(), None

    # Imported here because simulation must work without smbus2
    from .sensor import SEN66
    from .ups import UPS

    sensor = SEN66()
    try:
        return sensor, UPS()
    except OSError as exc:
        logger.warning("UPS unavailable: %s", exc)
        return sensor, None


def main() -> None:
    parser = argparse.ArgumentParser(description="Air Quality Monitor")
    parser.add_argument("--host", default="0.0.0.0", help="bind address (default: %(default)s)")
    parser.add_argument("--port", type=int, default=8080, help="HTTP port (default: %(default)s)")
    parser.add_argument("--lat", type=float, help="latitude, for CO2 pressure compensation")
    parser.add_argument("--lon", type=float, help="longitude, for CO2 pressure compensation")
    parser.add_argument("--simulate", action="store_true", help="simulate the sensor")
    args = parser.parse_args()
    if (args.lat is None) != (args.lon is None):
        parser.error("--lat and --lon must be provided together")
    location = None if args.lat is None else (args.lat, args.lon)

    logging.basicConfig(level=logging.INFO, format="%(levelname)-8s %(name)s: %(message)s")

    monitor = Monitor(*_create_devices(args.simulate), location)
    try:
        with contextlib.suppress(asyncio.CancelledError):  # raised on SIGINT and SIGTERM
            asyncio.run(_run(monitor, args.host, args.port, location))
    finally:
        monitor.close()


if __name__ == "__main__":
    main()
