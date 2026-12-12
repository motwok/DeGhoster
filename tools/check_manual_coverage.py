#!/usr/bin/env python3
# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
"""Fails when the committed manual coverage run is older than the code.

tools/coverage-manual.ps1 records, next to its results, the git blob id of every file under src/ as it
was during the run (tests/coverage-data/manual.fingerprint.json). This compares that record with src/ at
--rev: any file changed, added or removed since the run means the manual test has to be done again. A file
whose code is the same and only comments or formatting differ does not count (code_tokens.py).

With --base, a change that does not touch src/ at all passes: there is no new code for a manual run to
cover. The "Manual test is current" job passes the PR's base commit, and branch protection makes the
branch merge master first, so the code checked here is the code that lands.

Usage: check_manual_coverage.py [--rev <commit>] [--base <commit>]
"""
import json
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import code_tokens  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
FINGERPRINT = "tests/coverage-data/manual.fingerprint.json"


def git(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)


def result(verdict: str, lines: list[str], code: int) -> int:
    print("\n".join(lines))
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write("\n".join([f"### Manual test: {verdict}", ""] + lines) + "\n")
    return code


def main(argv: list[str]) -> int:
    rev, base = "HEAD", None
    it = iter(argv)
    for arg in it:
        if arg == "--rev":
            rev = next(it)
        elif arg == "--base":
            base = next(it)
        else:
            print(__doc__)
            return 2

    if base:
        diff = git("diff", "--quiet", base, rev, "--", "src")
        if diff.returncode == 0:
            return result("not needed", ["This change does not touch `src/`, so no manual run is required."], 0)
        if diff.returncode != 1:
            raise RuntimeError(f"git diff {base} {rev} failed: {diff.stderr}")

    listing = git("ls-tree", "-r", rev, "--", "src")
    if listing.returncode != 0:
        raise RuntimeError(f"git ls-tree {rev} failed: {listing.stderr}")
    tree = {}
    for line in listing.stdout.splitlines():
        meta, path = line.split("\t", 1)
        tree[path] = meta.split(" ")[2]

    shown = git("show", f"{rev}:{FINGERPRINT}")
    if shown.returncode != 0:
        return result("missing", [f"No manual coverage run is recorded (`{FINGERPRINT}`).", "",
                                  "Run `tools\\coverage-manual.ps1` and commit `tests\\coverage-data`."], 1)
    run: dict[str, str] = json.loads(shown.stdout.lstrip("\ufeff"))

    changed = sorted(p for p in tree if p in run and run[p] != tree[p])
    cosmetic = []
    for p in changed:
        old, new = code_tokens.blob_text(ROOT, run[p]), code_tokens.blob_text(ROOT, tree[p])
        if old is not None and new is not None and code_tokens.equivalent(old, new, p):
            cosmetic.append(p)
    changed = [p for p in changed if p not in cosmetic]
    added = sorted(p for p in tree if p not in run)
    removed = sorted(p for p in run if p.startswith("src/") and p not in tree)

    if not (changed or added or removed):
        lines = [f"The committed manual run matches all {len(tree)} files under `src/`."]
        if cosmetic:
            lines += ["", "Changed in comments or formatting only:", ""] + [f"* `{p}`" for p in cosmetic]
        return result("current", lines, 0)

    lines = ["The committed manual run is older than the code. Changed since the run:", ""]
    lines += [f"* `{p}` (changed)" for p in changed]
    lines += [f"* `{p}` (new)" for p in added]
    lines += [f"* `{p}` (removed)" for p in removed]
    lines += ["", "Run `tools\\coverage-manual.ps1` on this code and commit `tests\\coverage-data`."]
    return result("outdated", lines, 1)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
