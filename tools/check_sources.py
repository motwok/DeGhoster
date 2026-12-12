#!/usr/bin/env python3
# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
"""Source checks for CI: license header, no raw non-ASCII characters in code, and string catalogs that
match.

- Every source names its author and license near the top:
  "Copyright (c) Emmo Emminghaus" and "SPDX-License-Identifier: AGPL-3.0-or-later". Data and
  configuration without comments (JSON, the GitHub settings) and the notices of others are left out.
- Code holds no raw non-ASCII character; write it as an escape (\\uXXXX). The string catalogs
  (src/DeGhoster/strings_*.rc) are data and may hold UTF-8.
- Every catalog defines exactly the string ids of strings_en.rc, every id that resource.h declares is in
  strings_en.rc, and every catalog is built (cmake/Languages.cmake).
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ("Copyright (c) Emmo Emminghaus", "SPDX-License-Identifier: AGPL-3.0-or-later")
CODE_SUFFIXES = {".cpp", ".h", ".rc", ".cs", ".ps1", ".psm1", ".wxs",
                 ".py", ".sh", ".cmd", ".cmake", ".in", ".def", ".manifest", ".csproj"}
CATALOG_DIR = "src/DeGhoster/"


def tracked_files() -> list[str]:
    out = subprocess.run(["git", "ls-files", "-co", "--exclude-standard"], cwd=ROOT, capture_output=True,
                         text=True, check=True).stdout
    return [line for line in out.splitlines() if line and (ROOT / line).is_file()]


def needs_header(path: str) -> bool:
    p = Path(path)
    return p.suffix.lower() in CODE_SUFFIXES or p.name == "CMakeLists.txt" or \
        path.startswith((".github/workflows/", ".github/actions/")) and p.suffix == ".yml"


def is_catalog(path: str) -> bool:
    return path.startswith(CATALOG_DIR) and Path(path).name.startswith("strings_") and path.endswith(".rc")


def ids(text: str, pattern: str) -> set[str]:
    return set(re.findall(pattern, text, re.MULTILINE))


def main() -> int:
    errors = []
    files = tracked_files()
    for path in files:
        p = Path(path)
        if not needs_header(path):
            continue
        data = (ROOT / path).read_bytes()
        top = b"\n".join(data.split(b"\n")[:20])
        for h in HEADER:
            if h.encode() not in top:
                errors.append(f"{path}: no '{h}' in the first 20 lines")
        if not is_catalog(path) and p.suffix != ".yml":
            for number, line in enumerate(data.split(b"\n"), 1):
                if any(b > 0x7F for b in line):
                    errors.append(f"{path}:{number}: raw non-ASCII character; write it as an escape")

    id_pattern = r"^\s*(IDS_\w+)\s"
    en = ids((ROOT / CATALOG_DIR / "strings_en.rc").read_text(encoding="utf-8"), id_pattern)
    declared = ids((ROOT / CATALOG_DIR / "resource.h").read_text(encoding="utf-8"), r"^#define\s+(IDS_\w+)\s")
    for i in sorted(declared - en):
        errors.append(f"strings_en.rc: {i} (declared in resource.h) is missing")
    built = (ROOT / "cmake" / "Languages.cmake").read_text(encoding="utf-8")
    catalogs = [f for f in files if is_catalog(f)]
    for c in catalogs:
        name = Path(c).name
        if name != "strings_en.rc" and f'={name}"' not in built:
            errors.append(f"{c}: not listed in cmake/Languages.cmake")
        try:
            text = (ROOT / c).read_bytes().decode("utf-8")
        except UnicodeDecodeError:
            errors.append(f"{c}: not valid UTF-8")
            continue
        found = ids(text, id_pattern)
        errors += [f"{c}: {i} is missing" for i in sorted(en - found)]
        errors += [f"{c}: {i} is not in strings_en.rc" for i in sorted(found - en)]

    for e in errors:
        print(e)
    print(f"{len(errors)} finding(s)." if errors else f"Source checks passed ({len(files)} files, {len(catalogs)} catalogs).")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
