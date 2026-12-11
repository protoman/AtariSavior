#!/usr/bin/env python3
"""Gameplay video of the real ROM: the playbot flies levels, tools/tia_render.py draws
every frame, ffmpeg encodes an H.264 mp4 (sound: tools/tia_audio.py synthesises the TIA channels).

  make_video.py [LEVEL ...] [--out FILE] [--fps 60] [--rom-dir DIR]     (default levels 2 6 12 18)
  make_video.py 3 12 24 --plain          gameplay and game sound only: no cards, no text
  make_video.py --pal --rom-dir DIR ...  draw with PAL colours; DIR is the build folder that
                                         `KEEP=1 tools/build_variant.sh pal` (or pal60) prints

The output is releases/<VERSION>/savior-<VERSION>-gameplay.mp4 unless --out says otherwise.
Colours are what Stella shows (tools/ntsc_palette.py, tools/pal_palette.py).

The video is 720p, converted and tagged as BT.709 so players show the TIA colours
unchanged.

Each level gets a 3 s title card, then plays at 60 frames a second until the rescue
tally has counted. Lives are shown as 3 (the bot's cheat top-up is 8; deaths are real
but free).
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
VERSION = (ROOT / "VERSION").read_text().strip()
sys.path.insert(0, str(ROOT / "tools"))
import playbot as P  # noqa: E402
import tia_audio  # noqa: E402
import tia_render as T  # noqa: E402

W, H = 1280, 720
SCALE = (6, 3)
FRAME_LIMIT = 16000                           # the playbot's own default: long levels need it
FONTS = ["/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
         "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"]
BLURB = {2: "Reach the miner", 6: "Bats, hot rock and phase walls",
         12: "A flooded room: ride the raft", 18: "Crushers, rafts and three miners"}


def font(size):
    for f in FONTS:
        if Path(f).exists():
            return ImageFont.truetype(f, size)
    return ImageFont.load_default()


class Sink:
    """Pipes RGB frames to ffmpeg."""

    def __init__(self, out, fps):
        self.p = subprocess.Popen(
            ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
             "-s", f"{W}x{H}", "-r", str(fps), "-i", "-", "-c:v", "libx264",
             # HD players assume BT.709: convert with that matrix and say so, or colours shift
             "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p",
             "-preset", "medium", "-crf", "16", "-colorspace", "bt709",
             "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv",
             "-movflags", "+faststart", str(out)], stdin=subprocess.PIPE)
        self.n = 0
        self.out = Path(out)
        self.synth = tia_audio.Synth(fps)
        self.regs = None                      # AUDC0/F0/V0/C1/F1/V1 for the next frames

    def image(self, img, repeat=1):
        canvas = Image.new("RGB", (W, H), (0, 0, 0))
        canvas.paste(img, ((W - img.width) // 2, (H - img.height) // 2))
        data = canvas.tobytes()
        for _ in range(repeat):
            self.p.stdin.write(data)
            self.synth.frame(self.regs)
        self.n += repeat

    def close(self):
        self.p.stdin.close()
        self.p.wait()
        wav = self.out.with_suffix(".wav")
        self.synth.write(wav)
        silent = self.out.with_suffix(".silent.mp4")
        self.out.rename(silent)
        subprocess.check_call(["ffmpeg", "-y", "-loglevel", "error", "-i", str(silent), "-i",
                               str(wav), "-c:v", "copy", "-c:a", "aac", "-b:a", "128k",
                               "-shortest", "-movflags", "+faststart", str(self.out)])
        silent.unlink()
        wav.unlink()


def card(lines, sizes):
    img = Image.new("RGB", (W, H), (8, 8, 16))
    d = ImageDraw.Draw(img)
    total = sum(sizes) + 14 * (len(lines) - 1)
    y = (H - total) // 2
    for text, size, col in lines:
        f = font(size)
        w = d.textlength(text, font=f)
        d.text(((W - w) / 2, y), text, font=f, fill=col)
        y += size + 14
    return img


def fit(img):
    """Scale a game picture to the video's height: whole-pixel doubling first, so the
    final reduction keeps the pixel edges even."""
    big = img.resize((img.width * 2, img.height * 2), Image.NEAREST)
    return big.resize((round(img.width * H / img.height), H), Image.BOX)


class VideoMixin:
    """Every ROM frame the pilot asks for is rendered and written."""
    sink = None

    def frame(self, swcha=P.NONE, fire=False):
        log = self.tia_frame(swcha, fire)
        aud = self.__dict__.setdefault("aud", {r: 0 for r in (0x15, 0x16, 0x17, 0x18, 0x19, 0x1A)})
        for _, reg, v in log:                 # TiaConsole logs TIA writes, it does not store them
            if reg in aud:
                aud[reg] = v
        rows = self.render(log)
        if self.sink is not None and rows:
            self.sink.regs = (aud[0x15], aud[0x17], aud[0x19], aud[0x16], aud[0x18], aud[0x1A])
            self.sink.image(fit(T.rows_to_image(rows, SCALE)))


def play_level(n, stage, sink, rom_dir):
    con = P.Console(rom_dir)
    con.boot(n)
    cls = type("VideoConsole", (VideoMixin, T.TiaConsole, type(con)), {})
    con.__class__ = cls
    con.tia_init()
    for _ in range(3):                       # warm the beam state up (not recorded)
        con.tia_frame()
    con.sink = sink
    lv = P.Level(stage, n)

    class Pilot(P.Pilot):
        def step(self, sw=P.NONE):
            super().step(sw)
            self.c.w("PlayerLives", 3)

    pilot = Pilot(con, lv, False, False)
    pilot.start_frames = con.frames
    pilot.budget = FRAME_LIMIT
    pilot.hover = False
    try:
        pilot.play(FRAME_LIMIT)
    except P.Done:
        pass
    for _ in range(330):                     # the rescue bonus counts up
        con.frame(P.NONE, False)
    return con.frames


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("levels", nargs="*", type=int, default=[2, 6, 12, 18])
    ap.add_argument("--out", default=str(ROOT / "releases" / VERSION /
                                         f"savior-{VERSION}-gameplay.mp4"))
    ap.add_argument("--plain", action="store_true", help="gameplay only: no cards, no text")
    ap.add_argument("--pal", action="store_true", help="draw with the PAL palette")
    ap.add_argument("--fps", type=int, default=60)
    ap.add_argument("--rom-dir")
    ap.add_argument("--poster", help="plain mode: this image as a short intro, then gameplay "
                    "only (no cards, no text)")
    ap.add_argument("--random", type=int, help="pick this many random levels")
    ap.add_argument("--seed", type=int)
    a = ap.parse_args()
    stage = json.loads((ROOT / "rooms" / "stage.json").read_text())["stage"]
    if a.random:
        import random
        a.levels = sorted(random.Random(a.seed).sample(range(1, 21), a.random))
        print("levels:", a.levels, flush=True)
    if a.pal:
        T.use_pal()
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    sink = Sink(a.out, a.fps)
    if a.poster:
        poster = Image.open(a.poster).convert("RGB")
        k = min(W / poster.width, H / poster.height)
        poster = poster.resize((round(poster.width * k), round(poster.height * k)),
                               Image.LANCZOS)
        black = Image.new("RGB", poster.size)
        fade = a.fps // 2
        for i in range(fade):                              # fade in
            sink.image(Image.blend(black, poster, (i + 1) / fade))
        sink.image(poster, a.fps * 4)
        for i in range(fade):                              # fade out
            sink.image(Image.blend(poster, black, (i + 1) / fade))
        for n in a.levels:
            print(f"level {n}: {play_level(n, stage, sink, a.rom_dir)} frames", flush=True)
        sink.close()
        print(f"-> {a.out}  ({sink.n} frames, {sink.n / a.fps:.0f} s)")
        return 0
    if a.plain:
        for n in a.levels:
            print(f"level {n}: {play_level(n, stage, sink, a.rom_dir)} frames", flush=True)
        sink.close()
        print(f"-> {a.out}  ({sink.n} frames, {sink.n / a.fps:.0f} s)")
        return 0
    gold, cream = (220, 180, 60), (235, 235, 235)
    sink.image(card([("S.A.V.I.O.R.", 96, (180, 140, 240)),
                     (f"Atari 2600  -  version {VERSION}", 36, cream),
                     ("Gameplay: the joystick-only test bot flying the real ROM", 24, gold)],
                    [96, 36, 24]), a.fps * 4)
    for n in a.levels:
        sink.image(card([(f"LEVEL {n}", 84, gold), (BLURB.get(n, ""), 34, cream)], [84, 34]),
                   a.fps * 3)
        frames = play_level(n, stage, sink, a.rom_dir)
        print(f"level {n}: {frames} frames", flush=True)
    sink.image(card([(f"S.A.V.I.O.R. {VERSION}", 72, (180, 140, 240)),
                     ("NTSC  -  PAL60  -  PAL", 36, cream),
                     ("by Iuri Fiedoruk", 30, gold)], [72, 36, 30]), a.fps * 4)
    sink.close()
    print(f"-> {a.out}  ({sink.n} frames, {sink.n / a.fps:.0f} s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
