"""Unified installed CLI entrypoint for CardAgent runtime debug services."""

from __future__ import annotations

import argparse
from pathlib import Path
from typing import Sequence

from runtime.host.config.loader import load_dotenv_file


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="cardagent-debug",
        description="Unified debug launcher for CardAgent runtime services.",
    )
    parser.add_argument(
        "--workspace",
        type=Path,
        default=Path.cwd(),
        help="Workspace root used to locate .env and runtime-relative outputs.",
    )
    parser.add_argument(
        "--service",
        choices=["runtime", "asr", "tts", "ble-handshake-test", "ble-echo", "ble-voice-bridge", "ble-asr-sim", "ble-asr-bridge"],
        default="runtime",
        help="Which service to start.",
    )
    parser.add_argument("--interactive", action="store_true", help="Runtime service only.")
    parser.add_argument("--prompt", type=str, default=None, help="Runtime prompt, if any.")
    parser.add_argument(
        "--mode",
        choices=["auto", "plan-execute", "react"],
        default="auto",
        help="Runtime execution mode.",
    )
    parser.add_argument(
        "--output-format",
        choices=["terminal", "markdown", "plain"],
        default="terminal",
        help="Runtime output format.",
    )
    parser.add_argument(
        "--prompt-rewrite",
        choices=["auto", "on", "off"],
        default="auto",
        help="Runtime prompt rewrite mode.",
    )
    parser.add_argument("--audio-path", type=Path, default=None, help="Audio file for ASR/simulation.")
    parser.add_argument("--tts-text", type=str, default=None, help="Text to synthesize and send over BLE voice bridge.")
    parser.add_argument(
        "--text",
        type=str,
        default="Hello from CardAgent runtime. This is a Groq text to speech debug run.",
        help="TTS input text.",
    )
    parser.add_argument(
        "--output-path",
        type=Path,
        default=None,
        help="Output audio path for TTS. Defaults into runtime/data/cache.",
    )
    parser.add_argument("--device-name", type=str, default="CardAgent", help="BLE device name hint.")
    parser.add_argument("--device-address", type=str, default=None, help="BLE device address override.")
    parser.add_argument("--runtime-seconds", type=float, default=0.0, help="BLE service auto-stop duration.")
    parser.add_argument("--scan-timeout", type=float, default=8.0, help="BLE scan timeout in seconds.")
    parser.add_argument("--list-devices", action="store_true", help="BLE handshake test only: list discovered devices.")
    parser.add_argument("--language", type=str, default=None, help="ASR language hint.")
    parser.add_argument("--voice", type=str, default=None, help="TTS voice override.")
    parser.add_argument("--model", type=str, default=None, help="Model override for ASR/TTS/BLE-ASR.")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    workspace = args.workspace.expanduser().resolve()
    load_dotenv_file(workspace / ".env")

    if args.service == "runtime":
        from runtime.host.app.cli import main as runtime_main

        runtime_args = [
            "--workspace",
            str(workspace),
            "--mode",
            args.mode,
            "--output-format",
            args.output_format,
            "--prompt-rewrite",
            args.prompt_rewrite,
        ]
        if args.interactive:
            runtime_args.append("--interactive")
        if args.prompt:
            runtime_args.extend(["--prompt", args.prompt])
        return runtime_main(runtime_args)

    if args.service == "asr":
        if args.audio_path is None:
            raise SystemExit("Service 'asr' requires --audio-path.")
        from runtime.host.bridge.groq_asr import main as asr_main

        asr_args = [str(args.audio_path.expanduser().resolve())]
        if args.language:
            asr_args.extend(["--language", args.language])
        if args.model:
            asr_args.extend(["--model", args.model])
        return asr_main(asr_args)

    if args.service == "tts":
        from runtime.host.bridge.groq_tts import main as tts_main

        output_path = (
            args.output_path.expanduser().resolve()
            if args.output_path is not None
            else (workspace / "runtime" / "data" / "cache" / "groq-tts-test.wav").resolve()
        )
        tts_args = ["--text", args.text, "--output", str(output_path)]
        if args.voice:
            tts_args.extend(["--voice", args.voice])
        if args.model:
            tts_args.extend(["--model", args.model])
        return tts_main(tts_args)

    if args.service == "ble-echo":
        from runtime.host.bridge.ble_echo import main as ble_echo_main

        ble_args = ["--name", args.device_name, "--scan-timeout", str(args.scan_timeout)]
        if args.device_address:
            ble_args.extend(["--address", args.device_address])
        if args.runtime_seconds > 0:
            ble_args.extend(["--runtime-seconds", str(args.runtime_seconds)])
        return ble_echo_main(ble_args)

    if args.service == "ble-voice-bridge":
        from runtime.host.bridge.ble_voice_bridge import main as ble_voice_bridge_main

        ble_args = ["--name", args.device_name, "--scan-timeout", str(args.scan_timeout)]
        if args.device_address:
            ble_args.extend(["--address", args.device_address])
        if args.audio_path:
            ble_args.extend(["--audio-path", str(args.audio_path.expanduser().resolve())])
        if args.tts_text:
            ble_args.extend(["--tts-text", args.tts_text])
        if args.runtime_seconds > 0:
            ble_args.extend(["--runtime-seconds", str(args.runtime_seconds)])
        if args.language:
            ble_args.extend(["--language", args.language])
        if args.prompt:
            ble_args.extend(["--prompt", args.prompt])
        if args.model:
            ble_args.extend(["--asr-model", args.model])
            ble_args.extend(["--tts-model", args.model])
        if args.voice:
            ble_args.extend(["--voice", args.voice])
        return ble_voice_bridge_main(ble_args)

    if args.service == "ble-handshake-test":
        from runtime.host.bridge.ble_handshake_test import main as ble_handshake_main

        ble_args = ["--name", args.device_name, "--scan-timeout", str(args.scan_timeout)]
        if args.device_address:
            ble_args.extend(["--address", args.device_address])
        if args.prompt:
            ble_args.extend(["--text", args.prompt])
        if args.list_devices:
            ble_args.append("--list-devices")
        return ble_handshake_main(ble_args)

    if args.service == "ble-asr-sim":
        if args.audio_path is None:
            raise SystemExit("Service 'ble-asr-sim' requires --audio-path.")
        from runtime.host.bridge.ble_speech import main as ble_sim_main

        ble_args = [str(args.audio_path.expanduser().resolve())]
        if args.language:
            ble_args.extend(["--language", args.language])
        if args.model:
            ble_args.extend(["--model", args.model])
        return ble_sim_main(ble_args)

    if args.service == "ble-asr-bridge":
        from runtime.host.bridge.ble_asr_bridge import main as ble_asr_bridge_main

        ble_args = ["--name", args.device_name, "--scan-timeout", str(args.scan_timeout)]
        if args.device_address:
            ble_args.extend(["--address", args.device_address])
        if args.runtime_seconds > 0:
            ble_args.extend(["--runtime-seconds", str(args.runtime_seconds)])
        if args.model:
            ble_args.extend(["--model", args.model])
        return ble_asr_bridge_main(ble_args)

    raise SystemExit(f"Unsupported service: {args.service}")


if __name__ == "__main__":
    raise SystemExit(main())
