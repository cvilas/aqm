"""
Web server for the dashboard.

  GET /         index.html
  GET /history  JSON array of up to HISTORY_LENGTH frames, oldest first
  GET /ws       WebSocket. Sends {"type": "history", "data": [frame, ...]} once,
                then {"type": "reading", "data": frame} for every new frame

See Monitor.poll() in main.py for the contents of a frame.

Clients come and go without notice (sleeping phones, WiFi dropouts), so each has
its own queue and sender task. push() never waits for a client, and a heartbeat
disconnects those that stop responding.
"""

import asyncio
import json
import logging
from collections import deque
from pathlib import Path

from aiohttp import web

logger = logging.getLogger(__name__)

HISTORY_LENGTH = 3600  # 1 hour at 1 Hz

_INDEX_HTML = Path(__file__).parent / "static" / "index.html"
_HEARTBEAT_S = 30
_CLIENT_QUEUE_LENGTH = 60  # frames a slow client may lag before it misses some
_SHUTDOWN_TIMEOUT_S = 2


class WebServer:
    def __init__(self) -> None:
        # Frames are kept serialised: smaller than dicts, and cheap to send as a backlog
        self._history: deque[str] = deque(maxlen=HISTORY_LENGTH)
        self._clients: set[asyncio.Queue[str]] = set()
        app = web.Application()
        app.router.add_get("/", self._handle_index)
        app.router.add_get("/history", self._handle_history)
        app.router.add_get("/ws", self._handle_ws)
        self._runner = web.AppRunner(app, shutdown_timeout=_SHUTDOWN_TIMEOUT_S)

    async def start(self, host: str, port: int) -> None:
        await self._runner.setup()
        await web.TCPSite(self._runner, host, port).start()
        logger.info("Serving on http://%s:%d", host, port)

    async def stop(self) -> None:
        await self._runner.cleanup()

    def push(self, frame: dict) -> None:
        """Record a frame and queue it for all connected clients."""
        text = json.dumps(frame)
        self._history.append(text)
        for queue in self._clients:
            if not queue.full():
                queue.put_nowait(text)

    def _history_json(self) -> str:
        return f"[{','.join(self._history)}]"

    async def _handle_index(self, _request: web.Request) -> web.FileResponse:
        return web.FileResponse(_INDEX_HTML)

    async def _handle_history(self, _request: web.Request) -> web.Response:
        return web.json_response(text=self._history_json())

    async def _handle_ws(self, request: web.Request) -> web.WebSocketResponse:
        ws = web.WebSocketResponse(heartbeat=_HEARTBEAT_S)
        await ws.prepare(request)

        # No await between these two, so that no frame is missed or sent twice
        queue: asyncio.Queue[str] = asyncio.Queue(_CLIENT_QUEUE_LENGTH)
        self._clients.add(queue)
        sender = asyncio.create_task(self._send_frames(ws, queue, self._history_json()))
        logger.info("Client connected (total: %d)", len(self._clients))
        try:
            async for _ in ws:  # ends when the client disconnects or misses a heartbeat
                pass
        finally:
            sender.cancel()
            self._clients.discard(queue)
            logger.info("Client disconnected (total: %d)", len(self._clients))
        return ws

    @staticmethod
    async def _send_frames(
        ws: web.WebSocketResponse, queue: asyncio.Queue[str], history: str
    ) -> None:
        try:
            await ws.send_str(f'{{"type":"history","data":{history}}}')
            while True:
                await ws.send_str(f'{{"type":"reading","data":{await queue.get()}}}')
        except ConnectionError:
            pass  # _handle_ws sees the disconnection and cleans up
