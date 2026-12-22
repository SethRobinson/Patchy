#!/usr/bin/env python3
"""Display translations of the G'MIC filter text (docs/gmic-translations.md).

Reads the offered filters of src/filters/gmic/gmic_stdlib.gmic (the same declaration
rules as gmic_catalog.cpp, limited by patchy_filters_allowlist.txt) and keeps one Qt
catalog per language in translations/gmic/gmic_<code>.ts. The vendored library is never
edited: a G'MIC update replaces it, then `update` brings every catalog in line.

    python scripts/dev/gmic/gmic_translations.py update
        Adds new strings as unfinished entries, drops strings the library no longer
        offers, keeps every existing translation, and reports the counts per language.
    python scripts/dev/gmic/gmic_translations.py check [--stamp FILE]
        The build gate: every catalog holds exactly the extracted strings, every entry
        is filled, and each translation keeps its source's markup, literal \\n and %N
        placeholders. Exit 1 on any problem.
    python scripts/dev/gmic/gmic_translations.py export <code> <out.json> [--all]
        The unfinished entries of one language (every entry with --all) as JSON
        [{"context", "source", "kinds", "filters", "translation"}] for a translator.
    python scripts/dev/gmic/gmic_translations.py import <code> <in.json>
        Writes the "translation" fields of such a file into the catalog.

Only the standard library is used. Keep the extraction rules in step with
src/ui/gmic_text.cpp (`gmic_text_needs_translation`, the credit-note templates).
"""

import argparse
import json
import re
import sys
import xml.etree.ElementTree as ElementTree
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parents[3]
GMIC_DIR = ROOT / "src" / "filters" / "gmic"
CATALOG_DIR = ROOT / "translations" / "gmic"
CONTEXTS_FILE = CATALOG_DIR / "gmic_contexts.txt"

# The shipped non-English languages (docs/localization.md); English is the source.
LANGUAGES = ["ar", "de", "es", "fr", "he", "it", "ja", "ko", "pl", "pt_BR", "ru", "uk", "zh_CN", "zh_TW"]

# The shared context, folder names' own context (a folder "Frames" holds picture frames, a
# label "Frames" counts animation frames), and the prefix of a filter's own context
# (gmic:<filter id>) for the few strings listed in gmic_contexts.txt that need a different
# translation there.
SHARED_CONTEXT = "gmic"
FOLDER_CONTEXT = "gmic-folder"
FILTER_CONTEXT_PREFIX = "gmic:"

# ---------------------------------------------------------------------------------------
# Catalog reading: a port of parse_catalog in src/filters/gmic/gmic_catalog.cpp.

TYPES = {
    "bool", "button", "choice", "color", "point", "file", "filein", "fileout", "file_in",
    "file_out", "float", "folder", "int", "link", "note", "text", "separator", "value",
}
LAYOUT_TYPES = {"note", "link", "separator"}


def trimmed(text):
    return text.strip(" \t\r\n")


def plain_name(marked_up):
    out = []
    in_tag = False
    for ch in marked_up:
        if ch == "<":
            in_tag = True
        elif ch == ">":
            in_tag = False
        elif not in_tag:
            out.append(ch)
    text = "".join(out)
    for entity, replacement in (("&amp;", "&"), ("&lt;", "<"), ("&gt;", ">"), ("&quot;", '"')):
        text = text.replace(entity, replacement)
    return trimmed(text)


def declaration_lines(commands):
    lines = []
    continuing = False
    for line in commands.split("\n"):
        if line.endswith("\r"):
            line = line[:-1]
        if continuing:
            if line.startswith("#"):
                line = line[1:]
            continuing = line.endswith("\\")
            if continuing:
                line = line[:-1]
            lines[-1] += line
            continue
        if not line.startswith("#@gui "):
            continue
        line = line[len("#@gui "):]
        continuing = line.endswith("\\")
        if continuing:
            line = line[:-1]
        lines.append(line)
    return lines


def split_arguments(text):
    arguments = []
    current = []
    quoted = False
    any_quote = False
    index = 0
    while index < len(text):
        ch = text[index]
        if ch == "\\" and quoted and index + 1 < len(text) and text[index + 1] == '"':
            current.append('"')
            index += 1
        elif ch == '"':
            quoted = not quoted
            any_quote = True
        elif ch == "," and not quoted:
            arguments.append("".join(current) if any_quote else trimmed("".join(current)))
            current = []
            any_quote = False
        elif quoted or any_quote:
            if quoted:
                current.append(ch)
        else:
            current.append(ch)
        index += 1
    if any_quote or trimmed("".join(current)) or arguments:
        arguments.append("".join(current) if any_quote else trimmed("".join(current)))
    return arguments


NUMBER = re.compile(r"^[ \t\n\r\f\v]*[+-]?(?:(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?|inf(?:inity)?|nan)$", re.I)


def is_number(text):
    # strtod accepts leading white space and the whole text must be consumed.
    return bool(text) and NUMBER.match(text) is not None


def interpret(parameter, raw):
    arguments = parameter["arguments"]
    kind = parameter["type"]
    if kind == "choice":
        first_label = 1 if len(arguments) > 1 and is_number(arguments[0]) else 0
        parameter["choices"] = arguments[first_label:]
    elif kind == "link":
        if arguments:
            parameter["url"] = arguments[-1]
            parameter["text"] = (arguments[-2] if len(arguments) > 1 and not is_number(arguments[-2])
                                 else parameter["url"])
    elif kind == "note":
        label = trimmed(raw)
        if len(label) >= 2 and label[0] == '"' and label[-1] == '"':
            label = label[1:-1]
        parameter["text"] = label


def parse_parameters(text, filter_, diagnostics):
    at = 0
    size = len(text)
    while at < size:
        while at < size and (text[at].isspace() or text[at] == ","):
            at += 1
        if at >= size:
            return
        equals = text.find("=", at)
        if equals < 0:
            diagnostics.append(f"{filter_['name']}: no '=' after a parameter name")
            return
        parameter = {"name": trimmed(text[at:equals]), "type": "", "arguments": [], "choices": [],
                     "text": "", "url": ""}
        type_start = equals + 1
        while type_start < size and text[type_start] in " \t":
            type_start += 1
        if type_start >= size:
            diagnostics.append(f"{filter_['name']}: no type after '='")
            return
        while type_start < size and text[type_start] in "_~":
            type_start += 1
        open_at = type_start
        while open_at < size and (text[open_at].isascii() and text[open_at].isalpha() or text[open_at] == "_"):
            open_at += 1
        kind = text[type_start:open_at]
        while open_at < size and text[open_at] in " \t":
            open_at += 1
        if kind not in TYPES or open_at >= size:
            diagnostics.append(f"{filter_['name']}: unknown parameter type")
            return
        if kind in ("filein", "fileout", "file_in", "file_out"):
            kind = "file"
        parameter["type"] = kind
        opener = text[open_at]
        closer = {"(": ")", "[": "]", "{": "}"}.get(opener)
        close = text.find(closer, open_at + 1) if closer else -1
        if close < 0:
            diagnostics.append(f"{filter_['name']}: unterminated parameter arguments")
            return
        raw = text[open_at + 1:close]
        parameter["arguments"] = split_arguments(raw)
        interpret(parameter, raw)
        at = close + 1
        if at + 1 < size and text[at] == "_" and text[at + 1] in "012":
            at += 2
            if at < size and text[at] in "+-*":
                at += 1
        filter_["parameters"].append(parameter)


def parse_filter_line(line, filter_):
    colon = line.find(":")
    filter_["name"] = plain_name(line[:colon])
    rest = trimmed(line[colon + 1:])
    mode_colon = rest.rfind(":")
    if mode_colon >= 0:
        mode = trimmed(rest[mode_colon + 1:])
        if len(mode) == 1 and mode in "x.*+-vi":
            rest = trimmed(rest[:mode_colon])
    comma = rest.find(",")
    filter_["command"] = trimmed(rest if comma < 0 else rest[:comma])
    return bool(filter_["command"]) and filter_["command"] != "_none_"


def parse_catalog(commands):
    filters, diagnostics, folders, uses = [], [], [], {}
    current, parameters, have_filter = None, "", False

    def finish():
        nonlocal current, parameters, have_filter
        if have_filter:
            parse_parameters(parameters, current, diagnostics)
            filters.append(current)
        current, parameters, have_filter = None, "", False

    for raw in declaration_lines(commands):
        line = trimmed(raw)
        if not line:
            continue
        if line[0] == ":":
            parameters += trimmed(line[1:]) + " "
            continue
        finish()
        if ":" not in line:
            leave = len(line) - len(line.lstrip("_"))
            del folders[max(0, len(folders) - leave):]
            name = plain_name(line[leave:])
            if name:
                folders.append(name)
            continue
        current = {"id": "", "name": "", "folder_path": list(folders), "command": "", "parameters": []}
        if not parse_filter_line(line, current):
            current, parameters = None, ""
            continue
        uses[current["command"]] = uses.get(current["command"], 0) + 1
        count = uses[current["command"]]
        current["id"] = current["command"] if count == 1 else f"{current['command']}#{count}"
        have_filter = True
    finish()
    return filters, diagnostics


def parse_allowlist(text):
    ids = []
    for line in text.split("\n"):
        stripped = line.lstrip(" \t\r")
        if not stripped or stripped[0] == "#":
            continue
        ids.append(re.split(r"[ \t\r]", stripped, maxsplit=1)[0])
    return ids


def offered_filters():
    library = (GMIC_DIR / "gmic_stdlib.gmic").read_bytes().decode("utf-8")
    filters, diagnostics = parse_catalog(library)
    if diagnostics:
        raise SystemExit("gmic_stdlib.gmic declarations not read:\n  " + "\n  ".join(diagnostics))
    allowed = set(parse_allowlist((GMIC_DIR / "patchy_filters_allowlist.txt").read_text(encoding="utf-8")))
    return [f for f in filters if f["id"] in allowed]


# ---------------------------------------------------------------------------------------
# What is translated. Mirrored by src/ui/gmic_text.cpp.

# A run of two or more letters that is not only a unit makes text translatable; numbers,
# sizes ("1x1", "50%") and single letters ("R", "X") stay as G'MIC writes them.
UNITS = {"px", "pt", "dB", "Hz", "kHz", "ms", "deg", "fps", "bpp", "dpi", "ppi", "mm", "cm", "Mb",
         "MB", "Kb", "KB", "kb"}
TAG = re.compile(r"<[^>]*>")


def letter_runs(text):
    run = []
    for ch in text + " ":
        if ch.isalpha():
            run.append(ch)
        elif run:
            yield "".join(run)
            run = []


def needs_translation(text):
    plain = TAG.sub(" ", text)
    for entity in ("&amp;", "&lt;", "&gt;", "&quot;", "&nbsp;"):
        plain = plain.replace(entity, " ")
    return any(len(word) >= 2 and word not in UNITS for word in letter_runs(plain))


# The credit lines most filters end with become one template per shape; the names and
# the date stay as written. The key collapses white-space runs (rich text shows one).
# Names may be separated by ", " or " and "; the period after the names and the run of
# (no-break) spaces before "Latest Update" vary.
_NAME = r"<i>([^<]*)</i>"
_UPDATE = r"\.?[\s\u00a0]+Latest Update\s?: <i>([^<]*)</i>\.</small>$"
CREDIT_TEMPLATES = [
    (re.compile(r"^<small>Authors?: " + _NAME + _UPDATE),
     "<small>Author: <i>%1</i>. Latest Update: <i>%2</i>.</small>"),
    (re.compile(r"^<small>Authors?: " + _NAME + r" and +" + _NAME + _UPDATE),
     "<small>Authors: <i>%1</i> and <i>%2</i>. Latest Update: <i>%3</i>.</small>"),
    (re.compile(r"^<small>Authors?: " + _NAME + r", " + _NAME + r" and +" + _NAME + _UPDATE),
     "<small>Authors: <i>%1</i>, <i>%2</i> and <i>%3</i>. Latest Update: <i>%4</i>.</small>"),
]


def credit_template(note):
    for pattern, template in CREDIT_TEMPLATES:
        if pattern.match(note):
            return template
    return None


def read_contexts():
    """(filter id, English text) pairs that get the filter's own context."""
    pairs = set()
    if CONTEXTS_FILE.exists():
        for line in CONTEXTS_FILE.read_text(encoding="utf-8").split("\n"):
            if not line.strip() or line.startswith("#"):
                continue
            ident, _, text = line.partition("\t")
            pairs.add((ident.strip(), text))
    return pairs


def extract():
    """Ordered {(context, source): {"kinds": [...], "filters": [...]}} in library order."""
    own_context = read_contexts()
    entries = {}

    def add(filter_id, kind, text):
        if not text or not needs_translation(text):
            return
        if kind == "note":
            text = credit_template(text) or text
        context = FOLDER_CONTEXT if kind == "folder" else SHARED_CONTEXT
        if filter_id and (filter_id, text) in own_context:
            context = FILTER_CONTEXT_PREFIX + filter_id
        entry = entries.setdefault((context, text), {"kinds": [], "filters": []})
        if kind not in entry["kinds"]:
            entry["kinds"].append(kind)
        if filter_id and filter_id not in entry["filters"]:
            entry["filters"].append(filter_id)

    for filter_ in offered_filters():
        for folder in filter_["folder_path"]:
            add(None, "folder", folder)
        add(filter_["id"], "filter", filter_["name"])
        for parameter in filter_["parameters"]:
            kind = parameter["type"]
            if kind == "note":
                add(filter_["id"], "note", parameter["text"])
            elif kind == "link":
                if parameter["text"] != parameter["url"]:
                    add(filter_["id"], "link", parameter["text"])
            elif kind not in LAYOUT_TYPES and kind != "value":
                add(filter_["id"], "label", parameter["name"])
                for choice in parameter["choices"]:
                    add(filter_["id"], "choice", choice)
    return entries


# ---------------------------------------------------------------------------------------
# Catalog files.

LICENSE_COMMENT = ("Translations of the G'MIC standard filter library's interface text "
                   "(https://gmic.eu), CeCILL-C: see translations/gmic/README.md.")


def catalog_path(code):
    return CATALOG_DIR / f"gmic_{code}.ts"


def read_catalog(code):
    """{(context, source): (translation, finished)} from one language's .ts file."""
    path = catalog_path(code)
    if not path.exists():
        return {}, None
    root = ElementTree.parse(path).getroot()
    out = {}
    for context in root.findall("context"):
        name = context.findtext("name") or ""
        for message in context.findall("message"):
            source = message.findtext("source") or ""
            node = message.find("translation")
            text = (node.text or "") if node is not None else ""
            finished = node is not None and node.get("type") not in ("unfinished", "obsolete", "vanished")
            out[(name, source)] = (text, finished and bool(text))
    return out, root.get("language")


def comment_for(info):
    filters = info["filters"]
    shown = ", ".join(filters[:4]) + (f" (+{len(filters) - 4})" if len(filters) > 4 else "")
    return ", ".join(info["kinds"]) + (f"; {shown}" if shown else "")


def write_catalog(code, entries, translations):
    by_context = {}
    for (context, source), info in entries.items():
        by_context.setdefault(context, []).append((source, info))
    lines = ['<?xml version="1.0" encoding="utf-8"?>', "<!DOCTYPE TS>",
             f'<TS version="2.1" language="{code}" sourcelanguage="en">',
             f"<!-- {LICENSE_COMMENT} -->"]
    for context in sorted(by_context, key=lambda name: (name != SHARED_CONTEXT, name)):
        lines += ["<context>", f"    <name>{escape(context)}</name>"]
        for source, info in by_context[context]:
            text, finished = translations.get((context, source), ("", False))
            state = "" if finished else ' type="unfinished"'
            lines += ["    <message>",
                      f"        <source>{escape(source)}</source>",
                      f"        <extracomment>{escape(comment_for(info))}</extracomment>",
                      f"        <translation{state}>{escape(text)}</translation>",
                      "    </message>"]
        lines.append("</context>")
    lines.append("</TS>")
    catalog_path(code).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


# ---------------------------------------------------------------------------------------
# Markup checks.

PLACEHOLDER = re.compile(r"%\d+")


def markup_signature(text):
    # Only ASCII whitespace folds: a non-breaking space inside a tag ("<img\u00a0src") breaks it.
    tags = sorted(re.sub(r"[ \t\r\n]+", " ", tag) for tag in TAG.findall(text))
    entities = sorted(re.findall(r"&[a-zA-Z]+;|&#\d+;", text))
    return tags, entities, text.count("\\n"), sorted(PLACEHOLDER.findall(text))


def markup_problem(source, translation):
    want_tags, want_entities, want_breaks, want_args = markup_signature(source)
    tags, entities, breaks, args = markup_signature(translation)
    if tags != want_tags:
        return "markup tags differ from the source"
    if breaks != want_breaks:
        return f"literal \\n count {breaks}, source has {want_breaks}"
    if args != want_args:
        return "placeholders differ from the source"
    if entities != want_entities and not set(want_entities) <= set(entities):
        return "entities differ from the source"
    if "\n" in translation:
        return "a real line break (use the literal \\n the source uses)"
    if translation.count("\u00a0") < source.count("\u00a0"):
        return "non-breaking spaces (U+00A0) of the source became ordinary spaces"
    return None


# ---------------------------------------------------------------------------------------
# Commands.

def command_update(_args):
    entries = extract()
    CATALOG_DIR.mkdir(parents=True, exist_ok=True)
    print(f"{len(entries)} strings from {len(offered_filters())} offered filters")
    for code in LANGUAGES:
        old, _ = read_catalog(code)
        new = sum(1 for key in entries if key not in old)
        dropped = sum(1 for key in old if key not in entries)
        unfinished = sum(1 for key in entries if not old.get(key, ("", False))[1])
        write_catalog(code, entries, old)
        print(f"  {code:6s} {new:5d} new, {dropped:5d} dropped, {unfinished:5d} to translate")
    return 0


def check_problems():
    entries = extract()
    problems = []
    for code in LANGUAGES:
        catalog, language = read_catalog(code)
        if not catalog:
            problems.append(f"{catalog_path(code).name}: missing; run scripts/dev/gmic/gmic_translations.py update")
            continue
        if language != code:
            problems.append(f"{catalog_path(code).name}: language attribute {language!r}, expected {code!r}")
        missing = [key for key in entries if key not in catalog]
        extra = [key for key in catalog if key not in entries]
        if missing or extra:
            problems.append(f"{catalog_path(code).name}: {len(missing)} strings missing and {len(extra)} no "
                            "longer offered; run scripts/dev/gmic/gmic_translations.py update")
        unfinished = 0
        for key in entries:
            text, finished = catalog.get(key, ("", False))
            if key in catalog and not finished:
                unfinished += 1
                continue
            if key in catalog:
                problem = markup_problem(key[1], text)
                if problem:
                    problems.append(f"{catalog_path(code).name}: {key[1][:70]!r}: {problem}")
        if unfinished:
            problems.append(f"{catalog_path(code).name}: {unfinished} unfinished entries")
    return problems


def command_check(args):
    problems = check_problems()
    stamp = Path(args.stamp) if args.stamp else None
    if stamp is not None and stamp.exists():
        stamp.unlink()
    if problems:
        print("G'MIC translation catalogs are not ready:", file=sys.stderr)
        for problem in problems[:200]:
            print("  " + problem, file=sys.stderr)
        if len(problems) > 200:
            print(f"  ... and {len(problems) - 200} more", file=sys.stderr)
        return 1
    if stamp is not None:
        stamp.parent.mkdir(parents=True, exist_ok=True)
        stamp.write_text("ok\n", encoding="utf-8")
    print(f"G'MIC translation catalogs: {len(LANGUAGES)} languages complete")
    return 0


def command_export(args):
    entries = extract()
    catalog, _ = read_catalog(args.code)
    rows = []
    for (context, source), info in entries.items():
        text, finished = catalog.get((context, source), ("", False))
        if finished and not args.all:
            continue
        rows.append({"context": context, "source": source, "kinds": info["kinds"],
                     "filters": info["filters"][:4], "translation": text})
    Path(args.path).write_text(json.dumps(rows, ensure_ascii=False, indent=1), encoding="utf-8", newline="\n")
    print(f"{len(rows)} entries written to {args.path}")
    return 0


def command_import(args):
    entries = extract()
    catalog, _ = read_catalog(args.code)
    rows = json.loads(Path(args.path).read_text(encoding="utf-8"))
    applied, rejected = 0, []
    for row in rows:
        key = (row.get("context", SHARED_CONTEXT), row["source"])
        text = row.get("translation", "")
        if key not in entries or not text:
            continue
        problem = markup_problem(key[1], text)
        if problem:
            rejected.append(f"{key[1][:60]!r}: {problem}")
            continue
        catalog[key] = (text, True)
        applied += 1
    write_catalog(args.code, entries, catalog)
    print(f"{args.code}: {applied} translations written, {len(rejected)} rejected")
    for line in rejected:
        print("  " + line)
    return 1 if rejected else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("update").set_defaults(run=command_update)
    check = commands.add_parser("check")
    check.add_argument("--stamp")
    check.set_defaults(run=command_check)
    export = commands.add_parser("export")
    export.add_argument("code", choices=LANGUAGES)
    export.add_argument("path")
    export.add_argument("--all", action="store_true")
    export.set_defaults(run=command_export)
    importer = commands.add_parser("import")
    importer.add_argument("code", choices=LANGUAGES)
    importer.add_argument("path")
    importer.set_defaults(run=command_import)
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
