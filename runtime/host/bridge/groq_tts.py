"""Groq TTS engine and local synthesis test entrypoint."""

from __future__ import annotations

import argparse
import os
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

from groq import Groq


DEFAULT_GROQ_BASE_URL = "https://api.groq.com"
DEFAULT_GROQ_TTS_MODEL = "canopylabs/orpheus-v1-english"
DEFAULT_GROQ_TTS_VOICE = "troy"


@dataclass(slots=True)
class TtsResult:
    output_path: Path
    model: str
    voice: str
    bytes_written: int
    response_format: str


class GroqTtsEngine:
    def __init__(
        self,
        *,
        api_key: str | None = None,
        model: str = DEFAULT_GROQ_TTS_MODEL,
        voice: str = DEFAULT_GROQ_TTS_VOICE,
        base_url: str = DEFAULT_GROQ_BASE_URL,
    ) -> None:
        resolved_key = api_key or os.getenv("GROQ_API_KEY")
        if not resolved_key:
            raise RuntimeError("GROQ_API_KEY is not set.")

        self._client = Groq(api_key=resolved_key, base_url=base_url)
        self._model = model
        self._voice = voice

    @property
    def model(self) -> str:
        return self._model

    @property
    def voice(self) -> str:
        return self._voice

    def synthesize_to_file(
        self,
        text: str,
        output_path: Path,
        *,
        response_format: str = "wav",
    ) -> TtsResult:
        output_path.parent.mkdir(parents=True, exist_ok=True)
        response = self._client.audio.speech.create(
            model=self._model,
            voice=self._voice,
            input=text,
            response_format=response_format,
        )
        response.write_to_file(output_path)

        bytes_written = output_path.stat().st_size
        return TtsResult(
            output_path=output_path,
            model=self._model,
            voice=self._voice,
            bytes_written=bytes_written,
            response_format=response_format,
        )


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-groq-tts-test",
        description="Local Groq TTS test that writes audio to a file.",
    )
    parser.add_argument(
        "--text",
        type=str,
        default="Hello from CardAgent runtime. This is a Groq text to speech test.",
        help="Text to synthesize.",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=Path("runtime/data/cache/groq-tts-test.wav"),
        help="Target audio file path.",
    )
    parser.add_argument(
        "--model",
        type=str,
        default=os.getenv("CARDAGENT_GROQ_TTS_MODEL", DEFAULT_GROQ_TTS_MODEL),
        help="Groq TTS model name.",
    )
    parser.add_argument(
        "--voice",
        type=str,
        default=os.getenv("CARDAGENT_GROQ_TTS_VOICE", DEFAULT_GROQ_TTS_VOICE),
        help="Groq TTS voice name.",
    )
    parser.add_argument(
        "--format",
        type=str,
        default="wav",
        help="Response format, for example wav or mp3.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    engine = GroqTtsEngine(model=args.model, voice=args.voice)
    output_path = args.output.expanduser().resolve()
    result = engine.synthesize_to_file(
        args.text,
        output_path,
        response_format=args.format,
    )
    print(f"Model   : {result.model}")
    print(f"Voice   : {result.voice}")
    print(f"Format  : {result.response_format}")
    print(f"Output  : {result.output_path}")
    print(f"Bytes   : {result.bytes_written}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
