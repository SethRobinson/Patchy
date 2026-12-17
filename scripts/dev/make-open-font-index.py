"""Writes the Google Fonts letter index Find Matching Font can search (docs/open-fonts.md, "The index").

    python scripts/dev/make-open-font-index.py <checkout of github.com/google/fonts> <output folder>

Needs Pillow, fontTools, uharfbuzz and zstandard. The checkout must be at the commit of src/ui/open-fonts/catalog.tsv.
Writes patchy-font-index-<version>.bin and patchy-font-index-<version>-licenses.txt: a separate download, under the fonts'
own licenses, never part of Patchy's MIT code (docs/legal-licensing.md, "Google Fonts catalog").

The index holds, for every style of every family: small grayscale pictures of the printable ASCII characters, the
characters' advances and ink boxes, and kerning pairs. Pictures only, never outlines. Made from font files alone.

Layout, all integers little-endian:
    "PFIX", u16 version, u16 pixels per em, u32 families, u32 styles, 40 bytes commit, u32 blocks,
    then u32 packed size and u32 raw size per block, then the blocks (zstd frames).
    Raw block: u16 families; each: u8 length + UTF-8 name, u16 styles; each style:
        u8 length + UTF-8 name, u16 weight, u8 italic,
        95 x i16 advance in 1/1000 em (-32768: the character is missing),
        ink boxes: 95 x i16 left, then 95 top, 95 right, 95 bottom, in 1/96 em, y down from the baseline; all 0 without ink,
        the same for the pictures: 95 x i8 left, 95 x i8 top, 95 x u8 width, 95 x u8 height, in index pixels from the pen,
        u16 kerning pairs, then every first character (u8, character - 32), every second one, every value (i16, 1/1000 em),
        u32 length + the pictures, row by row, two 4-bit pixels a byte (high first), each row padded to a byte.
"""
import os
import re
import struct
import sys
from multiprocessing import Pool

VERSION = 1
EM = 24
SCALE = 4  # drawn this many times larger, then averaged down
CHARS = [chr(c) for c in range(32, 127)]
BLOCK_BYTES = 6_000_000

# The same Latin letters again under another script's name, and families drawn for signs: they would only crowd the
# list with copies.
COPIES = re.compile(r" (Arabic|Hebrew|Deva|Devanagari|Thai|Thai Looped|Khmer|Lao|Tamil|Telugu|Kannada|Bengali|Bangla|Gujarati|"
                    r"Gurmukhi|Malayalam|Oriya|Sinhala|Ethiopic|Georgian|Armenian)$|"
                    r"^Noto (Sans|Serif) (?!Display$|Mono$)|^Noto (Naskh|Nastaliq|Kufi|Rashi|Traditional|Music|Emoji|Color)|"
                    r"^jsMath|\b(Barcode|Symbols|Icons|Emoji|Guides)\b")
# The same for Japanese, Korean and Chinese editions of a family that is listed without the suffix. " SC" alone usually
# means small capitals, which are letters of their own.
EDITION = re.compile(r" (JP|KR|TC|HK|TW)$")


def catalog(path):
    commit, families = None, []
    for line in open(path, encoding="utf-8"):
        f = line.rstrip("\n").split("\t")
        if f[0] == "commit":
            commit = f[1]
        elif f[0] == "F":
            families.append({"name": f[1], "license": f[2], "folder": f[3], "license_file": f[4], "license_url": f[7], "files": []})
        elif f[0] == "f":
            families[-1]["files"].append(f[1])
    return commit, families


def text(value):
    data = value.encode("utf-8")[:255]
    return struct.pack("<B", len(data)) + data


def clamp(value, low, high):
    return max(low, min(high, value))


def style_bytes(path, coordinates, name, weight, italic):
    from PIL import Image, ImageDraw, ImageFont
    import uharfbuzz as hb

    size = EM * SCALE
    font = ImageFont.truetype(path, size, layout_engine=ImageFont.Layout.BASIC)
    face = hb.Face(hb.Blob.from_file_path(path))
    shaper = hb.Font(face)
    if coordinates:
        font.set_variation_by_axes(list(coordinates.values()))
        shaper.set_variations(coordinates)
    upem = face.upem
    features = {"liga": False, "clig": False, "calt": False, "dlig": False}

    def advance(value):
        buffer = hb.Buffer()
        buffer.add_str(value)
        buffer.guess_segment_properties()
        hb.shape(shaper, buffer, features)
        return sum(p.x_advance for p in buffer.glyph_positions) * 1000 / upem

    advances, boxes, places, pixels = [], [], [], bytearray()
    own = {}
    for c in CHARS:
        if shaper.get_nominal_glyph(ord(c)) is None:
            advances.append(-32768)
            boxes.append((0, 0, 0, 0))
            places.append((0, 0, 0, 0))
            continue
        own[c] = advance(c)
        advances.append(clamp(round(own[c]), -32767, 32767))
        # The pen at (2 em, 3 em) of a canvas whose sides are whole index pixels.
        canvas = Image.new("L", (size * 6, size * 5), 0)
        ImageDraw.Draw(canvas).text((size * 2, size * 3), c, font=font, fill=255, anchor="ls")
        ink = canvas.point(lambda v: 255 if v >= 128 else 0).getbbox()
        small = canvas.reduce(SCALE)
        small = small.point([round(v / 17) * 17 for v in range(256)])
        box = small.getbbox()
        if ink is None or box is None:
            boxes.append((0, 0, 0, 0))
            places.append((0, 0, 0, 0))
            continue
        boxes.append((ink[0] - size * 2, ink[1] - size * 3, ink[2] - size * 2, ink[3] - size * 3))
        left, top = box[0] - EM * 2, box[1] - EM * 3
        places.append((clamp(left, -128, 127), clamp(top, -128, 127), box[2] - box[0], box[3] - box[1]))
        glyph = small.crop(box)
        width, data = glyph.width, glyph.tobytes()
        for y in range(glyph.height):
            row = data[y * width:(y + 1) * width] + b"\0"
            pixels += bytes((row[x] >> 4) << 4 | row[x + 1] >> 4 for x in range(0, width, 2))
    letters = [c for c in CHARS if c in own and c != " "]
    if sum(c.isalnum() for c in letters) < 62:
        return None  # a face without the basic letters and digits cannot be matched with Latin text
    pairs = []
    for a in letters:
        for b in letters:
            if a.isalpha() or b.isalpha():
                kern = round(advance(a + b) - own[a] - own[b])
                kern = round(kern / 5) * 5
                if abs(kern) >= 5:
                    pairs.append((ord(a) - 32, ord(b) - 32, clamp(kern, -32767, 32767)))
    pairs = pairs[:65535]
    return b"".join([text(name), struct.pack("<HB", clamp(round(weight), 1, 1000), int(italic)), struct.pack("<95h", *advances),
                     # One kind of number after another packs much smaller than one character after another.
                     b"".join(struct.pack("<95h", *(b[i] for b in boxes)) for i in range(4)),
                     b"".join(struct.pack("<95b" if i < 2 else "<95B", *(p[i] for p in places)) for i in range(4)), struct.pack("<H", len(pairs)), bytes(p[0] for p in pairs), bytes(p[1] for p in pairs), struct.pack(f"<{len(pairs)}h", *(p[2] for p in pairs)),
                     struct.pack("<I", len(pixels)), bytes(pixels)])


def family_styles(job):
    root, family = job
    from fontTools.ttLib import TTFont

    styles, seen, errors = [], set(), []
    for name in family["files"]:
        path = os.path.join(root, family["folder"], name)
        try:
            font = TTFont(path, lazy=True)
            names, os2 = font["name"], font["OS/2"]
            faces = []
            if "fvar" in font:
                for instance in font["fvar"].instances:
                    at = {a.axisTag: instance.coordinates[a.axisTag] for a in font["fvar"].axes}
                    label = names.getDebugName(instance.subfamilyNameID) or "Regular"
                    faces.append((label, at, at.get("wght", os2.usWeightClass), "Italic" in label or at.get("ital", 0) == 1 or at.get("slnt", 0) < -4))
            if not faces:
                label = names.getDebugName(17) or names.getDebugName(2) or "Regular"
                faces.append((label, None, os2.usWeightClass, bool(os2.fsSelection & 1) or "Italic" in label))
            for label, at, weight, italic in faces:
                if not label.isascii() or family["name"].endswith(label):
                    label = "Regular"  # "Fjord One One", or the word in another language
                if label in seen:
                    continue
                data = style_bytes(path, at, label, weight, italic)
                if data is not None:
                    seen.add(label)
                    styles.append(data)
        except Exception as error:  # a file Pillow or HarfBuzz refuses is left out, and said so
            errors.append(f"{family['name']} / {name}: {str(error)[:90]}")
    return family["name"], styles, errors


def licenses(root, families, commit):
    """Every family's own copyright notice, then each license text once."""
    import urllib.request

    texts, notices = {}, []
    for family in families:
        path = os.path.join(root, family["folder"], family["license_file"])
        data = open(path, "rb").read() if os.path.isfile(path) else urllib.request.urlopen(family["license_url"], timeout=60).read()
        body = data.decode("utf-8-sig", "replace").replace("\r\n", "\n").strip()
        if family["license"] == "ofl":
            start = body.find("SIL OPEN FONT LICENSE")
            head = body[:start]
            notice = re.split(r"This Font Software is licensed", head)[0].strip(" -\n")
            texts.setdefault("SIL Open Font License, Version 1.1", body[start:].strip())
        else:
            notice = "\n".join(line for line in body.split("\n")[:12] if "opyright" in line).strip()
            texts.setdefault("Apache License, Version 2.0" if family["license"] == "apache" else "Ubuntu Font License", body)
        if not notice:
            from fontTools.ttLib import TTFont

            notice = (TTFont(os.path.join(root, family["folder"], family["files"][0]), lazy=True)["name"].getDebugName(0) or "").strip()
        notices.append(f"{family['name']}\n" + "\n".join("    " + line for line in (notice or "No copyright notice in the font or its license file.").split("\n")))
    tags = {"ofl": "SIL Open Font License, Version 1.1", "apache": "Apache License, Version 2.0", "ufl": "Ubuntu Font License"}
    lines = ["Patchy font index: licenses", "",
             "The index holds small pictures of letters and spacing numbers made from the font families listed here, from",
             f"https://github.com/google/fonts at commit {commit}. It is not a font and holds no outlines.",
             "It is distributed under the SIL Open Font License, Version 1.1, except the parts made from the families listed",
             "under the Apache License or the Ubuntu Font License, which are under those licenses.", ""]
    for key, title in tags.items():
        of_kind = [n for f, n in zip(families, notices) if f["license"] == key]
        if of_kind:
            lines += ["=" * 78, f"Families under the {title}", "=" * 78, "", "\n\n".join(of_kind), ""]
    for title, body in texts.items():
        lines += ["=" * 78, title, "=" * 78, "", body, ""]
    return "\n".join(lines) + "\n"


def main():
    import zstandard

    root, out = sys.argv[1], sys.argv[2]
    here = os.path.dirname(os.path.abspath(__file__))
    commit, families = catalog(os.path.join(here, "..", "..", "src", "ui", "open-fonts", "catalog.tsv"))
    names = {f["name"] for f in families}
    families = [f for f in families if not COPIES.search(f["name"]) and
                not (EDITION.search(f["name"]) and EDITION.sub("", f["name"]) in names)]
    with Pool(max(1, (os.cpu_count() or 4) // 2)) as pool:
        results = pool.map(family_styles, [(root, f) for f in families], chunksize=4)
    errors = [e for _, _, found in results for e in found]
    kept = [(f, styles) for f, (_, styles, _) in zip(families, results) if styles]
    blocks, current, count = [], b"", 0
    for family, styles in kept:
        data = text(family["name"]) + struct.pack("<H", len(styles)) + b"".join(styles)
        if count and len(current) + len(data) > BLOCK_BYTES:
            blocks.append(struct.pack("<H", count) + current)
            current, count = b"", 0
        current += data
        count += 1
    blocks.append(struct.pack("<H", count) + current)
    parameters = zstandard.ZstdCompressionParameters.from_level(22, window_log=23, enable_ldm=True)
    packed = [zstandard.ZstdCompressor(compression_params=parameters).compress(b) for b in blocks]
    total = sum(len(s) for _, s in kept)
    header = b"PFIX" + struct.pack("<HHII", VERSION, EM, len(kept), total) + commit.encode("ascii") + struct.pack("<I", len(blocks))
    header += b"".join(struct.pack("<II", len(p), len(b)) for p, b in zip(packed, blocks))
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, f"patchy-font-index-{VERSION}.bin"), "wb") as f:
        f.write(header + b"".join(packed))
    with open(os.path.join(out, f"patchy-font-index-{VERSION}-licenses.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write(licenses(root, [f for f, _ in kept], commit))
    print(f"{len(kept)} families, {total} styles, {len(blocks)} blocks, {sum(map(len, blocks)) / 1e6:.1f} MB raw, "
          f"{(len(header) + sum(map(len, packed))) / 1e6:.1f} MB; left out {len(families) - len(kept)} families without Latin letters")
    for error in errors:
        print("skipped", error)


if __name__ == "__main__":
    main()
