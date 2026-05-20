"""BLE handshake plus network audio bridge for CardAgent voice transport."""

from __future__ import annotations

import argparse
import asyncio
import os
import socket
import subprocess
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Sequence

from runtime.host.bridge.audio_codec import ULAW_MIME_TYPE
from runtime.host.bridge.audio_codec import decode_transport_audio_to_wav_bytes
from runtime.host.bridge.audio_codec import load_audio_for_transport
from runtime.host.bridge.audio_codec import wav_bytes_to_ulaw
from runtime.host.bridge.ble_session import CardAgentBleSessionClient
from runtime.host.bridge.ble_session import DEFAULT_DEVICE_NAME
from runtime.host.bridge.ble_session import NetworkAudioEndpoint
from runtime.host.bridge.groq_asr import DEFAULT_GROQ_MODEL
from runtime.host.bridge.groq_asr import GroqAsrEngine
from runtime.host.bridge.groq_tts import DEFAULT_GROQ_TTS_MODEL
from runtime.host.bridge.groq_tts import DEFAULT_GROQ_TTS_VOICE
from runtime.host.bridge.groq_tts import GroqTtsEngine


FRAME_MAGIC = b"\xCA\xA2"
FRAME_VERSION = 1
FRAME_TYPE_BEGIN = 1
FRAME_TYPE_CHUNK = 2
FRAME_TYPE_END = 3
FRAME_HEADER_SIZE = 20


@dataclass(slots=True)
class BridgeServices:
    asr: GroqAsrEngine | None = None
    tts: GroqTtsEngine | None = None


@dataclass(slots=True)
class OutboundAudioJob:
    payload: bytes
    filename: str
    mime_type: str


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-ble-voice-bridge",
        description="Use BLE for pairing/handshake, then bridge CardAgent voice over TCP audio transport.",
    )
    parser.add_argument("--name", type=str, default=DEFAULT_DEVICE_NAME, help="BLE device name hint.")
    parser.add_argument("--address", type=str, default=None, help="Optional BLE device address.")
    parser.add_argument("--scan-timeout", type=float, default=8.0, help="BLE scan timeout in seconds.")
    parser.add_argument("--runtime-seconds", type=float, default=0.0, help="Auto-stop duration. 0 means run until Ctrl+C.")
    parser.add_argument("--audio-path", type=Path, default=None, help="Optional local audio file to send to the card after handshake.")
    parser.add_argument("--tts-text", type=str, default=None, help="Optional text to synthesize and send to the card.")
    parser.add_argument("--save-dir", type=Path, default=Path("runtime/data/cache/net_voice"), help="Directory for received voice clips.")
    parser.add_argument("--send-delay", type=float, default=0.5, help="Seconds to wait after handshake before sending outbound media.")
    parser.add_argument("--no-autoplay", action="store_true", help="Do not auto-play received audio on the PC.")
    parser.add_argument("--disable-asr", action="store_true", help="Do not transcribe inbound card audio with Groq ASR.")
    parser.add_argument("--no-text-return", action="store_true", help="Do not send ASR text results back to the card.")
    parser.add_argument("--language", type=str, default=None, help="Optional ASR language hint, for example zh or en.")
    parser.add_argument("--prompt", type=str, default=None, help="Optional ASR prompt hint.")
    parser.add_argument("--asr-model", type=str, default=DEFAULT_GROQ_MODEL, help="Groq ASR model name.")
    parser.add_argument("--tts-model", type=str, default=DEFAULT_GROQ_TTS_MODEL, help="Groq TTS model name.")
    parser.add_argument("--voice", type=str, default=DEFAULT_GROQ_TTS_VOICE, help="Groq TTS voice name.")
    parser.add_argument("--quiet", action="store_true", help="Suppress per-frame session logs.")
    return parser


async def run_bridge(
    *,
    name: str,
    address: str | None,
    scan_timeout: float,
    runtime_seconds: float,
    audio_path: Path | None,
    tts_text: str | None,
    save_dir: Path,
    send_delay: float,
    autoplay: bool,
    enable_asr: bool,
    return_text_to_card: bool,
    language: str | None,
    prompt: str | None,
    asr_model: str,
    tts_model: str,
    tts_voice: str,
    verbose: bool,
) -> int:
    services = BridgeServices(
        asr=None if not enable_asr else GroqAsrEngine(model=asr_model),
        tts=None if tts_text is None else GroqTtsEngine(model=tts_model, voice=tts_voice),
    )

    client = CardAgentBleSessionClient(
        device_name=name,
        device_address=address,
        scan_timeout=scan_timeout,
        pair=True,
        verbose=verbose,
    )

    saved_count = 0
    outbound_tasks: list[asyncio.Task] = []

    try:
        await client.connect()
        print("BLE control link connected. Waiting for network audio endpoint...")
        listen_host = resolve_local_host()
        listen_port = 24680
        client.announce_network_audio(listen_host, listen_port)
        endpoint = await client.wait_for_network_audio(timeout=12.0)
        print(f"Network audio endpoint ready: host={endpoint.host}:{endpoint.port} local={listen_host}:{listen_port}")

        outbound_jobs = build_outbound_jobs(
            audio_path=audio_path,
            tts_text=tts_text,
            services=services,
            save_dir=save_dir,
        )
        for job in outbound_jobs:
            outbound_tasks.append(
                asyncio.create_task(
                    send_audio_after_delay(
                        endpoint,
                        job.payload,
                        filename=job.filename,
                        mime_type=job.mime_type,
                        delay_seconds=max(0.0, send_delay),
                    )
                )
            )

        deadline = None
        if runtime_seconds > 0:
            deadline = asyncio.get_running_loop().time() + runtime_seconds

        while True:
            if deadline is not None and asyncio.get_running_loop().time() >= deadline:
                break

            text_message = client.pop_text_message()
            if text_message is not None:
                print(f"{timestamp()} RX TEXT {text_message.text}")
                continue

            audio_message = await asyncio.to_thread(receive_audio_once, listen_host, listen_port, 0.2)
            if audio_message is not None:
                saved_path = persist_audio_message(
                    save_dir=save_dir,
                    filename=audio_message.filename,
                    mime_type=audio_message.mime_type,
                    payload=audio_message.payload,
                )
                saved_count += 1
                print(f"{timestamp()} RX AUDIO saved={saved_path} mime={audio_message.mime_type} bytes={len(audio_message.payload)}")
                if autoplay:
                    maybe_play_audio(saved_path)
                if services.asr is not None:
                    result = services.asr.transcribe_file(saved_path, language=language, prompt=prompt)
                    text = result.text or "(empty transcription)"
                    print(f"{timestamp()} ASR TEXT {text}")
                    if return_text_to_card:
                        request_id = client.send_text(f"[ASR] {text}")
                        print(f"{timestamp()} TX TEXT request_id={request_id}")
                continue

            await asyncio.sleep(0.05)
    except RuntimeError as exc:
        print(str(exc))
        snapshot = client.get_last_scan_snapshot()
        if snapshot:
            print("Discovered BLE devices during scan:")
            for line in snapshot:
                print(f"  {line}")
        return 1
    except TimeoutError as exc:
        print(str(exc))
        return 2
    except KeyboardInterrupt:
        print("\nStopping BLE/network voice bridge...")
    finally:
        for task in outbound_tasks:
            try:
                await task
            except Exception as exc:
                print(f"Outbound audio task failed: {exc}")
        await client.close()

    print(f"Saved voice clips: {saved_count}")
    return 0


@dataclass(slots=True)
class NetworkAudioMessage:
    filename: str
    mime_type: str
    payload: bytes


def build_outbound_jobs(
    *,
    audio_path: Path | None,
    tts_text: str | None,
    services: BridgeServices,
    save_dir: Path,
) -> list[OutboundAudioJob]:
    jobs: list[OutboundAudioJob] = []

    if audio_path is not None:
        prepared = load_audio_for_transport(audio_path)
        jobs.append(
            OutboundAudioJob(
                payload=prepared.payload,
                filename=prepared.filename,
                mime_type=prepared.mime_type,
            )
        )

    if tts_text is not None:
        if services.tts is None:
            raise RuntimeError("TTS service is not initialized.")
        cache_dir = save_dir.expanduser().resolve()
        cache_dir.mkdir(parents=True, exist_ok=True)
        tts_output = cache_dir / f"tts-{datetime.now().strftime('%Y%m%d-%H%M%S')}.wav"
        services.tts.synthesize_to_file(tts_text, tts_output, response_format="wav")
        jobs.append(
            OutboundAudioJob(
                payload=wav_bytes_to_ulaw(tts_output.read_bytes()),
                filename=tts_output.stem + ".ulaw",
                mime_type=ULAW_MIME_TYPE,
            )
        )

    return jobs


async def send_audio_after_delay(
    endpoint: NetworkAudioEndpoint,
    payload: bytes,
    *,
    filename: str,
    mime_type: str,
    delay_seconds: float,
) -> None:
    await asyncio.sleep(delay_seconds)
    await asyncio.to_thread(send_audio_over_network, endpoint, payload, filename, mime_type)
    print(f"{timestamp()} TX AUDIO file={filename} mime={mime_type} bytes={len(payload)}")


def send_audio_over_network(
    endpoint: NetworkAudioEndpoint,
    payload: bytes,
    filename: str,
    mime_type: str,
) -> None:
    with socket.create_connection((endpoint.host, endpoint.port), timeout=6.0) as sock:
        sock.settimeout(6.0)
        write_frame(sock, FRAME_TYPE_BEGIN, b"", 0, 8000, 1)
        sequence = 0
        for offset in range(0, len(payload), 512):
            chunk = payload[offset : offset + 512]
            write_frame(sock, FRAME_TYPE_CHUNK, chunk, sequence, 8000, 1)
            sequence += 1
        write_frame(sock, FRAME_TYPE_END, b"", sequence, 8000, 1)


def receive_audio_once(host: str, port: int, timeout_seconds: float) -> NetworkAudioMessage | None:
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind((host, port))
        server.listen(1)
        server.settimeout(timeout_seconds)
        conn, _ = server.accept()
        with conn:
            conn.settimeout(timeout_seconds)
            return read_audio_message(conn)
    except OSError:
        return None
    finally:
        server.close()


def read_audio_message(sock: socket.socket) -> NetworkAudioMessage | None:
    payload_parts: list[bytes] = []
    started = False
    mime_type = ULAW_MIME_TYPE

    while True:
        header = recv_exact(sock, FRAME_HEADER_SIZE)
        if header is None:
            return None
        if header[0:2] != FRAME_MAGIC or header[2] != FRAME_VERSION:
            return None

        frame_type = header[3]
        sequence = int.from_bytes(header[4:8], "big", signed=False)
        payload_size = int.from_bytes(header[8:12], "big", signed=False)
        payload = recv_exact(sock, payload_size)
        if payload is None:
            return None

        if frame_type == FRAME_TYPE_BEGIN:
            started = True
            continue
        if not started:
            return None
        if frame_type == FRAME_TYPE_CHUNK:
            payload_parts.append(payload)
            continue
        if frame_type == FRAME_TYPE_END:
            return NetworkAudioMessage(
                filename=f"seq-{sequence}.ulaw",
                mime_type=mime_type,
                payload=b"".join(payload_parts),
            )


def write_frame(
    sock: socket.socket,
    frame_type: int,
    payload: bytes,
    sequence: int,
    sample_rate: int,
    channels: int,
) -> None:
    header = bytearray(FRAME_HEADER_SIZE)
    header[0:2] = FRAME_MAGIC
    header[2] = FRAME_VERSION
    header[3] = frame_type
    header[4:8] = sequence.to_bytes(4, "big", signed=False)
    header[8:12] = len(payload).to_bytes(4, "big", signed=False)
    header[12:16] = sample_rate.to_bytes(4, "big", signed=False)
    header[16] = channels & 0xFF
    sock.sendall(header)
    if payload:
        sock.sendall(payload)


def recv_exact(sock: socket.socket, size: int) -> bytes | None:
    chunks = bytearray()
    while len(chunks) < size:
        try:
            chunk = sock.recv(size - len(chunks))
        except OSError:
            return None
        if not chunk:
            return None
        chunks.extend(chunk)
    return bytes(chunks)


def persist_audio_message(*, save_dir: Path, filename: str, mime_type: str, payload: bytes) -> Path:
    resolved_dir = save_dir.expanduser().resolve()
    resolved_dir.mkdir(parents=True, exist_ok=True)

    safe_stem = sanitize_filename(Path(filename or "voice").stem or "voice")
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    output_path = resolved_dir / f"{stamp}-{safe_stem}.wav"
    output_path.write_bytes(decode_transport_audio_to_wav_bytes(payload, mime_type))
    return output_path


def maybe_play_audio(audio_path: Path) -> None:
    if os.name == "nt":
        try:
            import winsound

            winsound.PlaySound(str(audio_path), winsound.SND_FILENAME | winsound.SND_ASYNC)
            return
        except Exception:
            return

    try:
        if os.name == "posix":
            subprocess.Popen(
                ["ffplay", "-nodisp", "-autoexit", str(audio_path)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
    except Exception:
        pass


def sanitize_filename(value: str) -> str:
    cleaned = "".join(ch if ch.isalnum() or ch in {"-", "_"} else "_" for ch in value.strip())
    return cleaned or "voice"


def timestamp() -> str:
    return datetime.now().strftime("%H:%M:%S")


def resolve_local_host() -> str:
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(("8.8.8.8", 80))
            return probe.getsockname()[0]
    except OSError:
        return "127.0.0.1"


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return asyncio.run(
        run_bridge(
            name=args.name,
            address=args.address,
            scan_timeout=args.scan_timeout,
            runtime_seconds=args.runtime_seconds,
            audio_path=args.audio_path,
            tts_text=args.tts_text,
            save_dir=args.save_dir,
            send_delay=args.send_delay,
            autoplay=not args.no_autoplay,
            enable_asr=not args.disable_asr,
            return_text_to_card=not args.no_text_return,
            language=args.language,
            prompt=args.prompt,
            asr_model=args.asr_model,
            tts_model=args.tts_model,
            tts_voice=args.voice,
            verbose=not args.quiet,
        )
    )


if __name__ == "__main__":
    raise SystemExit(main())
