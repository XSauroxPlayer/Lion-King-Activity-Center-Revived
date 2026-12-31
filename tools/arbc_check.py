"""Compares our ARBC decoder with ffmpeg's: python tools/arbc_check.py <film.avi>...   (needs ffmpeg, numpy, arbc_test.exe)"""
import re
import subprocess
import sys
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
tmp = ROOT / "scratch" / "arbc"
tmp.mkdir(parents=True, exist_ok=True)
bad = 0
for film in sys.argv[1:]:
    ours = tmp / (Path(film).stem + ".rgb")
    r = subprocess.run([ROOT / "wrapper/build/Release/arbc_test.exe", film, ours], capture_output=True, text=True)
    m = re.match(r"(\d+) frames (\d+)x(\d+)", r.stdout)
    if not m:
        print(film, r.stderr)
        bad += 1
        continue
    n, w, h = map(int, m.groups())
    ff = subprocess.Popen(["ffmpeg", "-v", "error", "-threads", "2", "-i", film, "-fps_mode", "passthrough", "-f", "rawvideo",
                           "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE)
    worst = frames = 0
    with open(ours, "rb") as f:
        while len(b := ff.stdout.read(w * h * 3)) == w * h * 3:
            a = f.read(w * h * 3)
            if len(a) < len(b):
                break
            frames += 1
            worst = max(worst, int(np.abs(np.frombuffer(a, np.uint8).astype(int) - np.frombuffer(b, np.uint8)).max()))
    ff.wait()
    ours.unlink()
    print(f"{Path(film).name}: {n} frames {w}x{h}, {frames} compared, largest difference {worst}")
    bad += worst > 0 or frames == 0
sys.exit(bad != 0)
