#!/usr/bin/env python3
"""Run a command and compare the CSV files it writes with reference results.

usage: check_reference.py REFERENCE_DIRECTORY [--rtol R] [--atol A] -- COMMAND...

Every file of the reference directory must be written by the command, with the
same name, into the working directory. Headers and row counts have to match;
values may differ by atol + rtol * |reference|.

With KYNEMA_DRIVER_UPDATE_REFERENCE=1 in the environment the results replace
the reference files instead; the directory is created if missing, and then
takes every CSV file that the command writes.
"""
import argparse
import csv
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys


def read(path):
    with path.open(newline="") as stream:
        rows = list(csv.reader(stream))
    if len(rows) < 2:
        raise ValueError(f"{path}: no results")
    values = [[float(value) for value in row] for row in rows[1:]]
    if any(len(row) != len(rows[0]) for row in values):
        raise ValueError(f"{path}: row length differs from the header")
    if not all(math.isfinite(value) for row in values for value in row):
        raise ValueError(f"{path}: nonfinite result")
    return rows[0], values


def compare(reference, result, rtol, atol):
    header, expected = read(reference)
    result_header, actual = read(result)
    if header != result_header:
        raise ValueError(f"{result}: header differs from {reference}")
    if len(actual) != len(expected):
        raise ValueError(
            f"{result}: expected {len(expected)} rows, got {len(actual)}")
    worst = 0.0
    for number, (gold, row) in enumerate(zip(expected, actual), start=2):
        for name, want, got in zip(header, gold, row):
            difference = abs(want - got)
            if difference > atol + rtol * abs(want):
                raise ValueError(
                    f"{result}: row {number}, {name}: expected {want!r}, "
                    f"got {got!r}")
            worst = max(worst, difference)
    return len(actual), worst


def main():
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--rtol", type=float, default=1e-8)
    parser.add_argument("--atol", type=float, default=1e-10)
    if "--" not in sys.argv:
        parser.error("no command after --")
    split = sys.argv.index("--")
    args = parser.parse_args(sys.argv[1:split])
    command = sys.argv[split + 1:]
    update = os.environ.get("KYNEMA_DRIVER_UPDATE_REFERENCE") == "1"

    before = {path: path.stat().st_mtime_ns for path in Path(".").glob("*.csv")}
    names = sorted(p.name for p in args.reference.glob("*.csv"))
    if not names and not update:
        sys.exit(f"No reference results in {args.reference}")
    for name in names:
        Path(name).unlink(missing_ok=True)
    subprocess.run(command, check=True)

    if update:
        args.reference.mkdir(parents=True, exist_ok=True)
        written = sorted(
            path for path in Path(".").glob("*.csv")
            if before.get(path) != path.stat().st_mtime_ns)
        for path in written:
            read(path)
            shutil.copyfile(path, args.reference / path.name)
        print(f"Saved {len(written)} reference files to {args.reference}")
        return
    for name in names:
        rows, worst = compare(
            args.reference / name, Path(name), args.rtol, args.atol)
        print(f"{name}: {rows} rows match the reference "
              f"(largest difference {worst:.3e})")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"FAILED: {error}")
