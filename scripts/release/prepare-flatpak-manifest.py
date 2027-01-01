"""Make a local packaging manifest whose stamp token invalidates the app cache."""

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path


def prepare(root: Path, output: Path, token: str):
    root = root.resolve()
    if not (root / "CMakeLists.txt").is_file():
        raise ValueError("The source root must contain CMakeLists.txt")
    text = (root / "packaging/linux/flatpak/com.rtsoft.patchy.yml").read_text(encoding="utf-8")
    path_line = "        path: ../../.."
    module_line = "\n  - name: patchy\n"
    config_line = "      - -DCMAKE_BUILD_TYPE=Release\n"
    # The token goes into the patchy module alone: in another one it would rebuild that
    # library (ONNX Runtime takes half an hour) for every package.
    dependencies, found, app = text.partition(module_line)
    if not found or module_line in app or app.count(config_line) != 1 or text.split("\n").count(path_line) != 1:
        raise ValueError("The Flatpak source path or release configuration is ambiguous")
    app = app.replace(config_line, config_line + "      - " + json.dumps(
        "-DPATCHY_BUILD_STAMP_REFRESH_TOKEN=" + token) + "\n")
    lines = (dependencies + module_line + app).split("\n")
    # The source tree, and any file beneath it (the GEGL module's common.sh), relative to
    # the manifest's folder: rewritten against the root, since the output lives elsewhere.
    for index, line in enumerate(lines):
        if line == path_line or line.startswith(path_line + "/"):
            lines[index] = "        path: " + json.dumps(root.as_posix() + line[len(path_line):])
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    prepare(args.root, args.output, datetime.now(timezone.utc).isoformat(timespec="microseconds"))
