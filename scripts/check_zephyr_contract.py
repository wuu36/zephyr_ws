#!/usr/bin/env python3
# Copyright 2026 NXP
# SPDX-License-Identifier: Apache-2.0
"""Report direct S32K144 register access in Zephyr application sources.

The Zephyr contract in docs/zephyr-port-lessons-learned.md requires
applications/*/src to reach hardware through devicetree, drivers and
subsystem APIs instead of the SoC header and peripheral registers.  This
Phase 0 tool is a visibility check, not a build gate: it scans the C and
header files under applications/*/src and prints one line per finding:

    <path>:<line>: <matched token>

Reported tokens:

  * S32K144.h
  * IP_* peripheral instance macros (for example IP_PCC, IP_PORTA)
  * PCCn, PCR, SMC, SCB register names
  * __WFI and IRQ_CONNECT
  * register base addresses such as 0x40061000 (0x400xxxxx, including
    the 0x4006xxxx peripheral block)

Usage:

    python scripts/check_zephyr_contract.py
    python scripts/check_zephyr_contract.py --strict

Without --strict the script always exits 0 after listing warnings.  With
--strict it exits 1 when at least one finding is reported.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
APPLICATIONS_DIR = REPO_ROOT / "applications"

# Keep the order stable: it is the order findings are reported within a line.
PATTERNS = (
    ("S32K144.h", re.compile(r"S32K144\.h")),
    ("IP_ instance", re.compile(r"\bIP_[A-Za-z0-9_]+")),
    ("PCCn", re.compile(r"\bPCCn\b")),
    ("PCR", re.compile(r"\bPCR\b")),
    ("SMC", re.compile(r"\bSMC\b")),
    ("SCB", re.compile(r"\bSCB\b")),
    ("__WFI", re.compile(r"\b__WFI\b")),
    ("IRQ_CONNECT", re.compile(r"\bIRQ_CONNECT\b")),
    # Covers 0x400xxxxx, including the 0x4006xxxx peripheral block.
    ("register base address", re.compile(r"0x400[0-9A-Fa-f]{5}")),
)


def iter_source_files() -> list[Path]:
    """Return sorted .c/.h files below applications/*/src."""
    files: list[Path] = []
    if not APPLICATIONS_DIR.is_dir():
        return files

    for app_dir in sorted(APPLICATIONS_DIR.iterdir()):
        src_dir = app_dir / "src"
        if not src_dir.is_dir():
            continue
        files.extend(sorted(src_dir.rglob("*.c")))
        files.extend(sorted(src_dir.rglob("*.h")))

    return files


def scan_file(path: Path) -> list[tuple[int, str]]:
    """Return (line number, matched token) pairs for one file."""
    findings: list[tuple[int, str]] = []
    text = path.read_text(encoding="utf-8", errors="replace")

    for lineno, line in enumerate(text.splitlines(), start=1):
        seen: set[str] = set()
        for _, pattern in PATTERNS:
            for match in pattern.finditer(line):
                token = match.group(0)
                if token in seen:
                    continue
                seen.add(token)
                findings.append((lineno, token))

    return findings


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Report direct S32K144 register access in applications/*/src."
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="exit 1 when findings are reported (default: warnings only, exit 0)",
    )
    args = parser.parse_args()

    if not APPLICATIONS_DIR.is_dir():
        print(f"error: {APPLICATIONS_DIR} does not exist", file=sys.stderr)
        return 2

    total = 0
    files_with_findings = 0

    for path in iter_source_files():
        findings = scan_file(path)
        if not findings:
            continue

        files_with_findings += 1
        total += len(findings)
        rel_path = path.relative_to(REPO_ROOT).as_posix()
        for lineno, token in findings:
            print(f"{rel_path}:{lineno}: {token}")

    if total:
        print(
            f"\n{total} Zephyr contract warning(s) in "
            f"{files_with_findings} file(s)."
        )
        if args.strict:
            return 1
    else:
        print("No Zephyr contract warnings.")

    return 0


if __name__ == "__main__":
    sys.exit(main())
