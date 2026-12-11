#!/usr/bin/env python3
"""Fail CI if native/build-mac.sh no longer extracts every source in native/build.ps1."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
powershell = (root / "native" / "build.ps1").read_text(encoding="utf-8")
mac_script = (root / "native" / "build-mac.sh").read_text(encoding="utf-8")

block = re.search(r"\$sources\s*=\s*@\((.*?)\)\s*\|\s*ForEach-Object", powershell, re.S)
if not block:
    sys.exit("could not locate the $sources array in native/build.ps1")

expected = []
for match in re.finditer(r'"\$(root|mh)\\([^"]+\.(?:c|cpp))"', block.group(1)):
    base, relative = match.groups()
    relative = relative.replace("\\", "/")
    expected.append(relative if base == "root" else f"third_party/minhook/{relative}")

grep = re.search(r"grep -oE '([^']+)'\s+build\.ps1", mac_script)
if not grep:
    sys.exit("could not locate the build.ps1 extraction expression in native/build-mac.sh")

try:
    pattern = re.compile(grep.group(1))
except re.error as error:
    sys.exit(f"invalid build-mac grep expression: {error}")

actual = []
for match in pattern.finditer(powershell):
    token = match.group(0)
    base, relative = token[1:].split("\\", 1)
    relative = relative.replace("\\", "/")
    actual.append(relative if base == "root" else f"third_party/minhook/{relative}")

if not expected:
    sys.exit("no source files were parsed from the MSVC source list")
if sorted(expected) != sorted(actual):
    missing = sorted(set(expected) - set(actual))
    extra = sorted(set(actual) - set(expected))
    sys.exit(f"build source lists differ; missing from macOS extraction: {missing}; unexpected: {extra}")
if len(expected) != len(actual):
    sys.exit("build source list contains duplicate or multiply matched entries")

missing_files = [name for name in expected if not (root / "native" / name).is_file()]
if missing_files:
    sys.exit(f"source files referenced by the build are missing: {missing_files}")

print(f"macOS source extraction matches all {len(expected)} MSVC source files.")
