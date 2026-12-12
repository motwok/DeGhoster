# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later

<#
  Compares source files by their tokens, so that a change to comments or
  formatting only (clang-format) does not count as a code change, and maps the
  line numbers of the old file onto the new one for such a change.

  Tokens: identifiers and numbers ([A-Za-z0-9_]+), string and character literals
  (whole), and every other non-blank character on its own. Comments and blanks
  are dropped. Languages: C, C++, C#, resource scripts (// and /* */ comments),
  CMake (# and #[[ ]] comments) and module definitions (; comments). Other files
  have no token form; for them only identical text counts as unchanged.
#>

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Text;

public static class DgCodeTokens
{
    public sealed class Result
    {
        public List<string> Tokens = new List<string>();
        public List<int> Lines = new List<int>();
    }

    // "c" (C-like), "cmake", "def", or null.
    public static string Language(string path)
    {
        string p = path.Replace('\\', '/');
        string name = p.Substring(p.LastIndexOf('/') + 1).ToLowerInvariant();
        if (name == "cmakelists.txt" || name.EndsWith(".cmake")) return "cmake";
        if (name.EndsWith(".def")) return "def";
        foreach (string e in new[] { ".cpp", ".h", ".c", ".hpp", ".rc", ".cs", ".h.in" })
            if (name.EndsWith(e)) return "c";
        return null;
    }

    static bool Word(char c) { return char.IsLetterOrDigit(c) || c == '_'; }

    public static Result Tokenize(string text, string lang)
    {
        var r = new Result();
        int line = 1, i = 0, n = text.Length;
        while (i < n)
        {
            char c = text[i];
            if (c == '\n') { line++; i++; continue; }
            if (char.IsWhiteSpace(c)) { i++; continue; }

            // Comments.
            if (lang == "c" && c == '/' && i + 1 < n && text[i + 1] == '/')
            { while (i < n && text[i] != '\n') i++; continue; }
            if (lang == "c" && c == '/' && i + 1 < n && text[i + 1] == '*')
            {
                i += 2;
                while (i < n && !(text[i] == '*' && i + 1 < n && text[i + 1] == '/')) { if (text[i] == '\n') line++; i++; }
                i += 2; continue;
            }
            if (lang == "cmake" && c == '#')
            {
                if (i + 2 < n && text[i + 1] == '[' && text[i + 2] == '[')
                {
                    i += 3;
                    while (i < n && !(text[i] == ']' && i + 1 < n && text[i + 1] == ']')) { if (text[i] == '\n') line++; i++; }
                    i += 2; continue;
                }
                while (i < n && text[i] != '\n') i++; continue;
            }
            if (lang == "def" && c == ';') { while (i < n && text[i] != '\n') i++; continue; }

            // Literals, whole. A quote right after a digit is a C++ digit separator.
            if (c == '"' || (c == '\'' && lang != "cmake" && !(i > 0 && char.IsDigit(text[i - 1]))))
            {
                int start = i, startLine = line; i++;
                while (i < n && text[i] != c)
                {
                    if (text[i] == '\\' && i + 1 < n) { if (text[i + 1] == '\n') line++; i += 2; continue; }
                    if (text[i] == '\n') line++;
                    i++;
                }
                i++;
                r.Tokens.Add(text.Substring(start, Math.Min(i, n) - start)); r.Lines.Add(startLine);
                continue;
            }

            if (Word(c) || c == '\'')
            {
                int start = i;
                while (i < n && (Word(text[i]) || (text[i] == '\'' && i > start && char.IsDigit(text[i - 1])))) i++;
                if (i == start) i++;
                r.Tokens.Add(text.Substring(start, i - start)); r.Lines.Add(line);
                continue;
            }

            r.Tokens.Add(c.ToString()); r.Lines.Add(line); i++;
        }
        return r;
    }

    static bool SameTokens(Result a, Result b)
    {
        if (a.Tokens.Count != b.Tokens.Count) return false;
        for (int k = 0; k < a.Tokens.Count; k++) if (a.Tokens[k] != b.Tokens[k]) return false;
        return true;
    }

    // True when the two versions differ in comments and blanks at most.
    public static bool Equivalent(string oldText, string newText, string path)
    {
        if (oldText == newText) return true;
        string lang = Language(path);
        if (lang == null) return false;
        return SameTokens(Tokenize(oldText, lang), Tokenize(newText, lang));
    }

    // Old line -> the new lines that hold its tokens; null unless Equivalent.
    public static Dictionary<int, List<int>> LineMap(string oldText, string newText, string path)
    {
        string lang = Language(path);
        var map = new Dictionary<int, List<int>>();
        if (oldText == newText)
        {
            int count = oldText.Split('\n').Length;
            for (int l = 1; l <= count; l++) map[l] = new List<int> { l };
            return map;
        }
        if (lang == null) return null;
        Result a = Tokenize(oldText, lang), b = Tokenize(newText, lang);
        if (!SameTokens(a, b)) return null;
        for (int k = 0; k < a.Tokens.Count; k++)
        {
            List<int> to;
            if (!map.TryGetValue(a.Lines[k], out to)) { to = new List<int>(); map[a.Lines[k]] = to; }
            if (!to.Contains(b.Lines[k])) to.Add(b.Lines[k]);
        }
        return map;
    }
}
'@

function Test-CodeEquivalent([string]$Old, [string]$New, [string]$Path) {
    [DgCodeTokens]::Equivalent($Old.Replace("`r`n", "`n"), $New.Replace("`r`n", "`n"), $Path)
}

function Get-CodeLineMap([string]$Old, [string]$New, [string]$Path) {
    [DgCodeTokens]::LineMap($Old.Replace("`r`n", "`n"), $New.Replace("`r`n", "`n"), $Path)
}

# The text of a blob, or $null when the object is not in the repository.
function Get-GitBlobText([string]$Repo, [string]$Id) {
    $ErrorActionPreference = 'Continue'
    $enc = [Console]::OutputEncoding
    try {
        [Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
        $out = & git -C $Repo cat-file -p $Id 2>$null
        if ($LASTEXITCODE -ne 0) { return $null }
        @($out) -join "`n"
    } finally { [Console]::OutputEncoding = $enc }
}

Export-ModuleMember -Function Test-CodeEquivalent, Get-CodeLineMap, Get-GitBlobText
