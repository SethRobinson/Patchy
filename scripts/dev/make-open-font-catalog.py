"""Writes src/ui/open-fonts/catalog.tsv, the list of open fonts Patchy can download (docs/open-fonts.md).

    git clone --depth 1 https://github.com/google/fonts.git <checkout>
    python scripts/dev/make-open-font-catalog.py <checkout> [--tree <git ls-tree -r output>] [--commit <sha>]

Needs fontTools. Names, addresses, sizes and checksums only: no font data goes into the repository. Every file is
checked against git's own blob id, because a Windows checkout may hold the license texts with CRLF line ends while
the download serves them as committed.

Lines (tab separated):
    commit   <sha>
    F  <family>  <ofl|apache|ufl>  <folder>  <license file>  <size>  <sha256>  <license address>  <other names>
    f  <font file>  <size>  <sha256>                          (the files of the family above)
The license address is empty when the license file is in the family's own folder; other names are comma separated.
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys
import urllib.request

from fontTools.ttLib import TTFont

LICENSE_FILES = {"ofl": ("OFL.txt",), "apache": ("LICENSE.txt",), "ufl": ("UFL.txt", "LICENCE.txt", "LICENSE.txt")}

# Families whose folder holds no license file although METADATA.pb and the fonts themselves state the OFL: the same
# project's own copy, with its copyright line, at a fixed commit.
LICENSE_ELSEWHERE = {
    "Tinos": "https://raw.githubusercontent.com/googlefonts/tinos/4106aab86ddefe26d58a69745e04ae9479d22993/OFL.txt",
    "M PLUS Rounded 1c": "https://raw.githubusercontent.com/google/fonts/"
                         "214da10a99e5a6d390cb7465c4bd217f4d3f41ce/ofl/roundedmplus1c/OFL.txt",
}


def key(name):
    """font_substitute_key (src/core/font_substitutes.cpp)."""
    return "".join(c.lower() if c.isascii() else c for c in name if not c.isascii() or c.isalnum())


def blob_id(data):
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def committed_bytes(root, path, blobs):
    data = open(os.path.join(root, path), "rb").read()
    for candidate in (data, data.replace(b"\r\n", b"\n")):
        if blobs.get(path) == blob_id(candidate):
            return candidate
    raise SystemExit(f"{path} does not match the commit")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("checkout")
    parser.add_argument("--tree")
    parser.add_argument("--commit")
    args = parser.parse_args()
    git = lambda *a: subprocess.run(["git", "-C", args.checkout, *a], check=True, capture_output=True).stdout.decode("utf-8")
    commit = args.commit or git("rev-parse", "HEAD").strip()
    tree = open(args.tree, encoding="utf-8").read() if args.tree else git("ls-tree", "-r", "HEAD", "ofl", "apache", "ufl")
    blobs = {}
    for line in tree.splitlines():
        meta, path = line.split("\t", 1)
        blobs[path] = meta.split()[2]
    families = []
    skipped = []
    for license_id, names in LICENSE_FILES.items():
        for folder in sorted(os.listdir(os.path.join(args.checkout, license_id))):
            base = f"{license_id}/{folder}"
            metadata = os.path.join(args.checkout, base, "METADATA.pb")
            if not os.path.isfile(metadata) or folder.endswith("_todelist"):
                continue
            text = open(metadata, encoding="utf-8").read()
            family = re.search(r'^name:\s*"([^"]+)"', text, re.M).group(1)
            license_file = next((n for n in names if f"{base}/{n}" in blobs), None)
            files = [f for f in dict.fromkeys(re.findall(r'filename:\s*"([^"]+)"', text)) if f"{base}/{f}" in blobs]
            license_url = LICENSE_ELSEWHERE.get(family, "") if license_file is None else ""
            if (license_file is None and not license_url) or not files or any(c in family + "".join(files) for c in "\t\n/\\"):
                skipped.append(family)
                continue
            fonts = []
            stems = set()
            for name in files:
                data = committed_bytes(args.checkout, f"{base}/{name}", blobs)
                fonts.append((name, len(data), hashlib.sha256(data).hexdigest()))
                table = TTFont(os.path.join(args.checkout, base, name), lazy=True)["name"]
                for name_id in (1, 16, 6):
                    value = (table.getDebugName(name_id) or "").strip()
                    stems.add(value.split("-")[0] if name_id == 6 else value)
            if license_url:
                license_file = license_url.rsplit("/", 1)[1]
                license_bytes = urllib.request.urlopen(license_url, timeout=60).read()
                assert b"SIL OPEN FONT LICENSE" in license_bytes
            else:
                license_bytes = committed_bytes(args.checkout, f"{base}/{license_file}", blobs)
            families.append([family, license_id, base, license_file, license_bytes, stems, fonts, license_url])
    families.sort(key=lambda f: (f[0].lower(), f[2]))
    taken = {}
    for entry in families:
        if key(entry[0]) in taken:
            raise SystemExit(f"two families named {entry[0]}")
        taken[key(entry[0])] = entry[0]
    # Names the font files give themselves that differ from the family's ("SourceSans3" does not, by key). A name that
    # carries a weight ("Poppins SemiBold") is left to the reader, which splits the face words off.
    lines = ["# Open fonts Patchy can download. Written by scripts/dev/make-open-font-catalog.py.", f"commit\t{commit}"]
    aliases = {}
    for entry in families:
        for stem in entry[5]:
            k = key(stem)
            if k and k not in taken and not k.startswith(key(entry[0])):
                aliases.setdefault(k, {})[entry[0]] = stem
    for family, license_id, base, license_file, license_bytes, _, fonts, license_url in families:
        own = sorted(v[family] for v in aliases.values() if list(v) == [family] and "," not in v[family] and "\t" not in v[family])
        lines.append("\t".join(["F", family, license_id, base, license_file, str(len(license_bytes)),
                                 hashlib.sha256(license_bytes).hexdigest(), license_url, ",".join(own)]))
        lines += ["\t".join(["f", n, str(s), h]) for n, s, h in fonts]
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "ui", "open-fonts", "catalog.tsv")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    total = sum(s for f in families for _, s, _ in f[6])
    print(f"{len(families)} families, {sum(len(f[6]) for f in families)} files, {total / 1e6:.0f} MB; "
          f"{sum(bool(l.split(chr(9))[-1]) for l in lines if l.startswith('F'))} with other names; left out: {skipped}")


if __name__ == "__main__":
    sys.exit(main())
