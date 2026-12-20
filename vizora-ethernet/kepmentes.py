"""Save one frame from a wired network camera."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.parse import urlsplit


def capture(url: str, output: Path, timeout: int) -> None:
    try:
        source = urlsplit(url)
        valid_source = source.scheme in {"rtsp", "http", "https"} and source.hostname
    except ValueError:
        valid_source = False
    if not valid_source:
        raise ValueError("Érvényes RTSP- vagy HTTP(S)-címet adj meg.")

    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg is None:
        raise RuntimeError("Az FFmpeg nincs a PATH-ban.")

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".kepmentes-", dir=output.parent) as temp:
        frame = Path(temp) / "frame.jpg"
        command = [ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error"]
        if source.scheme == "rtsp":
            command += ["-rtsp_transport", "tcp"]
        command += [
            "-i", url, "-map", "0:v:0", "-frames:v", "1",
            "-c:v", "mjpeg", "-q:v", "2", "-f", "image2", "-update", "1", str(frame),
        ]
        try:
            result = subprocess.run(
                command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                timeout=timeout, check=False,
            )
        except subprocess.TimeoutExpired as error:
            raise RuntimeError(f"A kamera {timeout} másodpercen belül nem adott képet.") from error
        if result.returncode or not frame.is_file() or frame.stat().st_size == 0:
            raise RuntimeError("Nem sikerült képet menteni. Ellenőrizd a címet és a kamerafiókot.")
        frame.replace(output)


def main() -> None:
    parser = argparse.ArgumentParser(description="Egy JPEG-kép mentése hálózati kameráról.")
    parser.add_argument("--url", default=os.environ.get("CAMERA_URL"), help="RTSP- vagy HTTP(S)-cím")
    parser.add_argument("--output", type=Path, default=Path("vizora.jpg"))
    parser.add_argument("--timeout", type=int, default=15, help="Időkorlát másodpercben")
    args = parser.parse_args()
    if not args.url or args.timeout < 1:
        parser.error("Adj meg kameracímet és pozitív időkorlátot.")
    try:
        capture(args.url, args.output, args.timeout)
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"Hiba: {error}\n")
    print(f"Kép mentve: {args.output}")


if __name__ == "__main__":
    main()
