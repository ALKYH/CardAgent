"""Audio conversion helpers for CardAgent voice transport."""

from __future__ import annotations

import io
import struct
import wave
from dataclasses import dataclass
from pathlib import Path


ULAW_MIME_TYPE = "audio/g711-ulaw;rate=8000;channels=1"
PCM16_MIME_TYPE = "audio/pcm-s16le"
TARGET_SAMPLE_RATE = 8000
TARGET_CHANNELS = 1
TARGET_SAMPLE_WIDTH = 2
ULAW_BIAS = 0x84
ULAW_CLIP = 32635


@dataclass(slots=True)
class PreparedAudio:
    payload: bytes
    filename: str
    mime_type: str


def load_audio_for_transport(audio_path: Path) -> PreparedAudio:
    resolved = audio_path.expanduser().resolve()
    suffix = resolved.suffix.lower()

    if suffix in {".ulaw", ".mulaw", ".g711", ".g711u"}:
        payload = resolved.read_bytes()
        return PreparedAudio(payload=payload, filename=resolved.stem + ".ulaw", mime_type=ULAW_MIME_TYPE)

    if suffix in {".pcm", ".raw"}:
        payload = resolved.read_bytes()
        pcm16 = ensure_aligned_pcm16(payload)
        return PreparedAudio(
            payload=pcm16_bytes_to_ulaw(pcm16),
            filename=resolved.stem + ".ulaw",
            mime_type=ULAW_MIME_TYPE,
        )

    if suffix == ".wav":
        pcm16 = read_wav_as_pcm16(resolved)
        return PreparedAudio(
            payload=pcm16_bytes_to_ulaw(pcm16),
            filename=resolved.stem + ".ulaw",
            mime_type=ULAW_MIME_TYPE,
        )

    raise ValueError(f"Unsupported audio file type: {resolved.suffix or '(no extension)'}")


def decode_transport_audio_to_wav_bytes(payload: bytes, mime_type: str) -> bytes:
    normalized = mime_type.strip().lower()
    if normalized.startswith("audio/g711-ulaw") or normalized.startswith("audio/basic"):
        pcm16 = ulaw_bytes_to_pcm16(payload)
        return wrap_pcm16_as_wav_bytes(pcm16)

    if normalized.startswith(PCM16_MIME_TYPE):
        pcm16 = ensure_aligned_pcm16(payload)
        return wrap_pcm16_as_wav_bytes(pcm16)

    raise ValueError(f"Unsupported transport audio mime type: {mime_type}")


def load_audio_for_ble(audio_path: Path) -> PreparedAudio:
    return load_audio_for_transport(audio_path)


def decode_ble_audio_to_wav_bytes(payload: bytes, mime_type: str) -> bytes:
    return decode_transport_audio_to_wav_bytes(payload, mime_type)


def read_wav_as_pcm16(audio_path: Path) -> bytes:
    with wave.open(str(audio_path), "rb") as handle:
        if handle.getcomptype() != "NONE":
            raise ValueError("Compressed WAV is not supported.")

        channels = handle.getnchannels()
        sample_width = handle.getsampwidth()
        frame_rate = handle.getframerate()
        frames = handle.readframes(handle.getnframes())

    if channels not in {1, 2}:
        raise ValueError(f"Only mono/stereo WAV is supported. channels={channels}")
    if sample_width not in {1, 2, 3, 4}:
        raise ValueError(f"Unsupported WAV sample width: {sample_width}")

    mono_samples = unpack_wav_samples(frames, sample_width, channels)
    resampled_samples = resample_linear(mono_samples, frame_rate, TARGET_SAMPLE_RATE)
    return pack_pcm16_samples(resampled_samples)


def wrap_pcm16_as_wav_bytes(pcm16_payload: bytes) -> bytes:
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as handle:
        handle.setnchannels(TARGET_CHANNELS)
        handle.setsampwidth(TARGET_SAMPLE_WIDTH)
        handle.setframerate(TARGET_SAMPLE_RATE)
        handle.writeframes(pcm16_payload)
    return buffer.getvalue()


def ensure_aligned_pcm16(payload: bytes) -> bytes:
    if len(payload) % TARGET_SAMPLE_WIDTH != 0:
        raise ValueError("PCM payload size must be aligned to 16-bit samples.")
    return payload


def wav_bytes_to_ulaw(payload: bytes) -> bytes:
    with wave.open(io.BytesIO(payload), "rb") as handle:
        if handle.getcomptype() != "NONE":
            raise ValueError("Compressed WAV is not supported.")

        channels = handle.getnchannels()
        sample_width = handle.getsampwidth()
        frame_rate = handle.getframerate()
        frames = handle.readframes(handle.getnframes())

    if channels not in {1, 2}:
        raise ValueError(f"Only mono/stereo WAV is supported. channels={channels}")
    if sample_width not in {1, 2, 3, 4}:
        raise ValueError(f"Unsupported WAV sample width: {sample_width}")

    mono_samples = unpack_wav_samples(frames, sample_width, channels)
    resampled_samples = resample_linear(mono_samples, frame_rate, TARGET_SAMPLE_RATE)
    return pack_ulaw_samples(resampled_samples)


def pcm16_bytes_to_ulaw(payload: bytes) -> bytes:
    samples = struct.unpack("<" + "h" * (len(payload) // 2), payload)
    return bytes(pcm16_to_ulaw_sample(sample) for sample in samples)


def ulaw_bytes_to_pcm16(payload: bytes) -> bytes:
    samples = [ulaw_to_pcm16_sample(value) for value in payload]
    return pack_pcm16_samples(samples)


def pack_ulaw_samples(samples: list[int]) -> bytes:
    return bytes(pcm16_to_ulaw_sample(clamp_pcm16(sample)) for sample in samples)


def pcm16_to_ulaw_sample(sample: int) -> int:
    sign = 0
    if sample < 0:
        sign = 0x80
        sample = -sample
    if sample > ULAW_CLIP:
        sample = ULAW_CLIP

    sample += ULAW_BIAS
    exponent = 7
    mask = 0x4000
    while exponent > 0 and (sample & mask) == 0:
        exponent -= 1
        mask >>= 1
    mantissa = (sample >> (exponent + 3)) & 0x0F
    return (~(sign | (exponent << 4) | mantissa)) & 0xFF


def ulaw_to_pcm16_sample(value: int) -> int:
    value = (~value) & 0xFF
    sign = value & 0x80
    exponent = (value >> 4) & 0x07
    mantissa = value & 0x0F
    sample = ((mantissa << 3) + ULAW_BIAS) << exponent
    sample -= ULAW_BIAS
    return -sample if sign else sample


def unpack_wav_samples(frames: bytes, sample_width: int, channels: int) -> list[int]:
    bytes_per_frame = sample_width * channels
    if bytes_per_frame == 0 or len(frames) % bytes_per_frame != 0:
        raise ValueError("WAV frame data is malformed.")

    mono_samples: list[int] = []
    for offset in range(0, len(frames), bytes_per_frame):
        channel_values: list[int] = []
        for channel in range(channels):
            start = offset + channel * sample_width
            end = start + sample_width
            channel_values.append(decode_pcm_sample(frames[start:end], sample_width))
        mono_samples.append(sum(channel_values) // len(channel_values))
    return mono_samples


def decode_pcm_sample(chunk: bytes, sample_width: int) -> int:
    if sample_width == 1:
        return (chunk[0] - 128) << 8
    if sample_width == 2:
        return struct.unpack("<h", chunk)[0]
    if sample_width == 3:
        raw = int.from_bytes(chunk, byteorder="little", signed=False)
        if raw & 0x800000:
            raw -= 0x1000000
        return raw >> 8
    if sample_width == 4:
        return struct.unpack("<i", chunk)[0] >> 16
    raise ValueError(f"Unsupported PCM sample width: {sample_width}")


def resample_linear(samples: list[int], src_rate: int, dst_rate: int) -> list[int]:
    if not samples:
        return []
    if src_rate <= 0 or dst_rate <= 0:
        raise ValueError("Sample rates must be positive.")
    if src_rate == dst_rate:
        return [clamp_pcm16(value) for value in samples]
    if len(samples) == 1:
        return [clamp_pcm16(samples[0])]

    output_length = max(1, round(len(samples) * dst_rate / src_rate))
    if output_length == 1:
        return [clamp_pcm16(samples[0])]

    result: list[int] = []
    step = (len(samples) - 1) / (output_length - 1)
    for index in range(output_length):
        position = index * step
        left_index = int(position)
        right_index = min(left_index + 1, len(samples) - 1)
        fraction = position - left_index
        left_value = samples[left_index]
        right_value = samples[right_index]
        interpolated = round(left_value + (right_value - left_value) * fraction)
        result.append(clamp_pcm16(interpolated))
    return result


def pack_pcm16_samples(samples: list[int]) -> bytes:
    if not samples:
        return b""
    clamped = [clamp_pcm16(sample) for sample in samples]
    return struct.pack("<" + "h" * len(clamped), *clamped)


def clamp_pcm16(value: int) -> int:
    if value < -32768:
        return -32768
    if value > 32767:
        return 32767
    return int(value)
