"""Reliable BLE session client for CardAgent text/audio duplex transport."""

from __future__ import annotations

import asyncio
import base64
from collections import deque
from dataclasses import dataclass, field
from datetime import datetime
from typing import Any
import uuid

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice


CARDAGENT_SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_PROTOCOL_PREFIX = "CA1"
DEFAULT_DEVICE_NAME = "CardAgent"
DEFAULT_PASSKEY = "123456"
DEFAULT_CLIENT_ID = "runtime-host"
STREAM_PACKET_MAGIC = b"\xCA\xB1"
STREAM_PACKET_VERSION = 1
STREAM_PACKET_TYPE_AUDIO_DATA = 1
STREAM_PACKET_HEADER_SIZE = 8
ACK_TIMEOUT_SECONDS = 1.2
MAX_SEND_ATTEMPTS = 4
AUDIO_CHUNK_BYTES = 96
PAIRING_CONNECT_TIMEOUT_SECONDS = 20.0
POST_CONNECT_HANDSHAKE_DELAY_SECONDS = 0.35
HANDSHAKE_RETRY_DELAY_SECONDS = 1.0
SERVICE_LOOP_INTERVAL_SECONDS = 0.01
MAX_AUDIO_BURST_FRAMES = 3


@dataclass(slots=True)
class SessionTextMessage:
    request_id: str
    text: str
    received_at: float


@dataclass(slots=True)
class SessionAudioMessage:
    stream_id: str
    filename: str
    mime_type: str
    data: bytes
    received_at: float


@dataclass(slots=True)
class PendingAudio:
    stream_id: str
    filename: str
    mime_type: str
    expected_size: int = 0
    chunks: list[bytes] = field(default_factory=list)
    next_sequence: int = 0

    def append(self, payload: bytes) -> None:
        self.chunks.append(payload)

    def to_bytes(self) -> bytes:
        return b"".join(self.chunks)


@dataclass(slots=True)
class OutboundFrame:
    frame_id: str
    line: str = ""
    payload: bytes = b""
    requires_ack: bool = True
    is_binary: bool = False
    is_audio_chunk: bool = False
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
        self._audio_inbox: deque[SessionAudioMessage] = deque()
        self._pending_audio: dict[str, PendingAudio] = {}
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

    @property
    def is_connected(self) -> bool:
        return self._client is not None and self._client.is_connected

    @property
    def session_ready(self) -> bool:
        return self._session_ready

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
        self._pending_audio.clear()
        self._notify_buffer.clear()

    async def wait_until_ready(self, timeout: float = 10.0) -> None:
        deadline = asyncio.get_running_loop().time() + timeout
        while not self._session_ready:
            if not self.is_connected:
                raise RuntimeError("BLE client disconnected before session became ready.")
            if asyncio.get_running_loop().time() >= deadline:
                raise TimeoutError("BLE session handshake timed out.")
            await asyncio.sleep(0.05)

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

    def pop_audio_message(self) -> SessionAudioMessage | None:
        if not self._audio_inbox:
            return None
        return self._audio_inbox.popleft()

    def send_text(self, text: str) -> str:
        request_id = self._next_request_id()
        line = self._build_frame("TEXT_REQ", [request_id, self._encode_text(text)])
        self._queue_frame(line, requires_ack=True)
        return request_id

    def send_audio(self, data: bytes, *, filename: str = "audio.wav", mime_type: str = "audio/wav") -> str:
        stream_id = self._next_request_id()
        self._queue_frame(
            self._build_frame(
                "AUDIO_STREAM_BEGIN",
                [stream_id, self._encode_text(filename), self._encode_text(mime_type), "8000", "1"],
            ),
            requires_ack=True,
        )

        for seq, offset in enumerate(range(0, len(data), AUDIO_CHUNK_BYTES)):
            chunk = data[offset : offset + AUDIO_CHUNK_BYTES]
            self._queue_binary_audio_chunk(seq, chunk)

        self._queue_frame(
            self._build_frame(
                "AUDIO_STREAM_END",
                [stream_id, str(len(data)), str((len(data) + AUDIO_CHUNK_BYTES - 1) // AUDIO_CHUNK_BYTES)],
            ),
            requires_ack=True,
        )
        return stream_id

    def queue_hello(self, priority: bool = False) -> None:
        self._hello_sent = True
        self._queue_frame(
            self._build_frame("HELLO", [self.client_id, "1", self.passkey]),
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
        is_audio_chunk: bool = False,
    ) -> None:
        frame = OutboundFrame(
            frame_id=self._split_frame(line)[1],
            line=line,
            payload=b"",
            requires_ack=requires_ack,
            is_binary=False,
            is_audio_chunk=is_audio_chunk,
        )
        if priority:
            self._outbound_queue.appendleft(frame)
        else:
            self._outbound_queue.append(frame)

    def _queue_control_frame(self, line: str, *, priority: bool = True) -> None:
        frame = OutboundFrame(frame_id=self._split_frame(line)[1], line=line, payload=b"", requires_ack=False)
        if priority:
            self._control_queue.appendleft(frame)
        else:
            self._control_queue.append(frame)

    def _queue_binary_audio_chunk(self, sequence: int, payload: bytes) -> None:
        packet = self._build_binary_audio_packet(sequence, payload)
        frame = OutboundFrame(
            frame_id=f"bin-{sequence}",
            line="",
            payload=packet,
            requires_ack=False,
            is_binary=True,
            is_audio_chunk=True,
        )
        self._outbound_queue.append(frame)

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

        burst_count = 0
        while self._outbound_queue:
            frame = self._outbound_queue.popleft()
            await self._send_frame_now(frame)
            if frame.requires_ack:
                self._inflight = frame
                return
            if not frame.is_audio_chunk:
                return
            burst_count += 1
            if burst_count >= MAX_AUDIO_BURST_FRAMES:
                return

    async def _send_frame_now(self, frame: OutboundFrame) -> None:
        if self._client is None:
            raise RuntimeError("BLE client is not connected.")
        payload = frame.payload if frame.is_binary else (frame.line + "\n").encode("utf-8")
        await self._client.write_gatt_char(CARDAGENT_RX_UUID, payload, response=False)
        frame.attempts += 1
        frame.last_sent_at = asyncio.get_running_loop().time()
        if self.verbose:
            if frame.is_binary:
                self._log(f"TXB type=audio seq={frame.frame_id} bytes={len(payload)}")
            else:
                self._log(f"TX  {frame.line}")

    def _handle_notification(self, _: object, data: bytearray) -> None:
        self._notify_buffer.extend(data)
        while True:
            if len(self._notify_buffer) >= 2 and bytes(self._notify_buffer[:2]) == STREAM_PACKET_MAGIC:
                if len(self._notify_buffer) < STREAM_PACKET_HEADER_SIZE:
                    break
                version = self._notify_buffer[2]
                packet_type = self._notify_buffer[3]
                if version != STREAM_PACKET_VERSION:
                    del self._notify_buffer[0]
                    continue
                sequence = (self._notify_buffer[4] << 8) | self._notify_buffer[5]
                payload_length = (self._notify_buffer[6] << 8) | self._notify_buffer[7]
                if len(self._notify_buffer) < STREAM_PACKET_HEADER_SIZE + payload_length:
                    break
                payload = bytes(self._notify_buffer[STREAM_PACKET_HEADER_SIZE : STREAM_PACKET_HEADER_SIZE + payload_length])
                del self._notify_buffer[: STREAM_PACKET_HEADER_SIZE + payload_length]
                if self.verbose:
                    self._log(f"RXB type={packet_type} seq={sequence} bytes={payload_length}")
                self._handle_binary_packet(packet_type, sequence, payload)
                continue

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

        if frame_type == "AUDIO_BEGIN" and len(parts) >= 7:
            self._queue_ack(frame_id)
            stream_id = parts[3]
            self._pending_audio[stream_id] = PendingAudio(
                stream_id=stream_id,
                filename=self._decode_text(parts[4]),
                mime_type=self._decode_text(parts[5]),
                expected_size=int(parts[6]) if len(parts) >= 7 else 0,
            )
            return

        if frame_type == "AUDIO_STREAM_BEGIN" and len(parts) >= 7:
            self._queue_ack(frame_id)
            stream_id = parts[3]
            self._pending_audio[stream_id] = PendingAudio(
                stream_id=stream_id,
                filename=self._decode_text(parts[4]),
                mime_type=self._decode_text(parts[5]),
                expected_size=0,
            )
            return

        if frame_type == "AUDIO_CHUNK" and len(parts) >= 6:
            stream_id = parts[3]
            pending = self._pending_audio.get(stream_id)
            if pending is None:
                return
            sequence = int(parts[4])
            if sequence != pending.next_sequence:
                return
            pending.append(self._decode_bytes(parts[5]))
            pending.next_sequence += 1
            return

        if frame_type == "AUDIO_END" and len(parts) >= 5:
            self._queue_ack(frame_id)
            stream_id = parts[3]
            pending = self._pending_audio.pop(stream_id, None)
            if pending is None:
                return
            data = pending.to_bytes()
            if pending.expected_size > 0:
                data = data[: pending.expected_size]
            self._audio_inbox.append(
                SessionAudioMessage(
                    stream_id=stream_id,
                    filename=pending.filename,
                    mime_type=pending.mime_type,
                    data=data,
                    received_at=asyncio.get_running_loop().time(),
                )
            )
            return

        if frame_type == "AUDIO_STREAM_END" and len(parts) >= 6:
            self._queue_ack(frame_id)
            stream_id = parts[3]
            pending = self._pending_audio.pop(stream_id, None)
            if pending is None:
                return
            expected_size = int(parts[4]) if len(parts) >= 5 else 0
            data = pending.to_bytes()
            if expected_size > 0:
                data = data[:expected_size]
            self._audio_inbox.append(
                SessionAudioMessage(
                    stream_id=stream_id,
                    filename=pending.filename,
                    mime_type=pending.mime_type,
                    data=data,
                    received_at=asyncio.get_running_loop().time(),
                )
            )

    def _handle_binary_packet(self, packet_type: int, sequence: int, payload: bytes) -> None:
        if packet_type != STREAM_PACKET_TYPE_AUDIO_DATA:
            return
        if not self._pending_audio:
            return
        stream_id = next(reversed(self._pending_audio))
        pending = self._pending_audio.get(stream_id)
        if pending is None:
            return
        if sequence > pending.next_sequence:
            gap = sequence - pending.next_sequence
            pending.append(b"\xFF" * (len(payload) * gap))
            pending.next_sequence = sequence
        if sequence < pending.next_sequence:
            return
        pending.append(payload)
        pending.next_sequence += 1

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

    def _encode_bytes(self, value: bytes) -> str:
        return base64.b64encode(value).decode("ascii")

    def _decode_bytes(self, value: str) -> bytes:
        return base64.b64decode(value)

    def _build_binary_audio_packet(self, sequence: int, payload: bytes) -> bytes:
        header = bytearray(STREAM_PACKET_HEADER_SIZE)
        header[0:2] = STREAM_PACKET_MAGIC
        header[2] = STREAM_PACKET_VERSION
        header[3] = STREAM_PACKET_TYPE_AUDIO_DATA
        header[4] = (sequence >> 8) & 0xFF
        header[5] = sequence & 0xFF
        header[6] = (len(payload) >> 8) & 0xFF
        header[7] = len(payload) & 0xFF
        return bytes(header) + payload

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
        self._disconnect_event.set()

    def _log(self, message: str) -> None:
        print(f"{datetime.now().strftime('%H:%M:%S')} {message}")
