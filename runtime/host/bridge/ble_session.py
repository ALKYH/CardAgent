"""Reliable BLE session client for CardAgent text transport plus network-audio handshake."""

from __future__ import annotations

import asyncio
import base64
from collections import deque
from dataclasses import dataclass
from datetime import datetime
from typing import Any
import uuid

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice
from bleak.exc import BleakError


CARDAGENT_SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_PROTOCOL_PREFIX = "CA1"
DEFAULT_DEVICE_NAME = "CardAgent"
DEFAULT_PASSKEY = "123456"
DEFAULT_CLIENT_ID = "runtime-host"
ACK_TIMEOUT_SECONDS = 1.2
MAX_SEND_ATTEMPTS = 4
PAIRING_CONNECT_TIMEOUT_SECONDS = 20.0
POST_CONNECT_HANDSHAKE_DELAY_SECONDS = 0.35
HANDSHAKE_RETRY_DELAY_SECONDS = 1.0
SERVICE_LOOP_INTERVAL_SECONDS = 0.01
NET_AUDIO_READY = "NET_AUDIO_READY"


@dataclass(slots=True)
class SessionTextMessage:
    request_id: str
    text: str
    received_at: float


@dataclass(slots=True)
class NetworkAudioEndpoint:
    host: str
    port: int
    ssid: str | None = None


@dataclass(slots=True)
class OutboundFrame:
    frame_id: str
    line: str = ""
    requires_ack: bool = True
    attempts: int = 0
    last_sent_at: float = 0.0


class CardAgentBleSessionClient:
    def __init__(
        self,
        *,
        device_name: str = DEFAULT_DEVICE_NAME,
        device_address: str | None = None,
        scan_timeout: float = 8.0,
        pair: bool = True,
        passkey: str = DEFAULT_PASSKEY,
        client_id: str = DEFAULT_CLIENT_ID,
        verbose: bool = True,
    ) -> None:
        self.device_name = device_name
        self.device_address = device_address
        self.scan_timeout = scan_timeout
        self.pair = pair
        self.passkey = passkey
        self.client_id = client_id
        self.verbose = verbose

        self._client: BleakClient | None = None
        self._notify_buffer = bytearray()
        self._text_inbox: deque[SessionTextMessage] = deque()
        self._control_queue: deque[OutboundFrame] = deque()
        self._outbound_queue: deque[OutboundFrame] = deque()
        self._inflight: OutboundFrame | None = None
        self._frame_counter = 0
        self._session_ready = False
        self._peer_id = ""
        self._hello_sent = False
        self._service_task: asyncio.Task | None = None
        self._disconnect_event = asyncio.Event()
        self._last_scan_snapshot: list[str] = []
        self._next_hello_at = 0.0
        self._network_audio_endpoint: NetworkAudioEndpoint | None = None

    @property
    def is_connected(self) -> bool:
        return self._client is not None and self._client.is_connected

    @property
    def session_ready(self) -> bool:
        return self._session_ready

    @property
    def network_audio_endpoint(self) -> NetworkAudioEndpoint | None:
        return self._network_audio_endpoint

    async def connect(self) -> None:
        device = await self.resolve_device()
        if device is None:
            raise RuntimeError(f"Did not find CardAgent BLE device. name={self.device_name!r}")

        self._disconnect_event.clear()
        connect_timeout = max(
            self.scan_timeout,
            PAIRING_CONNECT_TIMEOUT_SECONDS if self.pair else self.scan_timeout,
        )
        self._client = BleakClient(
            device,
            timeout=connect_timeout,
            pair=self.pair,
            disconnected_callback=self._on_disconnect,
        )
        await self._client.connect()

        try:
            await self._client.start_notify(CARDAGENT_TX_UUID, self._handle_notification)
        except BleakError as exc:
            if "Unreachable" not in str(exc):
                raise
            await asyncio.sleep(0.75)
            if not self._client.is_connected:
                raise
            await self._client.start_notify(CARDAGENT_TX_UUID, self._handle_notification)
        self._service_task = asyncio.create_task(self._service_loop())
        self._hello_sent = False
        self._next_hello_at = asyncio.get_running_loop().time() + POST_CONNECT_HANDSHAKE_DELAY_SECONDS
        await self.wait_until_ready()

    async def close(self) -> None:
        if self._service_task is not None:
            self._service_task.cancel()
            try:
                await self._service_task
            except asyncio.CancelledError:
                pass
            self._service_task = None

        if self._client is not None:
            try:
                await self._client.stop_notify(CARDAGENT_TX_UUID)
            except Exception:
                pass
            try:
                await self._client.disconnect()
            except Exception:
                pass
            self._client = None
        self._session_ready = False
        self._peer_id = ""
        self._hello_sent = False
        self._next_hello_at = 0.0
        self._inflight = None
        self._control_queue.clear()
        self._outbound_queue.clear()
        self._notify_buffer.clear()
        self._network_audio_endpoint = None

    async def wait_until_ready(self, timeout: float = 10.0) -> None:
        deadline = asyncio.get_running_loop().time() + timeout
        while not self._session_ready:
            if not self.is_connected:
                raise RuntimeError("BLE client disconnected before session became ready.")
            if asyncio.get_running_loop().time() >= deadline:
                raise TimeoutError("BLE session handshake timed out.")
            await asyncio.sleep(0.05)

    async def wait_for_network_audio(self, timeout: float = 10.0) -> NetworkAudioEndpoint:
        deadline = asyncio.get_running_loop().time() + timeout
        while self._network_audio_endpoint is None:
            if not self.is_connected:
                raise RuntimeError("BLE client disconnected before network audio became ready.")
            if asyncio.get_running_loop().time() >= deadline:
                raise TimeoutError("BLE network-audio handshake timed out.")
            await asyncio.sleep(0.05)
        return self._network_audio_endpoint

    async def wait_until_disconnected(self) -> None:
        await self._disconnect_event.wait()

    async def resolve_device(self) -> BLEDevice | None:
        if self.device_address:
            return await BleakScanner.find_device_by_address(self.device_address, timeout=self.scan_timeout)

        discovered = await BleakScanner.discover(timeout=self.scan_timeout, return_adv=True)
        self._last_scan_snapshot = []

        for _, item in discovered.items():
            if isinstance(item, tuple) and len(item) == 2:
                device, advertisement_data = item
            else:
                device = item
                advertisement_data = None

            name = (device.name or "").strip()
            local_name = str(getattr(advertisement_data, "local_name", "") or "").strip()
            service_uuids = getattr(advertisement_data, "service_uuids", None) or []
            uuid_text = ",".join(str(value) for value in service_uuids) if service_uuids else "-"
            self._last_scan_snapshot.append(
                f"name={name or '(none)'} local_name={local_name or '(none)'} address={device.address} uuids={uuid_text}"
            )

            if self._matches_device(device, advertisement_data):
                return device

        return None

    def get_last_scan_snapshot(self) -> list[str]:
        return list(self._last_scan_snapshot)

    def pop_text_message(self) -> SessionTextMessage | None:
        if not self._text_inbox:
            return None
        return self._text_inbox.popleft()

    def send_text(self, text: str) -> str:
        request_id = self._next_request_id()
        line = self._build_frame("TEXT_REQ", [request_id, self._encode_text(text)])
        self._queue_frame(line, requires_ack=True)
        return request_id

    def announce_network_audio(self, host: str, port: int, ssid: str | None = None) -> None:
        self._queue_frame(
            self._build_frame(
                NET_AUDIO_READY,
                [
                    self._encode_text(host),
                    str(port),
                    self._encode_text(ssid or ""),
                ],
            ),
            requires_ack=True,
            priority=True,
        )

    def queue_hello(self, priority: bool = False) -> None:
        self._hello_sent = True
        self._queue_frame(
            self._build_frame("HELLO", [self.client_id, "2", self.passkey]),
            requires_ack=True,
            priority=priority,
        )

    def _queue_ack(self, acked_frame_id: str) -> None:
        self._queue_control_frame(self._build_frame("ACK", [acked_frame_id]), priority=True)

    def _queue_frame(
        self,
        line: str,
        *,
        requires_ack: bool = True,
        priority: bool = False,
    ) -> None:
        frame = OutboundFrame(
            frame_id=self._split_frame(line)[1],
            line=line,
            requires_ack=requires_ack,
        )
        if priority:
            self._outbound_queue.appendleft(frame)
        else:
            self._outbound_queue.append(frame)

    def _queue_control_frame(self, line: str, *, priority: bool = True) -> None:
        frame = OutboundFrame(frame_id=self._split_frame(line)[1], line=line, requires_ack=False)
        if priority:
            self._control_queue.appendleft(frame)
        else:
            self._control_queue.append(frame)

    async def _service_loop(self) -> None:
        try:
            while self.is_connected:
                await self._service_outbound()
                await asyncio.sleep(SERVICE_LOOP_INTERVAL_SECONDS)
        finally:
            self._disconnect_event.set()

    async def _service_outbound(self) -> None:
        now = asyncio.get_running_loop().time()

        if self._inflight is not None:
            if now - self._inflight.last_sent_at < ACK_TIMEOUT_SECONDS:
                if self._control_queue:
                    frame = self._control_queue.popleft()
                    await self._send_frame_now(frame)
                return
            if self._inflight.attempts >= MAX_SEND_ATTEMPTS:
                self._session_ready = False
                self._peer_id = ""
                self._inflight = None
                self._hello_sent = False
                self._next_hello_at = now + HANDSHAKE_RETRY_DELAY_SECONDS
                self._network_audio_endpoint = None
                return
            await self._send_frame_now(self._inflight)
            return

        if self._control_queue:
            frame = self._control_queue.popleft()
            await self._send_frame_now(frame)
            return

        if not self._session_ready and not self._hello_sent and now >= self._next_hello_at:
            self.queue_hello(priority=True)

        if not self._outbound_queue:
            return

        frame = self._outbound_queue.popleft()
        await self._send_frame_now(frame)
        if frame.requires_ack:
            self._inflight = frame

    async def _send_frame_now(self, frame: OutboundFrame) -> None:
        if self._client is None:
            raise RuntimeError("BLE client is not connected.")
        payload = (frame.line + "\n").encode("utf-8")
        await self._client.write_gatt_char(CARDAGENT_RX_UUID, payload, response=False)
        frame.attempts += 1
        frame.last_sent_at = asyncio.get_running_loop().time()
        if self.verbose:
            self._log(f"TX  {frame.line}")

    def _handle_notification(self, _: object, data: bytearray) -> None:
        self._notify_buffer.extend(data)
        while True:
            newline_index = self._notify_buffer.find(b"\n")
            if newline_index >= 0:
                raw_line = bytes(self._notify_buffer[:newline_index])
                del self._notify_buffer[: newline_index + 1]
                line = raw_line.rstrip(b"\r").decode("utf-8", errors="replace")
                if self.verbose:
                    self._log(f"RX  {line}")
                self._handle_protocol_line(line)
                continue

            if self._notify_buffer and self._notify_buffer[0] < 0x20 and self._notify_buffer[0] not in (0x0D,):
                del self._notify_buffer[0]
                continue
            break

    def _handle_protocol_line(self, line: str) -> None:
        if not self._is_protocol_line(line):
            self._text_inbox.append(
                SessionTextMessage(
                    request_id=self._next_request_id(),
                    text=line,
                    received_at=asyncio.get_running_loop().time(),
                )
            )
            return

        parts = self._split_frame(line)
        if len(parts) < 3:
            return

        frame_id = parts[1]
        frame_type = parts[2]

        if frame_type == "ACK":
            if len(parts) >= 4:
                self._mark_delivered(parts[3])
            return

        if frame_type == "HELLO":
            self._queue_ack(frame_id)
            self._peer_id = parts[3] if len(parts) >= 4 else ""
            self._queue_frame(self._build_frame("HELLO_ACK", [self.client_id, self._peer_id]), requires_ack=True, priority=True)
            self._session_ready = True
            self._next_hello_at = 0.0
            return

        if frame_type == "HELLO_ACK":
            self._queue_ack(frame_id)
            self._peer_id = parts[4] if len(parts) >= 5 else ""
            self._session_ready = True
            self._next_hello_at = 0.0
            return

        if frame_type == "TEXT_REQ" and len(parts) >= 5:
            self._queue_ack(frame_id)
            request_id = parts[3]
            text = self._decode_text(parts[4])
            self._text_inbox.append(
                SessionTextMessage(request_id=request_id, text=text, received_at=asyncio.get_running_loop().time())
            )
            return

        if frame_type == "TEXT_RESP" and len(parts) >= 5:
            self._queue_ack(frame_id)
            request_id = parts[3]
            text = self._decode_text(parts[4])
            self._text_inbox.append(
                SessionTextMessage(request_id=request_id, text=text, received_at=asyncio.get_running_loop().time())
            )
            return

        if frame_type == NET_AUDIO_READY and len(parts) >= 6:
            self._queue_ack(frame_id)
            host = self._decode_text(parts[3]).strip()
            try:
                port = int(parts[4])
            except ValueError:
                return
            ssid = self._decode_text(parts[5]).strip() or None
            self._network_audio_endpoint = NetworkAudioEndpoint(host=host, port=port, ssid=ssid)

    def _mark_delivered(self, frame_id: str) -> None:
        if self._inflight is None:
            return
        if self._inflight.frame_id == frame_id:
            self._inflight = None

    def _build_frame(self, frame_type: str, fields: list[str]) -> str:
        frame = f"{CARDAGENT_PROTOCOL_PREFIX}|{self._next_frame_id()}|{frame_type}"
        for field in fields:
            frame += f"|{field}"
        return frame

    def _split_frame(self, line: str) -> list[str]:
        return line.split("|")

    def _is_protocol_line(self, line: str) -> bool:
        return line.startswith(f"{CARDAGENT_PROTOCOL_PREFIX}|")

    def _next_frame_id(self) -> str:
        self._frame_counter += 1
        return f"{self.client_id}-{self._frame_counter}"

    def _next_request_id(self) -> str:
        return f"req-{uuid.uuid4().hex[:12]}"

    def _encode_text(self, value: str) -> str:
        return base64.b64encode(value.encode("utf-8")).decode("ascii")

    def _decode_text(self, value: str) -> str:
        return base64.b64decode(value).decode("utf-8", errors="replace")

    def _matches_device(self, device: BLEDevice, advertisement_data: Any) -> bool:
        device_name = (device.name or "").strip().lower()
        local_name = str(getattr(advertisement_data, "local_name", "") or "").strip().lower()
        service_uuids = getattr(advertisement_data, "service_uuids", None) or []
        uuids = {str(item).lower() for item in service_uuids}
        expected_name = self.device_name.strip().lower()
        if device_name == expected_name or local_name == expected_name:
            return True
        return CARDAGENT_SERVICE_UUID.lower() in uuids

    def _on_disconnect(self, _: BleakClient) -> None:
        self._session_ready = False
        self._peer_id = ""
        self._hello_sent = False
        self._next_hello_at = 0.0
        self._inflight = None
        self._control_queue.clear()
        self._network_audio_endpoint = None
        self._disconnect_event.set()

    def _log(self, message: str) -> None:
        print(f"{datetime.now().strftime('%H:%M:%S')} {message}")
