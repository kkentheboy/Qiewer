#!/usr/bin/env python3
"""Apply reviewed source deltas and independently replay final full-index patch.
Test-only; preserve original attachment, no deploy, no system integration.
"""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys
import tempfile


def git(*args, env=None):
    return subprocess.check_output(["git", *args], env=env)


def require(condition, why):
    if not condition:
        raise RuntimeError(why)


def apply(audit):
    paths = ("validation/ui-v21-review-fixes.patch",
             "validation/ui-v21-review-input.patch",
             "validation/ui-v21-review-callbacks.patch",
             "validation/ui-v21-review-menus.patch",
             "validation/ui-v21-review-regression.patch")
    # Use committed bytes; the badge reversal has intentional CRLF postimages.
    for name in paths:
        patch = audit / Path(name).name
        patch.write_bytes(git("cat-file", "blob", "HEAD:" + name))
        git("apply", "--cached", "--check", "--verbose", "--", str(patch))
        git("apply", "--cached", "--verbose", "--", str(patch))
    git("checkout-index", "-a", "-f")
    require(git("rev-parse", ":src/thumbnail_badge.h") ==
            git("rev-parse", "HEAD:src/thumbnail_badge.h"),
            "Explorer baked badge must be byte-identical to baseline")
    changed = git("diff", "--cached", "--name-only").decode("utf-8").splitlines()
    require(not any(p.startswith("external/PsdQuickEdit/") for p in changed),
            "unexpected PSD-specific source change")
    require(not git("diff", "--name-only").strip(), "candidate has unstaged changes")
    print("UI_V21_REVIEW_SOURCE_DELTA=APPLIED", flush=True)


def verify(audit):
    patch = audit / "ui-v21-corrected.patch"
    expected = git("write-tree").decode("ascii").strip()
    with tempfile.TemporaryDirectory(prefix="review-index-", dir=audit) as directory:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(directory) / "index"))
        git("read-tree", "HEAD", env=env)
        git("apply", "--cached", "--check", "--", str(patch), env=env)
        git("apply", "--cached", "--", str(patch), env=env)
        actual = git("write-tree", env=env).decode("ascii").strip()
    result = {
        "review_tree_pass": actual == expected,
        "candidate_tree": expected,
        "replayed_tree": actual,
        "final_patch_sha256": hashlib.sha256(patch.read_bytes()).hexdigest(),
        "changed_paths": git("diff", "--cached", "--name-only").decode("utf-8").splitlines(),
    }
    (audit / "ui-v21-review-roundtrip.json").write_text(
        json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    require(actual == expected, "final full-index patch roundtrip mismatch")
    print("UI_V21_REVIEW_TREE_PASS=True", flush=True)


if __name__ == "__main__":
    require(len(sys.argv) == 3 and sys.argv[1] in ("apply", "verify"),
            "usage: apply_ui_v21_review_fixes.py apply|verify AUDIT_DIR")
    directory = Path(sys.argv[2]).resolve()
    require(directory.is_dir(), "existing audit directory required")
    (apply if sys.argv[1] == "apply" else verify)(directory)
