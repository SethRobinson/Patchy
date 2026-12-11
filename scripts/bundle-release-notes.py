"""Build the offline update_info.json from the release entries present at packaging time."""

import datetime
import json
import re
import sys
from pathlib import Path


def releases(path):
    lines = path.read_text(encoding="utf-8").splitlines()
    for index, line in enumerate(lines):
        heading = re.fullmatch(r"#{2,3} (\d+(?:\.\d+)*) - (.+)", line)
        if not heading:
            continue
        version, date = heading.groups()
        body = []
        for following in lines[index + 1:]:
            if re.match(r"^#{1,3} |^\[Older releases\]", following):
                break
            body.append(following)
        markdown = "\n".join(body).strip()
        if not markdown:
            raise ValueError(f"{path}: empty notes for {version}")
        yield {"version": version, "date": datetime.datetime.strptime(date, "%B %d, %Y").date().isoformat(),
               "notes": {"en": markdown}}


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    running, output = sys.argv[1:]
    entries = [entry for name in ("README.md", "RELEASE-HISTORY.md") for entry in releases(root / name)]
    versions = [entry["version"] for entry in entries]
    if running not in versions or len(set(versions)) != len(versions):
        raise ValueError(f"Release history must include {running} and have one entry per version")
    data = json.dumps({"format": 1, "releases": entries}, ensure_ascii=False).encode("utf-8")
    target = Path(output)
    if not target.exists() or target.read_bytes() != data:
        target.write_bytes(data)
