# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
"""Compares source files by their tokens, so that a change to comments or formatting only does not count
as a code change, and maps the line numbers of the old file onto the new one for such a change.

Tokens: identifiers and numbers ([A-Za-z0-9_]+), string and character literals (whole), and every other
non-blank character on its own. Comments and blanks are dropped. Languages: C, C++, C#, resource scripts
(// and /* */ comments), CMake (# and #[[ ]] comments) and module definitions (; comments). Other files
have no token form; for them only identical text counts as unchanged.
"""
import subprocess
from pathlib import Path


def language(path: str) -> str | None:
    name = path.replace("\\", "/").rsplit("/", 1)[-1].lower()
    if name == "cmakelists.txt" or name.endswith(".cmake"):
        return "cmake"
    if name.endswith(".def"):
        return "def"
    if name.endswith((".cpp", ".h", ".c", ".hpp", ".rc", ".cs", ".h.in")):
        return "c"
    return None


def _word(c: str) -> bool:
    return c.isalnum() or c == "_"


def tokenize(text: str, lang: str) -> tuple[list[str], list[int]]:
    tokens: list[str] = []
    lines: list[int] = []
    line, i, n = 1, 0, len(text)
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if c.isspace():
            i += 1
            continue
        # Comments.
        if lang == "c" and text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
            continue
        if lang == "c" and text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            line += text.count("\n", i, end)
            i = end
            continue
        if lang == "cmake" and c == "#":
            if text.startswith("#[[", i):
                end = text.find("]]", i + 3)
                end = n if end < 0 else end + 2
                line += text.count("\n", i, end)
                i = end
            else:
                while i < n and text[i] != "\n":
                    i += 1
            continue
        if lang == "def" and c == ";":
            while i < n and text[i] != "\n":
                i += 1
            continue
        # Literals, whole. A quote right after a digit is a C++ digit separator.
        if c == '"' or (c == "'" and lang != "cmake" and not (i > 0 and text[i - 1].isdigit())):
            start, start_line = i, line
            i += 1
            while i < n and text[i] != c:
                if text[i] == "\\" and i + 1 < n:
                    if text[i + 1] == "\n":
                        line += 1
                    i += 2
                    continue
                if text[i] == "\n":
                    line += 1
                i += 1
            i += 1
            tokens.append(text[start:min(i, n)])
            lines.append(start_line)
            continue
        if _word(c) or c == "'":
            start = i
            while i < n and (_word(text[i]) or (text[i] == "'" and i > start and text[i - 1].isdigit())):
                i += 1
            if i == start:
                i += 1
            tokens.append(text[start:i])
            lines.append(line)
            continue
        tokens.append(c)
        lines.append(line)
        i += 1
    return tokens, lines


def equivalent(old: str, new: str, path: str) -> bool:
    """True when the two versions differ in comments and blanks at most."""
    old, new = old.replace("\r\n", "\n"), new.replace("\r\n", "\n")
    if old == new:
        return True
    lang = language(path)
    return lang is not None and tokenize(old, lang)[0] == tokenize(new, lang)[0]


def line_map(old: str, new: str, path: str) -> dict[int, list[int]] | None:
    """Old line -> the new lines that hold its tokens; None unless equivalent."""
    old, new = old.replace("\r\n", "\n"), new.replace("\r\n", "\n")
    if old == new:
        return {n: [n] for n in range(1, old.count("\n") + 2)}
    lang = language(path)
    if lang is None:
        return None
    (a, a_lines), (b, b_lines) = tokenize(old, lang), tokenize(new, lang)
    if a != b:
        return None
    result: dict[int, list[int]] = {}
    for k in range(len(a)):
        to = result.setdefault(a_lines[k], [])
        if b_lines[k] not in to:
            to.append(b_lines[k])
    return result


def blob_text(repo: Path, blob: str) -> str | None:
    """The text of a git blob, or None when the object is not in the repository."""
    r = subprocess.run(["git", "-C", str(repo), "cat-file", "-p", blob], capture_output=True)
    return r.stdout.decode("utf-8", "replace") if r.returncode == 0 else None
