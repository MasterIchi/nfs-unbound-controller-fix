"""Records the voice clips that are compiled into the app (src/sounds/*.wav).

Needs: pip install edge-tts miniaudio   (uses Microsoft's online neural voices)
Run:   python tools/make_voice.py [--voice en-US-AriaNeural]
"""
import argparse
import asyncio
import pathlib
import wave

import edge_tts
import miniaudio

CLIPS = {
    "detected": "Need for Speed detected. Fixing your controller shortly.",
    "fixed": "Controller fixed successfully.",
    "failed": "Controller fix failed. Please check the app.",
}
RATE = 22050  # mono 16-bit keeps the exe small


async def record(text: str, voice: str) -> bytes:
    mp3 = bytearray()
    async for chunk in edge_tts.Communicate(text, voice, rate="+5%").stream():
        if chunk["type"] == "audio":
            mp3 += chunk["data"]
    return bytes(mp3)


def to_wav(mp3: bytes, path: pathlib.Path) -> None:
    pcm = miniaudio.decode(mp3, output_format=miniaudio.SampleFormat.SIGNED16, nchannels=1, sample_rate=RATE)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.samples.tobytes())


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--voice", default="en-US-AriaNeural")
    args = ap.parse_args()
    out = pathlib.Path(__file__).resolve().parent.parent / "src" / "sounds"
    out.mkdir(parents=True, exist_ok=True)
    for name, text in CLIPS.items():
        path = out / f"{name}.wav"
        to_wav(await record(text, args.voice), path)
        print(f"{path.name}: {path.stat().st_size // 1024} KB  \"{text}\"")


asyncio.run(main())
