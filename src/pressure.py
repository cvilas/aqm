"""Ambient pressure from Open-Meteo (https://open-meteo.com): free, no API key."""

import aiohttp

_API_URL = "https://api.open-meteo.com/v1/forecast"
_TIMEOUT = aiohttp.ClientTimeout(total=10)


async def fetch_surface_pressure(latitude: float, longitude: float) -> int:
    """Return the current surface pressure in hPa.

    Raises aiohttp.ClientError or asyncio.TimeoutError on network failure, and
    KeyError, TypeError or ValueError on a malformed response.
    """
    params = {"latitude": latitude, "longitude": longitude, "current": "surface_pressure"}
    async with aiohttp.ClientSession(timeout=_TIMEOUT, raise_for_status=True) as session:
        async with session.get(_API_URL, params=params) as response:
            data = await response.json()
    return round(data["current"]["surface_pressure"])
