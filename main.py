"""Create a demo chart, add a trend line, and print live ticks.

Run VenomCandleServer.exe first, then run this file with Python 3.10+.
The feed is explicitly synthetic unless the desktop host already has a source.
"""

from datetime import datetime, timezone
import base64
import hashlib
import json
import math
import os
import socket
import struct
from urllib.error import URLError
from urllib.request import Request, urlopen


HOST = "127.0.0.1"
PORT = 8765
RPC_URL = f"http://{HOST}:{PORT}/api/v1/rpc"
WS_URL = f"ws://{HOST}:{PORT}/api/v1/stream"


def rpc(method: str, params: dict, request_id: str) -> dict:
    body = json.dumps({"version": "1", "id": request_id,
                       "method": method, "params": params}).encode()
    request = Request(RPC_URL, data=body, headers={"Content-Type": "application/json"})
    with urlopen(request, timeout=45) as response:
        message = json.loads(response.read().decode())
    if "error" in message:
        error = message["error"]
        raise RuntimeError(f'{error.get("code", "error")}: {error.get("message", "Request failed")}')
    return message["result"]


def dummy_bars(count: int = 50) -> list[dict]:
    now = int(datetime.now(timezone.utc).timestamp()) // 60 * 60
    start = now - (count - 1) * 60
    previous = 250.0
    bars = []
    for i in range(count):
        close = 250 + i * 0.12 + math.sin(i / 3) * 1.5
        bars.append({"time": start + i * 60, "open": round(previous, 4),
                     "high": round(max(previous, close) + .25, 4),
                     "low": round(min(previous, close) - .25, 4),
                     "close": round(close, 4), "volume": 1000 + i * 25})
        previous = close
    return bars


def send_frame(sock: socket.socket, payload: dict) -> None:
    data = json.dumps(payload, separators=(",", ":")).encode()
    send_raw_frame(sock, 0x1, data)


def send_raw_frame(sock: socket.socket, opcode: int, data: bytes) -> None:
    mask = os.urandom(4)
    size = len(data)
    header = bytearray([0x80 | opcode])
    if size < 126:
        header.append(0x80 | size)
    elif size <= 65535:
        header.append(0x80 | 126)
        header.extend(struct.pack("!H", size))
    else:
        header.append(0x80 | 127)
        header.extend(struct.pack("!Q", size))
    header.extend(mask)
    sock.sendall(header + bytes(value ^ mask[i % 4] for i, value in enumerate(data)))


def recv_exact(sock: socket.socket, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part:
            raise ConnectionError("WebSocket closed")
        data.extend(part)
    return bytes(data)


def recv_frame(sock: socket.socket) -> tuple[int, bytes]:
    first, second = recv_exact(sock, 2)
    opcode = first & 0x0F
    size = second & 0x7F
    if size == 126:
        size = struct.unpack("!H", recv_exact(sock, 2))[0]
    elif size == 127:
        size = struct.unpack("!Q", recv_exact(sock, 8))[0]
    mask = recv_exact(sock, 4) if second & 0x80 else None
    data = recv_exact(sock, size)
    if mask:
        data = bytes(value ^ mask[i % 4] for i, value in enumerate(data))
    return opcode, data


def open_websocket() -> socket.socket:
    sock = socket.create_connection((HOST, PORT), timeout=15)
    key = base64.b64encode(os.urandom(16)).decode()
    request = (f"GET /api/v1/stream HTTP/1.1\r\nHost: {HOST}:{PORT}\r\n"
               f"Upgrade: websocket\r\nConnection: Upgrade\r\n"
               f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n")
    sock.sendall(request.encode("ascii"))
    header_bytes = bytearray()
    while not header_bytes.endswith(b"\r\n\r\n"):
        part = sock.recv(1)
        if not part or len(header_bytes) > 16384:
            sock.close()
            raise RuntimeError("Invalid or incomplete WebSocket handshake from server")
        header_bytes.extend(part)
    headers = header_bytes.decode("latin-1")
    accept = base64.b64encode(hashlib.sha1(
        (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
    if " 101 " not in headers or f"Sec-WebSocket-Accept: {accept}" not in headers:
        sock.close()
        raise RuntimeError("Server did not accept the WebSocket connection: " + headers.splitlines()[0])
    sock.settimeout(1.0)
    return sock


def listen_for_ticks(chart_id: str) -> None:
    sock = open_websocket()
    subscription_id = None
    next_id = 1
    try:
        print("Connected to live stream. Press Ctrl+C to stop.")
        while True:
            try:
                opcode, data = recv_frame(sock)
            except socket.timeout:
                continue
            if opcode == 8:
                break
            if opcode == 9:
                send_raw_frame(sock, 0xA, data)
                continue
            if opcode != 1:
                continue
            message = json.loads(data.decode())
            if message.get("event") == "connection.ready" and subscription_id is None:
                send_frame(sock, {"version": "1", "id": f"subscribe-{next_id}",
                                  "method": "market.subscribe_ticks",
                                  "params": {"chart_id": chart_id, "symbol": "DEMO"}})
                next_id += 1
            elif message.get("id", "").startswith("subscribe-"):
                if "error" in message:
                    raise RuntimeError(message["error"].get("message", "Subscription failed"))
                result = message.get("result", {})
                subscription_id = result.get("subscription_id")
                label = "synthetic demo" if result.get("synthetic") else "active source"
                print(f"Subscribed ({label}), id={subscription_id}")
            elif message.get("event") == "market.tick":
                # The public WebSocket stream flattens host event payloads next
                # to the "event" name rather than nesting them under payload.
                event = message.get("payload", message)
                tick = event.get("tick", {})
                print(f"{event.get('symbol')} tick: price={tick.get('price')} "
                      f"quantity={tick.get('quantity')} side={tick.get('side')}")
    finally:
        if subscription_id:
            send_frame(sock, {"version": "1", "id": "unsubscribe-demo",
                              "method": "market.unsubscribe_ticks",
                              "params": {"subscription_id": subscription_id}})
        try:
            sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        sock.close()


def main() -> None:
    bars = dummy_bars()
    chart = rpc("chart.create", {"symbol": "DEMO", "timeframe": "1m",
                                 "chart_type": "candlestick", "bars": bars}, "create-demo-chart")
    chart_id = chart["chart_id"]
    rpc("drawing.create", {"chart_id": chart_id, "type": "trend-line",
                            "x1": 5, "y1": bars[5]["close"],
                            "x2": 42, "y2": bars[42]["close"],
                            "color": "#36A2EB", "width": 2}, "add-demo-trend-line")
    drawing_list = rpc("drawing.list", {"chart_id": chart_id}, "list-demo-drawings")
    print(f"Created chart {chart_id} with {chart['candle_count']} bars and "
          f"{len(drawing_list.get('drawings', []))} trend-line drawing.")

    rpc("indicator.execute_script", {"symbol": "DEMO", "timeframe": "1m",
        "source": 'plot(ta.ema(close, 10), title="EMA 10")', "bars": bars}, "run-demo-ema")
    sources = rpc("datasource.list", {}, "list-data-sources")
    if sources.get("active_data_source_id") is None:
        rpc("datasource.use_demo", {}, "enable-demo-feed")
        print("Using the built-in synthetic demo feed.")
    else:
        print(f"Using data source: {sources['active_data_source_id']}.")
    listen_for_ticks(chart_id)


if __name__ == "__main__":
    try:
        main()
    except (URLError, TimeoutError, OSError) as exc:
        raise SystemExit(f"Could not connect to VenomCandleServer at {HOST}:{PORT}. Start it first.\n{exc}") from exc
    except RuntimeError as exc:
        raise SystemExit(f"VenomCandle API error: {exc}") from exc
