#!/usr/bin/env python3
"""PreToolUse hook: lint markdown edits with ste-lint.py before they land.

Reads the hook payload from stdin (JSON). Non-markdown targets exit at once so
ordinary writes are not delayed; heavy modules load only on the markdown path.
Hard violations deny the tool call: exit 2 blocks, and stderr carries the reason.
"""
import json
import sys

WRITE_TOOLS = {"edit", "write", "apply_patch", "replace"}


def extract_path(tool_name, tool_input):
    path = tool_input.get("file_path") or tool_input.get("path") or ""
    if path:
        return path
    if tool_name == "apply_patch":
        import re
        # The target lives in the patch header, not in a dedicated field.
        patch = tool_input.get("patch") or ""
        for line in patch.splitlines():
            match = re.match(r"^\+\+\+ b/(.+)$", line)
            if match:
                return match.group(1)
            for prefix in ("*** Update File:", "*** Add File:"):
                if line.startswith(prefix):
                    return line[len(prefix):].strip()
    return ""


def extract_patch_text(patch):
    """Keep only the added lines of a unified diff or Codex-style patch."""
    added = []
    for line in patch.splitlines():
        if line.startswith("+") and not line.startswith("+++"):
            added.append(line[1:])
    return "\n".join(added)


def extract_text(tool_name, tool_input):
    if tool_name == "apply_patch":
        return extract_patch_text(tool_input.get("patch") or "")
    # write carries the whole file in "content"; edit and replace carry only
    # the replacement snippet, so lint the snippet on its own.
    return (
        tool_input.get("content")
        or tool_input.get("new_string")
        or tool_input.get("new_text")
        or ""
    )


def deny(reason):
    """Exit 2 blocks the call; stderr is the reason the model reads."""
    print(reason, file=sys.stderr)
    return 2


def note(text):
    """Exit 0 with a JSON note the model reads alongside the result."""
    print(json.dumps({
        "hookSpecificOutput": {
            "hookEventName": "PreToolUse",
            "additionalContext": text,
        }
    }))
    return 0


def _load_config(cfg_path):
    try:
        with open(cfg_path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def _ignored(path, cwd, globs):
    import fnmatch
    p = path.replace("\\", "/")
    if cwd:
        c = cwd.replace("\\", "/").rstrip("/")
        if p.startswith(c + "/"):
            p = p[len(c) + 1:]
    return any(fnmatch.fnmatchcase(p, g) for g in globs)


def main():
    try:
        payload = json.load(sys.stdin)
    except (json.JSONDecodeError, ValueError):
        return 0

    tool_name = str(payload.get("tool_name", "")).lower()
    if tool_name not in WRITE_TOOLS:
        return 0

    tool_input = payload.get("tool_input") or {}
    path = extract_path(tool_name, tool_input)
    if not path.lower().endswith(".md"):
        return 0

    # Markdown path only: load the heavier modules here, never for other files.
    import os
    import subprocess

    cfg = _load_config(os.path.join(os.path.dirname(os.path.abspath(__file__)), "ste-ignore.json"))
    if _ignored(path, payload.get("cwd", ""), cfg.get("ignore", [])):
        return 0

    text = extract_text(tool_name, tool_input)
    if not text.strip():
        return 0

    linter = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ste-lint.py")
    if not os.path.isfile(linter):
        return note(
            f"ste-md-guard: {linter} is missing, so the markdown edit was not linted."
        )

    try:
        proc = subprocess.run(
            [sys.executable, linter],
            input=text,
            capture_output=True,
            text=True,
            timeout=20,
        )
    except OSError as exc:
        return note(f"ste-md-guard: could not run ste-lint.py ({exc}).")

    if proc.returncode == 0:
        return 0

    findings = (proc.stdout or proc.stderr).strip()
    return deny(
        f"ste-lint.py rejected this markdown change (ASD-STE100 rules):\n{findings}"
    )


if __name__ == "__main__":
    sys.exit(main())