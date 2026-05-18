"""Speech-over-BLE framing helpers plus a local simulation entrypoint."""

from __future__ import annotations

import argparse
import base64
import json
from dataclasses import dataclass, field
from pathlib import Path
from typing import Sequence

from typing import Protocol


BLE_SPEECH_BEGIN = "ASR_BEGIN"
BLE_SPEECH_CHUNK = "ASR_CHUNK"
BLE_SPEECH_END = "ASR_END"
BLE_SPEECH_ERROR = "ASR_ERROR"
BLE_TEXT_RESULT = "ASR_TEXT"
DEFAULT_AUDIO_FILENAME = "ble_input.wav"


@dataclass(slots=True)
class PendingSpeechSession:
    request_id: str
    filename: str = DEFAULT_AUDIO_FILENAME
    language: str | None = None
    prompt: str | None = None
    chunks: list[bytes] = field(default_factory=list)

    def append_chunk(self, payload: bytes) -> None:
        self.chunks.append(payload)

    def to_bytes(self) -> bytes:
        return b"".join(self.chunks)


class AsrEngineProtocol(Protocol):
    def transcribe_bytes(
        self,
        payload: bytes,
        *,
        filename: str,
        language: str | None = None,
        prompt: str | None = None,
        temperature: float = 0.0,
    ):
        ...


class BleSpeechFrameProcessor:
    def __init__(self, asr_engine: AsrEngineProtocol) -> None:
        self._asr_engine = asr_engine
        self._sessions: dict[str, PendingSpeechSession] = {}

    def process_line(self, line: str) -> list[str]:
        envelope = parse_json_line(line)
        frame_type = str(envelope.get("type", "")).strip().upper()

        if frame_type == BLE_SPEECH_BEGIN:
            return self._on_begin(envelope)
        if frame_type == BLE_SPEECH_CHUNK:
            return self._on_chunk(envelope)
        if frame_type == BLE_SPEECH_END:
            return self._on_end(envelope)
        return [build_error(envelope.get("id"), f"unsupported frame type: {frame_type or '(empty)'}")]

    def _on_begin(self, envelope: dict) -> list[str]:
        request_id = require_request_id(envelope)
        self._sessions[request_id] = PendingSpeechSession(
            request_id=request_id,
            filename=str(envelope.get("filename") or DEFAULT_AUDIO_FILENAME),
            language=normalize_optional_text(envelope.get("language")),
            prompt=normalize_optional_text(envelope.get("prompt")),
        )
        return []

    def _on_chunk(self, envelope: dict) -> list[str]:
        request_id = require_request_id(envelope)
        session = self._sessions.get(request_id)
        if session is None:
            return [build_error(request_id, "chunk received before begin")]

        encoded = str(envelope.get("data") or "")
        if not encoded:
            return [build_error(request_id, "chunk data is empty")]
        try:
            payload = base64.b64decode(encoded, validate=True)
        except Exception as exc:
            return [build_error(request_id, f"invalid base64 chunk: {exc}")]

        session.append_chunk(payload)
        return []

    def _on_end(self, envelope: dict) -> list[str]:
        request_id = require_request_id(envelope)
        session = self._sessions.pop(request_id, None)
        if session is None:
            return [build_error(request_id, "end received before begin")]

        payload = session.to_bytes()
        if not payload:
            return [build_error(request_id, "audio payload is empty")]

        result = self._asr_engine.transcribe_bytes(
            payload,
            filename=session.filename,
            language=session.language,
            prompt=session.prompt,
        )
        return [build_text_result(request_id, result)]


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-ble-asr-sim",
        description="Local simulation for BLE speech frame -> Groq ASR -> text response.",
    )
    parser.add_argument("audio", type=Path, help="Local audio file to simulate as BLE frames.")
    parser.add_argument(
        "--request-id",
        type=str,
        default="local-test-1",
        help="Logical request id for the simulated BLE speech exchange.",
    )
    parser.add_argument(
        "--filename",
        type=str,
        default=DEFAULT_AUDIO_FILENAME,
        help="Filename metadata exposed to the ASR engine.",
    )
    parser.add_argument(
        "--language",
        type=str,
        default=None,
        help="Optional language hint, for example zh or en.",
    )
    parser.add_argument(
        "--prompt",
        type=str,
        default=None,
        help="Optional ASR prompt hint.",
    )
    parser.add_argument(
        "--chunk-bytes",
        type=int,
        default=96,
        help="Simulated BLE chunk payload size before base64 encoding.",
    )
    parser.add_argument(
        "--model",
        type=str,
        default="whisper-large-v3-turbo",
        help="Groq ASR model name.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    audio_path = args.audio.expanduser().resolve()
    if not audio_path.exists():
        print(f"Audio file not found: {audio_path}")
        return 1

    from runtime.host.bridge.groq_asr import GroqAsrEngine

    engine = GroqAsrEngine(model=args.model)
    processor = BleSpeechFrameProcessor(engine)
    payload = audio_path.read_bytes()

    frames = build_simulated_frames(
        payload=payload,
        request_id=args.request_id,
        filename=args.filename,
        language=args.language,
        prompt=args.prompt,
        chunk_bytes=max(1, args.chunk_bytes),
    )

    responses: list[str] = []
    for frame in frames:
        print(f"IN  {frame}")
        responses.extend(processor.process_line(frame))

    for response in responses:
        print(f"OUT {response}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())


def build_simulated_frames(
    *,
    payload: bytes,
    request_id: str,
    filename: str,
    language: str | None,
    prompt: str | None,
    chunk_bytes: int,
) -> list[str]:
    frames = [
        json.dumps(
            {
                "type": BLE_SPEECH_BEGIN,
                "id": request_id,
                "filename": filename,
                "language": language,
                "prompt": prompt,
            },
            ensure_ascii=False,
            separators=(",", ":"),
        )
    ]

    for index in range(0, len(payload), chunk_bytes):
        chunk = payload[index : index + chunk_bytes]
        frames.append(
            json.dumps(
                {
                    "type": BLE_SPEECH_CHUNK,
                    "id": request_id,
                    "seq": index // chunk_bytes,
                    "data": base64.b64encode(chunk).decode("ascii"),
                },
                ensure_ascii=False,
                separators=(",", ":"),
            )
        )

    frames.append(
        json.dumps(
            {
                "type": BLE_SPEECH_END,
                "id": request_id,
            },
            ensure_ascii=False,
            separators=(",", ":"),
        )
    )
    return frames


def parse_json_line(line: str) -> dict:
    value = json.loads(line)
    if not isinstance(value, dict):
        raise ValueError("BLE speech line must be a JSON object.")
    return value


def require_request_id(envelope: dict) -> str:
    request_id = str(envelope.get("id") or "").strip()
    if not request_id:
        raise ValueError("BLE speech frame is missing id.")
    return request_id


def normalize_optional_text(value: object) -> str | None:
    text = str(value).strip() if value is not None else ""
    return text or None


def build_text_result(request_id: str, result: object) -> str:
    text = str(getattr(result, "text", "")).strip()
    model = str(getattr(result, "model", "unknown"))
    language = getattr(result, "language", None)
    return json.dumps(
        {
            "type": BLE_TEXT_RESULT,
            "id": request_id,
            "model": model,
            "language": language,
            "text": text,
        },
        ensure_ascii=False,
        separators=(",", ":"),
    )


def build_error(request_id: object, message: str) -> str:
    return json.dumps(
        {
            "type": BLE_SPEECH_ERROR,
            "id": request_id,
            "error": message,
        },
        ensure_ascii=False,
        separators=(",", ":"),
    )
