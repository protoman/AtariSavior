#!/usr/bin/env python3
"""Reads the hand-edited manual PDF (exported from savior_manual.odg) and lists/extracts every image placement:
page, bbox in points (origin bottom-left), pixel size. With --write it saves each image (with its alpha) as
docs/manual/art/overlay/pNN_K.png and docs/manual/overlays.json, which build_manual.py draws on the same pages.

Run:  python3 docs/manual/extract_overlays.py [--write] [pdf]
"""
import json
import sys
from pathlib import Path

import pikepdf
from pikepdf import Name, PdfImage
from PIL import Image

HERE = Path(__file__).resolve().parent
SKIP = {(300, 71)}                      # the footer logo build_manual.py draws itself on every inside page


def placements(pdf):
    out = []
    for pno, page in enumerate(pdf.pages, start=1):
        xobjs = page.Resources.get("/XObject", {})
        ctm_stack, ctm = [], (1, 0, 0, 1, 0, 0)

        def mul(m, n):
            return (m[0] * n[0] + m[1] * n[2], m[0] * n[1] + m[1] * n[3],
                    m[2] * n[0] + m[3] * n[2], m[2] * n[1] + m[3] * n[3],
                    m[4] * n[0] + m[5] * n[2] + n[4], m[4] * n[1] + m[5] * n[3] + n[5])
        for operands, op in pikepdf.parse_content_stream(page):
            o = str(op)
            if o == "q":
                ctm_stack.append(ctm)
            elif o == "Q":
                ctm = ctm_stack.pop() if ctm_stack else (1, 0, 0, 1, 0, 0)
            elif o == "cm":
                ctm = mul(tuple(float(x) for x in operands), ctm)
            elif o == "Do":
                name = str(operands[0])
                xo = xobjs.get(name)
                if xo is None or xo.get("/Subtype") != Name.Image:
                    continue
                x0, y0 = ctm[4], ctm[5]
                w, h = ctm[0], ctm[3]
                out.append((pno, name, xo, (x0, y0, w, h)))
    return out


def to_rgba(xo):
    im = PdfImage(xo).as_pil_image().convert("RGB")
    sm = xo.get("/SMask")
    if sm is not None:
        a = PdfImage(sm).as_pil_image().convert("L")
        dec = sm.get("/Decode")
        if dec is not None and [float(x) for x in dec] == [1.0, 0.0]:
            a = a.point(lambda v: 255 - v)          # LibreOffice writes its alpha masks inverted
        if a.size != im.size:
            a = a.resize(im.size)
        im.putalpha(a)
    return im


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    pdf = pikepdf.open(args[0] if args else HERE / "savior_manual.pdf")
    write = "--write" in sys.argv
    items, seen = [], {}
    outdir = HERE / "art" / "overlay"
    if write:
        outdir.mkdir(parents=True, exist_ok=True)
    for pno, name, xo, (x, y, w, h) in placements(pdf):
        size = (int(xo.Width), int(xo.Height))
        if size in SKIP:
            continue
        k = seen.get(pno, 0)
        seen[pno] = k + 1
        fname = f"p{pno:02d}_{k}.png"
        items.append({"page": pno, "file": f"art/overlay/{fname}", "x": round(x, 2), "y": round(y, 2),
                      "w": round(w, 2), "h": round(h, 2), "px": list(size)})
        print(f"page {pno:2d}  {fname}  {size[0]}x{size[1]}  at ({x:.1f},{y:.1f}) size {w:.1f}x{h:.1f} pt")
        if write:
            to_rgba(xo).save(outdir / fname, optimize=True)
    if write:
        (HERE / "overlays.json").write_text(json.dumps(items, indent=1))
        print("wrote", len(items), "overlays")


if __name__ == "__main__":
    main()
