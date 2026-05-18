"""Groq ASR engine and local audio transcription test entrypoint."""

from __future__ import annotations

import argparse
import io
import json
import os
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

from groq import Groq


DEFAULT_GROQ_BASE_URL = "https://api.groq.com"
DEFAULT_GROQ_MODEL = "whisper-large-v3-turbo"


@dataclass(slots=True)
class AsrResult:
    text: str
    model: str
    language: str | None = None
    duration: float | None = None
    raw: dict | None = None


class GroqAsrEngine:
    def __init__(
        self,
        *,
        api_key: str | None = None,
        model: str = DEFAULT_GROQ_MODEL,
        base_url: str = DEFAULT_GROQ_BASE_URL,
    ) -> None:
        resolved_key = api_key or os.getenv("GROQ_API_KEY")
        if not resolved_key:
            raise RuntimeError("GROQ_API_KEY is not set.")

        self._client = Groq(api_key=resolved_key, base_url=base_url)
        self._model = model

    @property
    def model(self) -> str:
        return self._model

    def transcribe_file(
        self,
        audio_path: Path,
        *,
        language: str | None = None,
        prompt: str | None = None,
        temperature: float = 0.0,
    ) -> AsrResult:
        payload = audio_path.read_bytes()
        return self.transcribe_bytes(
            payload,
            filename=audio_path.name,
            language=language,
            prompt=prompt,
            temperature=temperature,
        )

    def transcribe_bytes(
        self,
        payload: bytes,
        *,
        filename: str,
        language: str | None = None,
        prompt: str | None = None,
        temperature: float = 0.0,
    ) -> AsrResult:
        audio_file = (filename, io.BytesIO(payload))
        response = self._client.audio.transcriptions.create(
            file=audio_file,
            model=self._model,
            language=language,
            prompt=prompt,
            temperature=temperature,
            response_format="verbose_json",
        )
        raw = model_to_dict(response)
        return AsrResult(
            text=str(raw.get("text", "")).strip(),
            model=self._model,
            language=raw.get("language"),
            duration=coerce_float(raw.get("duration")),
            raw=raw,
        )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-groq-asr-test",
        description="Local Groq ASR test for an audio file.",
    )
    parser.add_argument("audio", type=Path, help="Local audio file path.")
    parser.add_argument(
        "--model",
        type=str,
        default=os.getenv("CARDAGENT_GROQ_ASR_MODEL", DEFAULT_GROQ_MODEL),
        help="Groq ASR model name.",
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
        help="Optional domain prompt for transcription biasing.",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Print full JSON payload returned by the Groq client.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    audio_path = args.audio.expanduser().resolve()
    if not audio_path.exists():
        print(f"Audio file not found: {audio_path}")
        return 1

    engine = GroqAsrEngine(model=args.model)
    result = engine.transcribe_file(
        audio_path,
        language=args.language,
        prompt=args.prompt,
    )
    print(f"Model   : {result.model}")
    print(f"Audio   : {audio_path}")
    print(f"Language: {result.language or 'unknown'}")
    if result.duration is not None:
        print(f"Duration: {result.duration:.2f}s")
    print("Text")
    print("-" * 72)
    print(result.text or "(empty transcription)")
    if args.json and result.raw is not None:
        print("-" * 72)
        print(json.dumps(result.raw, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())


def model_to_dict(value: object) -> dict:
    if hasattr(value, "model_dump"):
        return value.model_dump()
    if hasattr(value, "dict"):
        return value.dict()
    if isinstance(value, dict):
        return value
    raise TypeError(f"Unsupported Groq response type: {type(value)!r}")


def coerce_float(value: object) -> float | None:
    if value is None:
        return None
    try:
        return float(value)
    except (TypeError, ValueError):
        return None
