"""BLE bridge that receives framed speech payloads and sends ASR text results back."""

from __future__ import annotations

import argparse
import asyncio
from collections.abc import Callable
from datetime import datetime
import json
import traceback
from typing import Sequence

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice

from runtime.host.bridge.ble_speech import BleSpeechFrameProcessor
from runtime.host.bridge.groq_asr import DEFAULT_GROQ_MODEL, GroqAsrEngine


CARDAGENT_SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
DEFAULT_DEVICE_NAME = "CardAgent"


class BleAsrBridgeSession:
    def __init__(self, client: BleakClient, processor: BleSpeechFrameProcessor, verbose: bool = True) -> None:
        self._client = client
        self._processor = processor
        self._verbose = verbose
        self._buffer = bytearray()

    async def start(self) -> None:
        await self._client.start_notify(CARDAGENT_TX_UUID, self._handle_notification)

    async def stop(self) -> None:
        try:
            await self._client.stop_notify(CARDAGENT_TX_UUID)
        except Exception:
            pass

    def _handle_notification(self, _: object, data: bytearray) -> None:
        self._buffer.extend(data)
        while True:
            newline_index = self._buffer.find(b"\n")
            if newline_index < 0:
                break

            raw_line = bytes(self._buffer[:newline_index])
            del self._buffer[: newline_index + 1]
            line = raw_line.rstrip(b"\r").decode("utf-8", errors="replace")
            if self._verbose:
                print(f"{timestamp()} RX  {line}")
            asyncio.create_task(self._process_line(line))

    async def _process_line(self, line: str) -> None:
        try:
            responses = self._processor.process_line(line)
        except Exception as exc:
            responses = [
                json.dumps(
                    {
                        "type": "ASR_ERROR",
                        "id": None,
                        "error": str(exc),
                    },
                    ensure_ascii=False,
                    separators=(",", ":"),
                )
            ]
            if self._verbose:
                print(traceback.format_exc().rstrip())

        for response in responses:
            await self._send_line(response)

    async def _send_line(self, line: str) -> None:
        payload = (line + "\n").encode("utf-8")
        await self._client.write_gatt_char(CARDAGENT_RX_UUID, payload, response=False)
        if self._verbose:
            print(f"{timestamp()} TX  {line}")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-ble-asr-bridge",
        description="Receive speech frames over BLE and return Groq ASR text over BLE.",
    )
    parser.add_argument("--name", type=str, default=DEFAULT_DEVICE_NAME, help="BLE device name hint.")
    parser.add_argument("--address", type=str, default=None, help="Optional BLE device address.")
    parser.add_argument("--scan-timeout", type=float, default=8.0, help="Seconds to scan the device.")
    parser.add_argument(
        "--runtime-seconds",
        type=float,
        default=0.0,
        help="Optional auto-stop duration in seconds. 0 means run until Ctrl+C.",
    )
    parser.add_argument(
        "--model",
        type=str,
        default=DEFAULT_GROQ_MODEL,
        help="Groq ASR model name.",
    )
    parser.add_argument("--quiet", action="store_true", help="Suppress per-line logs.")
    return parser


async def run_bridge(
    *,
    name: str,
    address: str | None,
    scan_timeout: float,
    runtime_seconds: float,
    model: str,
    verbose: bool,
) -> int:
    device = await resolve_device(name=name, address=address, scan_timeout=scan_timeout)
    if device is None:
        print(f"Did not find CardAgent BLE device. name={name!r}")
        return 1

    engine = GroqAsrEngine(model=model)
    processor = BleSpeechFrameProcessor(engine)

    print(f"Connecting to {device.name or '(unnamed)'} [{device.address}]")
    async with BleakClient(device) as client:
        if not client.is_connected:
            print("BLE connection failed.")
            return 2

        print("Connected. BLE ASR bridge is active.")
        print("Expected inbound frames: ASR_BEGIN / ASR_CHUNK / ASR_END")
        print("Outbound result frame: ASR_TEXT")

        session = BleAsrBridgeSession(client=client, processor=processor, verbose=verbose)
        await session.start()
        try:
            if runtime_seconds > 0:
                await asyncio.sleep(runtime_seconds)
            else:
                await wait_forever()
        except KeyboardInterrupt:
            print("\nStopping BLE ASR bridge...")
        finally:
            await session.stop()
    return 0


async def resolve_device(*, name: str, address: str | None, scan_timeout: float) -> BLEDevice | None:
    if address:
        return await BleakScanner.find_device_by_address(address, timeout=scan_timeout)
    return await BleakScanner.find_device_by_filter(build_device_filter(name), timeout=scan_timeout)


def build_device_filter(name: str) -> Callable[[BLEDevice, object], bool]:
    lowered_name = name.strip().lower()

    def matches(device: BLEDevice, advertisement_data: object) -> bool:
        device_name = (device.name or "").strip().lower()
        service_uuids = getattr(advertisement_data, "service_uuids", None) or []
        uuids = {str(uuid).lower() for uuid in service_uuids}
        if device_name == lowered_name:
            return True
        return CARDAGENT_SERVICE_UUID.lower() in uuids

    return matches


async def wait_forever() -> None:
    while True:
        await asyncio.sleep(3600)


def timestamp() -> str:
    return datetime.now().strftime("%H:%M:%S")


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return asyncio.run(
        run_bridge(
            name=args.name,
            address=args.address,
            scan_timeout=args.scan_timeout,
            runtime_seconds=args.runtime_seconds,
            model=args.model,
            verbose=not args.quiet,
        )
    )


if __name__ == "__main__":
    raise SystemExit(main())
