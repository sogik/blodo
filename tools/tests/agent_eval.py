#!/usr/bin/env python3
"""Reproduce two Blood 0.0.25 diagnostics in disposable projects."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


VERSION = "0.0.25"
CASES = (
    (
        "dot_call",
        "pub fn measure(text: str) -> u64 { text.size() }\n",
        "pub fn measure(text: str) -> u64 { text.len() }\n",
    ),
    (
        "view_escapes",
        "pub fn first(items: Vec<str>) -> str { items[0] }\n",
        "pub fn first(items: Vec<str>) -> str { items[0].clone() }\n",
    ),
)


def check_fixture(blood, project, source, expected):
    app = project / "app"
    app.mkdir(parents=True)
    (project / "workspace.blood").write_text(
        f'Workspace {{ members: ["app"], toolchain: "{VERSION}" }}\n',
        encoding="utf-8",
    )
    (app / "package.blood").write_text('Package { name: "fixture" }\n', encoding="utf-8")
    (app / "main.blood").write_text(source, encoding="utf-8")

    version = subprocess.run(
        [blood, "--version"], cwd=project, capture_output=True, text=True, check=True
    ).stdout.strip()
    if version.split()[:2] != ["blood", VERSION]:
        raise ValueError(f"{project.name}: expected Blood {VERSION}, got {version!r}")

    check = subprocess.run(
        [blood, "--db", str(project / "store"), "--format=json", "check"],
        cwd=project,
        env={**os.environ, "BLOOD_DAEMON": "0"},
        capture_output=True,
        text=True,
    )
    try:
        report = json.loads(check.stdout)
    except json.JSONDecodeError as error:
        detail = (check.stderr or check.stdout).strip()
        raise ValueError(
            f"{project.name}: no check report (exit {check.returncode})\n{detail}"
        ) from error

    diagnostics = report.get("diagnostics", [])
    headings = [message.splitlines()[0] for message in diagnostics]
    codes = [
        match.group(1)
        if (match := re.match(r"^\[\w+\] rejected (\w+):", heading))
        else heading
        for heading in headings
    ]
    wanted = (1, False, [expected]) if expected else (0, True, [])
    if report.get("stage") != "check" or (check.returncode, report.get("ok"), codes) != wanted:
        raise ValueError(
            f"{project.name}: expected {expected or 'a clean check'}, "
            f"got exit {check.returncode}, ok={report.get('ok')}, diagnostics={headings}"
        )
    result = headings[0] if expected else "check passed"
    print(f"{project.name}: exit {check.returncode}, {result}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blood", default="blood", help="Blood executable (default: blood on PATH)")
    args = parser.parse_args()
    executable = shutil.which(args.blood)
    if executable is None:
        parser.error(f"Blood executable not found: {args.blood}")
    blood = str(Path(executable).absolute())

    try:
        with tempfile.TemporaryDirectory(prefix="explorer-agent-eval-") as scratch:
            for code, bad, good in CASES:
                check_fixture(blood, Path(scratch) / f"{code}-bad", bad, code)
                check_fixture(blood, Path(scratch) / f"{code}-good", good, None)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
