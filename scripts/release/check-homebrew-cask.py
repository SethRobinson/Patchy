#!/usr/bin/env python3
"""Check that Homebrew's patchy cask serves a published Patchy release.

After a release is published on GitHub, Homebrew's autobump updates the cask
(docs/auto-update-homebrew.md, "Releases"). This reads the cask from
formulae.brew.sh and compares its version, download URL and sha256 with the
release. It posts nothing and changes nothing.

  python scripts/release/check-homebrew-cask.py --version 1.58 --dmg build/package/Patchy-1.58.dmg
  python scripts/release/check-homebrew-cask.py --version 1.58 --sha256 <hex>
  python scripts/release/check-homebrew-cask.py --version 1.58   (version and URL only)

Exit codes: 0 the cask serves this release; 1 a mismatch (wrong URL or sha256,
or a newer cask than this release); 2 the cask still names an older version
(autobump has not run yet: check again later); 3 the cask could not be read.
"""

import argparse
import hashlib
import json
import re
import sys
import urllib.request

API_URL = "https://formulae.brew.sh/api/cask/patchy.json"
DMG_URL = "https://github.com/SethRobinson/Patchy/releases/download/v{version}/PatchyMacOS.dmg"


def version_key(text):
    return tuple(int(part) for part in text.split("."))


def file_sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True, help="the published version, such as 1.58")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--dmg", help="the published dmg, to compare its sha256")
    source.add_argument("--sha256", help="the published dmg's sha256 (from SHA256SUMS.txt)")
    parser.add_argument("--api-url", default=API_URL, help=argparse.SUPPRESS)
    args = parser.parse_args()

    if not re.fullmatch(r"\d+(?:\.\d+)+", args.version):
        parser.error(f"--version {args.version!r} is not a dotted version")
    expected_sha = None
    if args.dmg:
        expected_sha = file_sha256(args.dmg)
    elif args.sha256:
        expected_sha = args.sha256.strip().lower()

    try:
        request = urllib.request.Request(args.api_url, headers={"User-Agent": "patchy-release-check"})
        with urllib.request.urlopen(request, timeout=30) as response:
            cask = json.load(response)
    except Exception as error:  # network, HTTP or JSON failure
        print(f"[FAIL] could not read {args.api_url}: {error}")
        return 3

    cask_version = str(cask.get("version", ""))
    print(f"cask version {cask_version}, url {cask.get('url')}, sha256 {cask.get('sha256')}")
    if not re.fullmatch(r"\d+(?:\.\d+)+", cask_version):
        print(f"[FAIL] the cask's version {cask_version!r} is not a dotted version")
        return 1
    if version_key(cask_version) < version_key(args.version):
        print(f"[WAIT] the cask still names {cask_version}; autobump has not picked up {args.version} yet")
        return 2
    if cask_version != args.version:
        print(f"[FAIL] the cask names {cask_version}, newer than {args.version}")
        return 1

    failed = False
    expected_url = DMG_URL.format(version=args.version)
    if cask.get("url") != expected_url:
        print(f"[FAIL] the cask downloads {cask.get('url')}, not {expected_url}")
        failed = True
    if expected_sha is not None and str(cask.get("sha256", "")).lower() != expected_sha:
        print(f"[FAIL] the cask's sha256 {cask.get('sha256')} is not the dmg's {expected_sha}")
        failed = True
    if failed:
        return 1
    checked = "version, URL and sha256" if expected_sha is not None else "version and URL"
    print(f"[PASS] Homebrew's patchy cask serves {args.version} ({checked})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
