#!/usr/bin/env python3
"""Writes src/ui/unicode/characters.txt, the character names and blocks of the Glyphs panel
(docs/glyphs-panel.md), from three files of the Unicode Character Database.

    python scripts/dev/generate-unicode-characters.py <folder with UnicodeData.txt, Blocks.txt, NameAliases.txt>

Get them from https://www.unicode.org/Public/UCD/latest/ucd/. They are under the Unicode License V3
(docs/legal-licensing.md, "Unicode character names"); keep src/ui/unicode/LICENSE-unicode.txt beside the output.
"""
import pathlib
import re
import sys

RANGE_NAMES = {
    "CJK Ideograph": "CJK UNIFIED IDEOGRAPH-",
    "Tangut Ideograph": "TANGUT IDEOGRAPH-",
    "Hangul Syllable": "HANGUL SYLLABLE ",
}


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    source = pathlib.Path(sys.argv[1])
    blocks_text = (source / "Blocks.txt").read_text(encoding="utf-8")
    version = re.search(r"Blocks-([0-9.]+)\.txt", blocks_text).group(1)
    lines = [
        f"# Character names and blocks of the Unicode Character Database {version}, unchanged in content.",
        "# Copyright 1991-2027 Unicode, Inc. Unicode License V3: LICENSE-unicode.txt.",
        "# Made by scripts/dev/generate-unicode-characters.py. Never edit by hand.",
        "# B first last name: a block. R first last name: a range named by rule.",
        "# A code short: a short name. Every other line: code name.",
    ]
    for match in re.finditer(r"^([0-9A-F]+)\.\.([0-9A-F]+); (.+)$", blocks_text, re.M):
        lines.append("B %s %s %s" % match.groups())
    for line in (source / "NameAliases.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split(";")
        if len(fields) == 3 and fields[2] == "abbreviation" and int(fields[0], 16) >= 0x20:
            lines.append(f"A {fields[0]} {fields[1]}")
    names = []
    first = None
    for line in (source / "UnicodeData.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split(";")
        code, name = fields[0], fields[1]
        if name.endswith(", First>"):
            first = code
        elif name.endswith(", Last>"):
            kind = name[1:-len(", Last>")]
            for start, prefix in RANGE_NAMES.items():
                if kind.startswith(start):
                    lines.append(f"R {first} {code} {prefix.rstrip()}")
        elif not name.startswith("<"):
            names.append(f"{code} {name}")
    target = pathlib.Path(__file__).resolve().parents[2] / "src" / "ui" / "unicode" / "characters.txt"
    target.parent.mkdir(exist_ok=True)
    target.write_bytes(("\n".join(lines + names) + "\n").encode("ascii"))
    print(f"{target}: {len(names)} names, Unicode {version}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
