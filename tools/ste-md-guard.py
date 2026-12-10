#!/usr/bin/env python3
"""PreToolUse hook: lint markdown edits with ste-lint.py before they land.

Reads the hook payload from stdin (JSON). Non-markdown targets exit at once so
ordinary writes are not delayed; heavy modules load only on the markdown path.
Hard violations deny the tool call: exit 2 blocks, and stderr carries the reason.
"""
import json
import sys
from collections import Counter

WRITE_TOOLS = {"edit", "write", "apply_patch", "replace"}


def extract_path(tool_name, tool_input) -> str:
    return tool_input.get("file_path") or tool_input.get("path") or ""


def parse_patch_targets(patch) -> list[tuple[str, list[str]]]:
    """Split a patch into (path, body) for every file it touches. The body
    holds that file's patch lines: hunk headers, context, and changes."""
    import re
    targets = []
    path = None
    body = []

    def flush() -> None:
        if path is not None:
            targets.append((path, body))

    for line in patch.splitlines():
        header = re.match(r"^\+\+\+ b/(.+)$", line)
        name = header.group(1) if header else None
        if name is None:
            for prefix in ("*** Update File:", "*** Add File:"):
                if line.startswith(prefix):
                    name = line[len(prefix):].strip()
                    break
        if name is not None:
            flush()
            path, body = name, []
        elif path is not None:
            body.append(line)
    flush()
    return targets


def _read_file(path, cwd) -> str | None:
    import os
    full = path if os.path.isabs(path) else os.path.join(cwd or "", path)
    try:
        with open(full, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def _apply_hunks(contents, body) -> str | None:
    """Apply unified-diff hunks to the file contents. Returns the proposed
    text, or None when the hunks do not match the file on disk."""
    import re
    lines = contents.splitlines()
    out = []
    pos = 0
    in_hunk = False
    for line in body:
        hunk = re.match(r"^@@ -(\d+)(?:,\d+)? \+\d+(?:,\d+)? @@", line)
        if hunk:
            start = int(hunk.group(1)) - 1
            if start > len(lines):
                return None
            out.extend(lines[pos:start])
            pos = start
            in_hunk = True
            continue
        if not in_hunk:
            continue
        if line.startswith("+"):
            out.append(line[1:])
        elif line.startswith(("-", " ")):
            # Context and removed lines must match the file on disk.
            if pos >= len(lines) or lines[pos] != line[1:]:
                return None
            pos += 1
            if line.startswith(" "):
                out.append(lines[pos - 1])
        elif line.startswith("\\"):
            continue  # "\ No newline at end of file"
    out.extend(lines[pos:])
    return "\n".join(out)


def build_targets(tool_name, tool_input, cwd) -> list[tuple[str, str, str | None]]:
    """Return [(path, proposed text, baseline text)] per target. The baseline
    is None when the proposed text is the whole footprint (write, or patch
    hunks that do not match the file on disk)."""
    if tool_name == "apply_patch":
        targets = []
        for path, body in parse_patch_targets(tool_input.get("patch") or ""):
            contents = _read_file(path, cwd)
            if contents is not None:
                proposed = _apply_hunks(contents, body)
                if proposed is not None:
                    targets.append((path, proposed, contents))
                    continue
            # New file or hunks that do not match: lint the added lines only.
            added = [l[1:] for l in body if l.startswith("+") and not l.startswith("+++")]
            targets.append((path, "\n".join(added), None))
        return targets

    path = extract_path(tool_name, tool_input)
    if not path:
        return []
    new = (
        tool_input.get("content")
        or tool_input.get("new_string")
        or tool_input.get("new_text")
        or ""
    )
    if tool_name == "write":
        return [(path, new, None)]
    old = tool_input.get("old_string") or tool_input.get("old_text") or ""
    contents = _read_file(path, cwd)
    if old and contents is not None and old in contents:
        return [(path, contents.replace(old, new, 1), contents)]
    # File missing or old text not found: fall back to the snippet alone.
    return [(path, new, None)]


def deny(reason) -> int:
    """Exit 2 blocks the call; stderr is the reason the model reads."""
    print(reason, file=sys.stderr)
    return 2


def note(text) -> int:
    """Exit 0 with a JSON note the model reads alongside the result."""
    print(json.dumps({
        "hookSpecificOutput": {
            "hookEventName": "PreToolUse",
            "additionalContext": text,
        }
    }))
    return 0


def _finding_key(v) -> tuple:
    # Rule + matched text only: a synonym finding's message names the keeper
    # word, which an edit can rephrase without touching the flagged occurrence.
    return (v.get("rule"), v.get("match"))


def _hard_counts(text, linter) -> Counter:
    """Hard-finding keys of a lint run on text, as a Counter."""
    import subprocess
    proc = subprocess.run([sys.executable, linter, "--json"], input=text,
                          capture_output=True, text=True, timeout=20, check=False)
    if proc.returncode == 0:
        return Counter()
    try:
        violations = json.loads(proc.stdout).get("violations", [])
    except (json.JSONDecodeError, ValueError):
        return Counter()
    return Counter(_finding_key(v) for v in violations
                   if v.get("level") == "advisory-free")


def _load_config(cfg_path) -> dict:
    try:
        with open(cfg_path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def _ignored(path, cwd, globs) -> bool:
    import fnmatch
    import posixpath
    p = posixpath.normpath(path.replace("\\", "/"))
    if cwd:
        c = posixpath.normpath(cwd.replace("\\", "/"))
        if p.startswith(c + "/"):
            p = p[len(c) + 1:]
    return any(fnmatch.fnmatchcase(p, g) for g in globs)


def main() -> int:
    try:
        payload = json.load(sys.stdin)
    except (json.JSONDecodeError, ValueError):
        return 0

    tool_name = str(payload.get("tool_name", "")).lower()
    if tool_name not in WRITE_TOOLS:
        return 0

    tool_input = payload.get("tool_input") or {}
    targets = build_targets(tool_name, tool_input, payload.get("cwd", ""))
    if not any(p.lower().endswith(".md") for p, _, _ in targets):
        return 0

    # Markdown path only: load the heavier modules here, never for other files.
    import os
    import subprocess

    cfg = _load_config(os.path.join(os.path.dirname(os.path.abspath(__file__)), "ste-ignore.json"))
    ignore = cfg.get("ignore", [])
    cwd = payload.get("cwd", "")
    linter = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ste-lint.py")
    if not os.path.isfile(linter):
        return note(
            f"ste-md-guard: {linter} is missing, so the markdown edit was not linted."
        )

    for path, text, baseline in targets:
        if not path.lower().endswith(".md"):
            continue
        if _ignored(path, cwd, ignore):
            continue
        if not text.strip():
            continue
        try:
            proc = subprocess.run(
                [sys.executable, linter, "--json"],
                input=text,
                capture_output=True,
                text=True,
                timeout=20,
                check=False,
            )
        except OSError as exc:
            return note(f"ste-md-guard: could not run ste-lint.py ({exc}).")

        if proc.returncode == 0:
            continue
        try:
            violations = json.loads(proc.stdout).get("violations", [])
        except (json.JSONDecodeError, ValueError):
            return deny(
                f"ste-lint.py rejected this markdown change in {path} "
                f"(ASD-STE100 rules):\n{(proc.stdout or proc.stderr).strip()}"
            )
        hard = [v for v in violations if v.get("level") == "advisory-free"]
        if baseline is not None:
            # A finding's reported line can sit outside the changed lines
            # (a long sentence's start line, a list item's end line), so
            # compare the whole finding sets instead of trusting lines:
            # pre-existing findings stay exempt, new ones still count.
            try:
                before = _hard_counts(baseline, linter)
            except OSError as exc:
                return note(f"ste-md-guard: could not run ste-lint.py ({exc}).")
            kept = []
            for v in hard:
                key = _finding_key(v)
                if before[key]:
                    before[key] -= 1  # already present in the original document
                else:
                    kept.append(v)
            hard = kept
        if hard:
            listing = "\n".join(
                f"line {v.get('line')}: {v.get('rule')}: {v.get('message')}"
                for v in hard
            )
            return deny(
                f"ste-lint.py rejected this markdown change in {path} "
                f"(ASD-STE100 rules):\n{listing}"
            )
    return 0


if __name__ == "__main__":
    sys.exit(main())