#!/usr/bin/env python3
# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
"""Merges Cobertura reports per file and line and checks for 100 % line coverage of src/.

A line counts as covered if any report covers it; the x86 and x64 builds of a file count as one file.
Lines that hold only closing brackets are not code (the compiler attributes function epilogues and
cleanup to them). There are no other exceptions. Exit code 1 below 100 %.

--committed <dir> adds the committed results of the runs the build server cannot do (tests/coverage-data:
the local run with a visible mouse cursor and the formerly manual run). Each <name>.cobertura.xml there
comes with <name>.fingerprint.json, the git blob id of every file under src/ at the time of the run. The
results for a file that has changed since are left out, as their line numbers no longer fit, unless only
comments or formatting changed: then they move to the new line numbers.

Every .cpp file under src/ with code must appear in at least one report.

Usage: coverage_merge.py [--out merged.xml] [--committed <dir>] report.xml...
"""
import json
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import code_tokens  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
BRACES = re.compile(r"^\s*[})\]]+;?\s*(//.*)?$")


def normalize(filename: str, source_roots: list[str]) -> str | None:
    """Repository-relative path with forward slashes, only for files under src/."""
    name = filename.replace("\\", "/")
    candidates = [name] + [r.replace("\\", "/").rstrip("/") + "/" + name for r in source_roots]
    for c in candidates:
        for m in re.finditer(r"(?:^|/)(src/.+)$", c):
            if (ROOT / m.group(1)).is_file():
                return m.group(1)
    return None


def read_report(path: Path) -> dict[str, dict[int, bool]]:
    tree = ET.parse(path)
    roots = [s.text or "" for s in tree.iter("source")]
    result: dict[str, dict[int, bool]] = {}
    for cls in tree.iter("class"):
        rel = normalize(cls.get("filename", ""), roots)
        if rel is None:
            continue
        file_lines = result.setdefault(rel, {})
        for line in cls.iter("line"):
            number = int(line.get("number"))
            file_lines[number] = file_lines.get(number, False) or int(line.get("hits", "0")) > 0
    return result


def blob_id(path: Path) -> str:
    # The same clean filter (line endings) as git add, so the ids match the committed blobs.
    return subprocess.run(["git", "-C", str(ROOT), "hash-object", "--", str(path)], capture_output=True,
                          text=True, check=True).stdout.strip()


def committed(report: Path, notes: list[str]) -> dict[str, dict[int, bool]]:
    """A committed run without the files that changed since, moved for comment-only changes."""
    name = report.name.removesuffix(".cobertura.xml")
    fp_file = report.with_name(f"{name}.fingerprint.json")
    if not fp_file.is_file():
        notes.append(f"{name}: no fingerprint, left out")
        return {}
    fingerprint: dict[str, str] = json.loads(fp_file.read_text(encoding="utf-8-sig"))
    stale: set[str] = set()
    maps: dict[str, dict[int, list[int]]] = {}
    for rel, blob in fingerprint.items():
        path = ROOT / rel
        if path.is_file() and blob_id(path) == blob:
            continue
        old = code_tokens.blob_text(ROOT, blob) if path.is_file() else None
        moved = None if old is None else code_tokens.line_map(old, path.read_text(encoding="utf-8"), rel)
        if moved is None:
            stale.add(rel)
        else:
            maps[rel] = moved
    result = {}
    for rel, lines in read_report(report).items():
        if rel in stale:
            continue
        if rel in maps:
            moved_lines: dict[int, bool] = {}
            for number, hit in lines.items():
                for to in maps[rel].get(number, []):
                    moved_lines[to] = moved_lines.get(to, False) or hit
            lines = moved_lines
        result[rel] = lines
    if stale:
        notes.append(f"{name}: left out for files changed since the run (run it again): " + ", ".join(sorted(stale)))
    elif maps:
        notes.append(f"{name}: included (line numbers moved for files changed in comments or formatting only)")
    else:
        notes.append(f"{name}: included")
    return result


def has_code(path: Path) -> bool:
    text = re.sub(r"//[^\n]*", "", path.read_text(encoding="utf-8"))
    return bool(text.strip())


def main(argv: list[str]) -> int:
    out = None
    data_dir = None
    reports = []
    it = iter(argv)
    for arg in it:
        if arg == "--out":
            out = next(it)
        elif arg == "--committed":
            data_dir = Path(next(it))
        else:
            reports.append(Path(arg))
    if not reports:
        print(__doc__)
        return 2

    runs = [read_report(r) for r in reports]
    notes: list[str] = []
    if data_dir:
        runs += [committed(r, notes) for r in sorted(data_dir.glob("*.cobertura.xml"))]
    lines: dict[str, dict[int, bool]] = {}
    for run in runs:
        for rel, file_lines in run.items():
            merged = lines.setdefault(rel, {})
            for number, hit in file_lines.items():
                merged[number] = merged.get(number, False) or hit

    total = covered = 0
    missing: list[str] = []
    for rel in sorted(lines):
        source = (ROOT / rel).read_text(encoding="utf-8").splitlines()
        for number, hit in sorted(lines[rel].items()):
            text = source[number - 1] if number <= len(source) else ""
            if BRACES.match(text):
                continue
            total += 1
            if hit:
                covered += 1
            else:
                missing.append(f"{rel}:{number}: {text.strip()}")

    unmeasured = [p.relative_to(ROOT).as_posix() for p in sorted((ROOT / "src").rglob("*.cpp"))
                  if p.relative_to(ROOT).as_posix() not in lines and has_code(p)]

    for n in notes:
        print(f"committed {n}")
    for u in unmeasured:
        print(f"not measured {u}")
    for m in missing:
        print(f"uncovered {m}")
    percent = 100.0 if total == 0 else 100.0 * covered / total
    print(f"line coverage: {covered}/{total} = {percent:.2f} % (lines holding only closing brackets not counted)")

    if out:
        root = ET.Element("coverage", {"line-rate": f"{percent / 100:.4f}", "version": "deghoster-merge"})
        classes = ET.SubElement(ET.SubElement(ET.SubElement(root, "packages"), "package", {"name": "DeGhoster"}),
                                "classes")
        for rel in sorted(lines):
            cls = ET.SubElement(classes, "class", {"name": rel, "filename": rel})
            lines_el = ET.SubElement(cls, "lines")
            for number, hit in sorted(lines[rel].items()):
                ET.SubElement(lines_el, "line", {"number": str(number), "hits": "1" if hit else "0"})
        ET.ElementTree(root).write(out, encoding="utf-8", xml_declaration=True)

    return 0 if covered == total and not unmeasured else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
