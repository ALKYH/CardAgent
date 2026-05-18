"""Minimal pairing + handshake verification for the reliable CardAgent BLE session."""

from __future__ import annotations

import argparse
import asyncio
from typing import Sequence

from runtime.host.bridge.ble_session import CardAgentBleSessionClient, DEFAULT_DEVICE_NAME


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-ble-handshake-test",
        description="Verify BLE auto-pairing, handshake, and minimal text duplex.",
    )
    parser.add_argument("--name", type=str, default=DEFAULT_DEVICE_NAME, help="BLE device name hint.")
    parser.add_argument("--address", type=str, default=None, help="Optional BLE device address.")
    parser.add_argument("--scan-timeout", type=float, default=8.0, help="Scan timeout in seconds.")
    parser.add_argument("--text", type=str, default="cardagent-handshake-test", help="Probe text to send.")
    parser.add_argument("--timeout", type=float, default=12.0, help="Wait timeout for a text response.")
    parser.add_argument("--list-devices", action="store_true", help="List scanned BLE devices before connecting.")
    parser.add_argument("--quiet", action="store_true", help="Suppress frame logs.")
    return parser


async def run_test(
    *,
    name: str,
    address: str | None,
    scan_timeout: float,
    text: str,
    timeout: float,
    list_devices: bool,
    verbose: bool,
) -> int:
    client = CardAgentBleSessionClient(
        device_name=name,
        device_address=address,
        scan_timeout=scan_timeout,
        pair=True,
        verbose=verbose,
    )

    if list_devices:
        await client.resolve_device()
        snapshot = client.get_last_scan_snapshot()
        if not snapshot:
            print("No BLE devices were discovered during the scan window.")
            return 3
        print("Discovered BLE devices:")
        for line in snapshot:
            print(f"  {line}")
        return 0

    await client.connect()
    print("Pairing and session handshake succeeded.")
    request_id = client.send_text(text)
    print(f"Sent probe text. request_id={request_id}")

    deadline = asyncio.get_running_loop().time() + timeout
    received = None
    while asyncio.get_running_loop().time() < deadline:
        message = client.pop_text_message()
        if message is not None:
            received = message
            break
        await asyncio.sleep(0.05)

    await client.close()

    if received is None:
        print("No text response received before timeout.")
        return 2

    print(f"Received text: {received.text}")
    return 0


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return asyncio.run(
        run_test(
            name=args.name,
            address=args.address,
            scan_timeout=args.scan_timeout,
            text=args.text,
            timeout=args.timeout,
            list_devices=args.list_devices,
            verbose=not args.quiet,
        )
    )


if __name__ == "__main__":
    raise SystemExit(main())
