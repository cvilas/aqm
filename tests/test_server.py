import asyncio
import contextlib
import unittest
from unittest import mock

import aiohttp

from src.web import server as web_server

_PORT = 18090
_URL = f"http://127.0.0.1:{_PORT}"
_UPGRADE = (
    b"GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    b"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n"
)


class WebServerTest(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self) -> None:
        self.server = web_server.WebServer()
        await self.server.start("127.0.0.1", _PORT)
        self.addAsyncCleanup(self.server.stop)

    async def test_client_gets_history_then_readings(self) -> None:
        self.server.push({"n": 1})
        async with aiohttp.ClientSession() as session, session.ws_connect(f"{_URL}/ws") as ws:
            self.assertEqual(await ws.receive_json(), {"type": "history", "data": [{"n": 1}]})
            self.server.push({"n": 2})
            self.assertEqual(await ws.receive_json(), {"type": "reading", "data": {"n": 2}})
            async with session.get(f"{_URL}/history") as response:
                self.assertEqual(await response.json(), [{"n": 1}, {"n": 2}])
            async with session.get(_URL) as response:
                self.assertEqual(response.content_type, "text/html")

    async def test_unresponsive_client_is_dropped_without_affecting_others(self) -> None:
        with mock.patch.object(web_server, "_HEARTBEAT_S", 0.5):
            # Too large for the socket buffers, so that the sender blocks
            for _ in range(200):
                self.server.push({"pad": "x" * 100_000})
            _, writer = await asyncio.open_connection("127.0.0.1", _PORT, limit=1024)
            writer.write(_UPGRADE)
            while not self.server._clients:
                await asyncio.sleep(0.01)
            self.server._history.clear()

            async with aiohttp.ClientSession() as session, session.ws_connect(f"{_URL}/ws") as ws:
                await ws.receive_json()
                for n in range(2 * web_server._CLIENT_QUEUE_LENGTH):
                    self.server.push({"n": n})
                    message = await asyncio.wait_for(ws.receive_json(), 1)
                    self.assertEqual(message["data"], {"n": n})
                with contextlib.suppress(asyncio.TimeoutError):
                    await asyncio.wait_for(ws.receive(), 2)  # answers heartbeats meanwhile
                self.assertEqual(len(self.server._clients), 1)
            writer.close()


if __name__ == "__main__":
    unittest.main()
