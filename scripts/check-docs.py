#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Mechanical documentation checks for proven_c_lib."""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
# The operating docs are the maintainers' and live in the internal `ops/` directory, which the
# public repository does not carry; a clean public clone has none, and then these checks are
# skipped rather than failed. Paths below are relative to that directory.
PRIVATE = ROOT / "ops"
# Tracked here, never published: the internal directory and the agents' own files.
INTERNAL_PREFIXES = ("ops/", ".agents/")
INTERNAL_FILES = {"AGENTS.md", "CLAUDE.md", "public.manifest", ".gitignore.public"}


def is_internal(rel: str) -> bool:
    return rel.startswith(INTERNAL_PREFIXES) or rel in INTERNAL_FILES

# Paths that belong to the private sibling and must never be tracked here again: design RFCs,
# benchmark records and measurement programs, the backlog, process docs and maintainer scripts.
PRIVATE_ONLY = [
    r"^docs/RFC-", r"^docs/rfc", r"^docs/b0\d\d-", r"^docs/benchmarks?/", r"^docs/BACKLOG\.md$",
    r"^docs/REPORT\.md$", r"^docs/case-study", r"^docs/TESTING\.md$", r"^docs/DOCUMENTING\.md$",
    r"^docs/operations/", r"^docs/tests/", r"^docs/primitives-benchmark\.md$", r"^docs/checks/",
    r"^docs/reviews/", r"^CHECKLIST\.md$", r"^GEMINI\.md$", r"^scripts/win11kd-", r"^scripts/build-b0",
    r"^scripts/build-rfc-",
]

REQUIRED = [
    "operations/README.md",
    "tests/README.md",
    "tests/test-index.md",
    "tests/cases/T001-project-operations.md",
    "tests/cases/T002-operating-file-roles.md",
    "scripts/project-check.sh",
]

REQUIRED_TEXT = {
    "operations/README.md": [
        "`SPEC.md` as the local current behavior, architecture, and layout contract",
        "`REQUIREMENTS.md`, when present, as the local current accepted requirements",
        "`docs/tests/test-index.md` as a compact process/TDD catalog",
        "`BACKLOGS.md` is the single compact queue",
        "`CONTEXT.md` (`## Resume Packet`) is the resume state",
    ],
    "tests/test-index.md": [
        "docs/tests/cases/T001-project-operations.md",
        "docs/tests/cases/T002-operating-file-roles.md",
    ],
}


def fail(message: str) -> None:
    print(f"check-docs: FAIL: {message}", file=sys.stderr)
    sys.exit(1)


LINK_THEN_PAREN = re.compile(r"\]\([^()\s]*\)\(")


def link_then_paren(text: str) -> int | None:
    """The line of a Markdown link followed directly by `(`, outside code; None when there is none.

    `[Chapter 14](manual-14-tls.md)(section 3)` reads as a link and a remark, and the site's
    converter takes the second parenthesis for part of the first: the build of the Korean
    edition stopped on one at a release. A space between the two is all it takes.
    """
    fenced = False
    for number, line in enumerate(text.splitlines(), 1):
        if line.lstrip().startswith("```"):
            fenced = not fenced
            continue
        if fenced:
            continue
        if LINK_THEN_PAREN.search(re.sub(r"`[^`]*`", "``", line)):
            return number
    return None


def candidate_files() -> list[Path]:
    out = subprocess.check_output(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard"],
        cwd=ROOT,
        text=True,
    )
    return [ROOT / line for line in out.splitlines() if line and not is_internal(line)]


def check_chapters_listed() -> None:
    """Every chapter is named where the build and the site keep a list of them.

    Chapter 18 was in none of the site's three lists, and the release stopped on its links an hour
    and a half after the commit.
    """
    for name in sorted(p.stem for p in (ROOT / "manual").glob("manual-*.md")):
        for rel, want in (("scripts/site_pages.py", 3), ("scripts/build-site.sh", 1), ("nob.c", 1)):
            if rel == "nob.c" and not re.match(r"manual-\d", name):
                continue                       # nob compiles the numbered chapters' blocks
            path = ROOT / rel
            if path.exists() and len(re.findall(re.escape(name) + r"\b", path.read_text(encoding="utf-8"))) < want:
                fail(f"{rel} does not list {name}" + (f" {want} times (two titles and the order)" if want > 1 else ""))


LINK_RE = re.compile(r"\[[^\]]*\]\(([^)]+)\)")


def check_public_links() -> None:
    """Every relative Markdown link in published docs must resolve outside internal paths."""
    docs: list[Path] = []
    for name in ("README.md", "README.ko.md", "TEST.md", "CHANGELOG.md"):
        p = ROOT / name
        if p.exists():
            docs.append(p)
    docs_dir = ROOT / "docs"
    if docs_dir.exists():
        docs.extend(sorted(docs_dir.rglob("*.md")))

    for md in docs:
        text = md.read_text(encoding="utf-8", errors="ignore")
        fenced = False
        for lineno, line in enumerate(text.splitlines(), 1):
            if line.lstrip().startswith("```"):
                fenced = not fenced
                continue
            if fenced:
                continue
            for raw in LINK_RE.findall(re.sub(r"`[^`]*`", "``", line)):
                target = raw.strip().split()[0]
                if target.startswith(("http://", "https://", "mailto:", "#")):
                    continue
                path_part = target.split("#", 1)[0]
                if not path_part:
                    continue
                resolved = (md.parent / path_part).resolve()
                try:
                    rel = resolved.relative_to(ROOT.resolve()).as_posix()
                except ValueError:
                    fail(f"{md.relative_to(ROOT)}:{lineno}: relative link escapes repo root: {target}")
                if is_internal(rel):
                    fail(f"{md.relative_to(ROOT)}:{lineno}: relative link points into internal path {rel}")
                if not resolved.exists():
                    fail(f"{md.relative_to(ROOT)}:{lineno}: broken relative link: {target}")


def check_readme_libraries() -> None:
    """README.md and README.ko.md must list every library with its exact public header count."""
    libs: list[tuple[str, str, int]] = []
    base_dir = ROOT / "include" / "proven"
    if (ROOT / "include" / "proven.h").exists() and base_dir.is_dir():
        libs.append(("proven_base", "proven.h", len(list(base_dir.glob("*.h")))))
    for child in sorted(ROOT.iterdir()):
        if not child.is_dir() or child.name.startswith(".") or child.name in {"ops", "build", "dist", "include", "src", "platform", "tests", "docs", "scripts"}:
            continue
        umbrella = f"proven_{child.name}.h"
        inc_dir = child / "include"
        if (inc_dir / umbrella).exists() and (inc_dir / "proven").is_dir():
            count = len(list((inc_dir / "proven").glob("*.h")))
            libs.append((f"proven_{child.name}", umbrella, count))

    for readme_name in ("README.md", "README.ko.md"):
        readme_path = ROOT / readme_name
        if not readme_path.exists():
            continue
        text = readme_path.read_text(encoding="utf-8", errors="ignore")
        for lib_name, umbrella, count in libs:
            pat = rf"\|\s*\*\*{re.escape(lib_name)}\*\*\s*\|[^|]*\|\s*{count}\s*\+\s*`{re.escape(umbrella)}`\s*\|"
            if not re.search(pat, text):
                fail(f"{readme_name}: missing or stale library row for {lib_name} ({count} + `{umbrella}`)")


def main() -> None:
    check_chapters_listed()
    check_public_links()
    check_readme_libraries()
    tracked = subprocess.check_output(["git", "ls-files"], cwd=ROOT, text=True).splitlines()
    for rel in tracked:
        if is_internal(rel):
            continue
        for pattern in PRIVATE_ONLY:
            if re.search(pattern, rel):
                fail(f"{rel} belongs in {PRIVATE.name}/, not in the public tree")

    have_private_docs = (PRIVATE / "operations/README.md").exists()
    if not have_private_docs:
        print(f"check-docs: note: no {PRIVATE.name}/ here (a public clone); skipping its checks")
    else:
        for rel in REQUIRED:
            if not (PRIVATE / rel).exists():
                fail(f"missing {PRIVATE.name}/{rel}")

    for rel, snippets in REQUIRED_TEXT.items():
        path = PRIVATE / rel
        if not path.exists():
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")
        for snippet in snippets:
            if snippet not in text:
                fail(f"missing required guidance in {rel}: {snippet}")

    private_pattern = re.compile(
        r"(/op" + r"t/data(?:/|$)|/m" + r"nt(?:/|$)|"
        r"/ho" + r"me(?:/|$)|/Us" + r"ers/hermes(?:/|$)|"
        r"github-personal-access-" + r"token|ssh -" + r"i|"
        r"BEGIN\s+[A-Z0-9\s]*PRI" + r"VATE\s+KEY)"
    )
    for path in candidate_files():
        if path.suffix.lower() not in {".c", ".h", ".s", ".md", ".txt", ".py", ".sh"}:
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")
        if private_pattern.search(text):
            fail(f"private path or key-like pattern in {path.relative_to(ROOT)}")

    for path in candidate_files():
        if path.suffix.lower() != ".md" or not path.exists():
            continue
        line = link_then_paren(path.read_text(encoding="utf-8", errors="ignore"))
        if line is not None:
            fail(f"{path.relative_to(ROOT)}:{line}: a Markdown link followed directly by '(' - put a space between them")

    print("check-docs: ok")


if __name__ == "__main__":
    main()
