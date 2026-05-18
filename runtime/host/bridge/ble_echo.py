"""Minimal BLE duplex echo test for the CardAgent device."""

from __future__ import annotations

import argparse
import asyncio
from collections.abc import Callable
from dataclasses import dataclass
from datetime import datetime
from typing import Sequence

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice


CARDAGENT_SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
CARDAGENT_TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
DEFAULT_DEVICE_NAME = "CardAgent"


@dataclass(slots=True)
class EchoStats:
    lines_received: int = 0
    lines_echoed: int = 0
    bytes_received: int = 0
    bytes_echoed: int = 0


class BleLineEchoSession:
    def __init__(self, client: BleakClient, verbose: bool = True) -> None:
        self._client = client
        self._verbose = verbose
        self._buffer = bytearray()
        self._stats = EchoStats()

    @property
    def stats(self) -> EchoStats:
        return self._stats

    async def start(self) -> None:
        await self._client.start_notify(CARDAGENT_TX_UUID, self._handle_notification)

    async def stop(self) -> None:
        try:
            await self._client.stop_notify(CARDAGENT_TX_UUID)
        except Exception:
            pass

    def _handle_notification(self, _: object, data: bytearray) -> None:
        self._stats.bytes_received += len(data)
        self._buffer.extend(data)

        while True:
            newline_index = self._buffer.find(b"\n")
            if newline_index < 0:
                break

            raw_line = bytes(self._buffer[:newline_index])
            del self._buffer[: newline_index + 1]
            line = raw_line.rstrip(b"\r").decode("utf-8", errors="replace")
            self._stats.lines_received += 1
            if self._verbose:
                print(f"{timestamp()} RX  {line}")
            asyncio.create_task(self._echo_line(line))

    async def _echo_line(self, line: str) -> None:
        payload = (line + "\n").encode("utf-8")
        await self._client.write_gatt_char(CARDAGENT_RX_UUID, payload, response=False)
        self._stats.lines_echoed += 1
        self._stats.bytes_echoed += len(payload)
        if self._verbose:
            print(f"{timestamp()} TX  {line}")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-ble-echo",
        description="Minimal BLE duplex echo test for CardAgent.",
    )
    parser.add_argument(
        "--name",
        type=str,
        default=DEFAULT_DEVICE_NAME,
        help="BLE device name hint. Default: CardAgent.",
    )
    parser.add_argument(
        "--address",
        type=str,
        default=None,
        help="Optional BLE device address/identifier. When set, skips name-based selection.",
    )
    parser.add_argument(
        "--scan-timeout",
        type=float,
        default=8.0,
        help="Seconds to scan when auto-discovering the device.",
    )
    parser.add_argument(
        "--runtime-seconds",
        type=float,
        default=0.0,
        help="Optional auto-stop duration in seconds. 0 means run until Ctrl+C.",
    )
    parser.add_argument(
        "--quiet",
        action="store_true",
        help="Suppress per-line RX/TX logs and show only connection summary.",
    )
    return parser


async def run_echo(
    *,
    name: str,
    address: str | None,
    scan_timeout: float,
    runtime_seconds: float,
    verbose: bool,
) -> int:
    device = await resolve_device(
        name=name,
        address=address,
        scan_timeout=scan_timeout,
    )
    if device is None:
        print(f"Did not find CardAgent BLE device. name={name!r}")
        return 1

    print(f"Connecting to {device.name or '(unnamed)'} [{device.address}]")
    async with BleakClient(device) as client:
        if not client.is_connected:
            print("BLE connection failed.")
            return 2

        print("Connected. Echo mode is active.")
        print(f"Service: {CARDAGENT_SERVICE_UUID}")
        print(f"TX notify -> host: {CARDAGENT_TX_UUID}")
        print(f"RX write  <- host: {CARDAGENT_RX_UUID}")

        session = BleLineEchoSession(client=client, verbose=verbose)
        await session.start()
        try:
            if runtime_seconds > 0:
                await asyncio.sleep(runtime_seconds)
            else:
                await wait_forever()
        except KeyboardInterrupt:
            print("\nStopping echo session...")
        finally:
            await session.stop()

        stats = session.stats
        print(
            "Summary: "
            f"rx_lines={stats.lines_received}, "
            f"echo_lines={stats.lines_echoed}, "
            f"rx_bytes={stats.bytes_received}, "
            f"echo_bytes={stats.bytes_echoed}"
        )
    return 0


async def resolve_device(
    *,
    name: str,
    address: str | None,
    scan_timeout: float,
) -> BLEDevice | None:
    if address:
        return await BleakScanner.find_device_by_address(address, timeout=scan_timeout)

    return await BleakScanner.find_device_by_filter(
        build_device_filter(name),
        timeout=scan_timeout,
    )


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
        run_echo(
            name=args.name,
            address=args.address,
            scan_timeout=args.scan_timeout,
            runtime_seconds=args.runtime_seconds,
            verbose=not args.quiet,
        )
    )


if __name__ == "__main__":
    raise SystemExit(main())
