#!/usr/bin/env python3
"""Append the attract-mode demo room (demo/demo_level.json) to a stage file.

  with_demo.py STAGE.json OUT.json

The demo is level LEVEL_COUNT+1 of the ROM (convert_level.py emits LEVEL_COUNT without it and DEMO_LEVEL
= LEVEL_COUNT): the title's demo plays there whatever stage is selected (2026-12). The stage file is never
changed: build.sh builds from the merged copy. The demo model gets the next free model id.
"""
import json
import sys
from pathlib import Path

DEMO = Path(__file__).resolve().parents[1] / "demo" / "demo_level.json"


def merge(stage_text: str) -> str:
    data = json.loads(stage_text)
    stage = data.get("stage", data)
    demo = json.loads(DEMO.read_text())
    model = dict(demo["model"])
    model["id"] = max((m["id"] for m in stage["models"]), default=-1) + 1
    level = json.loads(json.dumps(demo["level"]))
    for room in level["rooms"]:
        room["model_id"] = model["id"]
    stage["models"] = list(stage["models"]) + [model]
    stage["levels"] = [lv for lv in stage["levels"] if not lv.get("demo")] + [level]
    return json.dumps(data, indent=1)


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    Path(argv[1]).write_text(merge(Path(argv[0]).read_text()))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
