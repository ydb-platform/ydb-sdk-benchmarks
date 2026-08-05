#!/usr/bin/env python3
"""Run SDK comparisons and render their Typst reports."""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parent.parent
SAFE_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*")


class Sdk(NamedTuple):
    language: str
    name: str
    build_recipe: str
    binary: str


SDKS = (
    Sdk("rust", "Rust", "rust-build", "rust/target/release/ydb-sdk-compare-rust"),
    Sdk("cpp", "C++", "cpp-build", "cpp/build/native/ydb-sdk-compare"),
)


class BenchError(Exception):
    pass


def sdk_order(repetition: int, sdks: tuple[Sdk, ...] = SDKS) -> tuple[Sdk, ...]:
    first = (repetition - 1) % len(sdks)
    return sdks[first:] + sdks[:first]


def compare(scenario: Path, repeat: int) -> Path:
    scenario = scenario.resolve(strict=True)
    scenario_name = scenario.stem
    if not SAFE_NAME.fullmatch(scenario_name):
        raise BenchError(f"invalid scenario filename: {scenario_name}")

    run_id = datetime.now(timezone.utc).strftime(f"%Y%m%dT%H%M%SZ-{os.getpid()}")
    scenario_dir = ROOT / "results" / scenario_name
    incomplete_dir = ROOT / "results" / "incomplete" / scenario_name
    run_dir = incomplete_dir / run_id
    run_dir.mkdir(parents=True)
    print(f"Artifacts: {run_dir}", file=sys.stderr)

    collect(scenario, repeat, run_dir)
    report_name = report(run_dir).name

    scenario_dir.mkdir(parents=True, exist_ok=True)
    final_dir = scenario_dir / run_id
    run_dir.replace(final_dir)
    remove_if_empty(incomplete_dir)
    remove_if_empty(incomplete_dir.parent)
    replace_symlink(scenario_dir / "latest", run_id)
    return final_dir / report_name


def collect(scenario: Path, repeat: int, run_dir: Path) -> None:
    raw_dir = run_dir / "raw"
    logs_dir = run_dir / "logs"
    archived_scenario = run_dir / "scenario.json"
    raw_dir.mkdir()
    logs_dir.mkdir()
    shutil.copy2(scenario, archived_scenario)

    for sdk in SDKS:
        print(f"Building {sdk.name} benchmark", file=sys.stderr)
        subprocess.run(["just", sdk.build_recipe], cwd=ROOT, check=True)

    expected_scenario = read_json(archived_scenario)
    for repetition in range(1, repeat + 1):
        for sdk in sdk_order(repetition):
            run_once(
                sdk,
                archived_scenario,
                expected_scenario,
                repetition,
                repeat,
                raw_dir,
                logs_dir,
            )


def remove_if_empty(path: Path) -> None:
    try:
        path.rmdir()
    except OSError:
        pass


def replace_symlink(link: Path, target: str) -> None:
    staged_link = link.with_name(f".{link.name}.{os.getpid()}")
    staged_link.unlink(missing_ok=True)
    staged_link.symlink_to(target)
    os.replace(staged_link, link)


def run_once(
    sdk: Sdk,
    scenario: Path,
    expected_scenario: object,
    repetition: int,
    repeat: int,
    raw_dir: Path,
    logs_dir: Path,
) -> None:
    stem = f"{sdk.language}-{repetition:03d}"
    stdout_path = logs_dir / f"{stem}.stdout.log"
    stderr_path = logs_dir / f"{stem}.stderr.log"
    print(f"{sdk.name} run {repetition}/{repeat}", file=sys.stderr)
    with stdout_path.open("w") as stdout, stderr_path.open("w") as stderr:
        completed = subprocess.run(
            ["bash", "scripts/run-benchmark", scenario, ROOT / sdk.binary],
            cwd=ROOT,
            stdout=stdout,
            stderr=stderr,
        )
    if completed.returncode:
        raise BenchError(
            f"{sdk.language} run {repetition} failed; diagnostics: {stderr_path}"
        )
    validate_result(stdout_path, sdk.language, expected_scenario)
    stdout_path.replace(raw_dir / f"{stem}.json")


def validate_result(path: Path, language: str, scenario: object) -> None:
    result = read_json(path)
    if not isinstance(result, dict):
        raise BenchError(f"{path}: result must be a JSON object")
    if result.get("scenario") != scenario:
        raise BenchError(f"{path}: emitted scenario differs from input")
    implementation = result.get("implementation")
    if not isinstance(implementation, dict):
        raise BenchError(f"{path}: implementation must be a JSON object")
    if implementation.get("language") != language:
        raise BenchError(f"{path}: expected implementation language {language}")
    if not isinstance(implementation.get("build_profile"), str):
        raise BenchError(f"{path}: missing implementation build profile")
    if not isinstance(result.get("metrics"), dict):
        raise BenchError(f"{path}: missing metrics object")


def report(run_dir: Path) -> Path:
    run_dir = run_dir.resolve(strict=True)
    try:
        run_dir.relative_to(ROOT)
    except ValueError as error:
        raise BenchError(f"comparison directory must be inside the repository: {run_dir}") from error
    result_paths = sorted((run_dir / "raw").glob("*.json"))
    if not result_paths:
        raise BenchError(f"no result JSON files found in {run_dir / 'raw'}")
    results = [read_json(path) for path in result_paths]
    scenario_name = report_scenario_name(results[0])

    with tempfile.TemporaryDirectory(prefix=".report.", dir=run_dir) as temporary:
        temporary = Path(temporary)
        data_path = temporary / "data.json"
        staged_report = temporary / "report.pdf"
        data_path.write_text(
            json.dumps(
                {
                    "generated_at": datetime.now(timezone.utc).strftime(
                        "%Y-%m-%dT%H:%M:%SZ"
                    ),
                    "run_id": run_dir.name,
                    "results": results,
                }
            )
        )
        typst_path = "/" + data_path.relative_to(ROOT).as_posix()
        subprocess.run(
            [
                "typst",
                "compile",
                "--root",
                ROOT,
                "--input",
                f"data={typst_path}",
                ROOT / "report/report.typ",
                staged_report,
            ],
            check=True,
        )
        report_path = run_dir / f"{scenario_name}.pdf"
        (run_dir / "report-data.json").unlink(missing_ok=True)
        os.replace(staged_report, report_path)
        legacy_report = run_dir / "report.pdf"
        if legacy_report != report_path:
            legacy_report.unlink(missing_ok=True)
    return report_path


def report_scenario_name(result: object) -> str:
    if not isinstance(result, dict) or not isinstance(result.get("scenario"), dict):
        raise BenchError("report result must contain a scenario object")
    name = result["scenario"].get("name")
    if not isinstance(name, str) or not SAFE_NAME.fullmatch(name):
        raise BenchError(f"invalid report scenario name: {name!r}")
    return name


def read_json(path: Path) -> object:
    with path.open() as source:
        return json.load(source)


def main() -> int:
    try:
        arguments = sys.argv[1:]
        if len(arguments) == 3 and arguments[0] == "compare":
            repeat = int(arguments[2])
            if repeat <= 0:
                raise BenchError("repeat must be a positive integer")
            output = compare(Path(arguments[1]), repeat)
        elif len(arguments) == 2 and arguments[0] == "report":
            output = report(Path(arguments[1]))
        else:
            raise BenchError(
                "usage: benchctl.py compare SCENARIO REPEAT | report RUN_DIR"
            )
    except (BenchError, OSError, ValueError, json.JSONDecodeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    print(output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
