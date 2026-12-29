"""Compare all open ARM64 cases with the SUnit results from three VMs."""

import argparse
from collections import Counter, defaultdict
import csv
from pathlib import Path
import sys


VMS = {"ours": "ARM64", "cog": "Cog", "x86": "x86_64"}
FIELDS = ["Row", "Project", "Class", "Test", "OriginalNonpasses",
          "OriginalFailures", "OriginalErrors", "OriginalSkips", *VMS.values()]


def read_results(prefix):
    """Reject a partial run even if it includes all the requested selectors."""
    log = Path(f"{prefix}_test_results.txt").read_text(encoding="utf-8")
    if "=== BATCH COMPLETE ===" not in log or not Path(f"{prefix}_run_completed.txt").is_file():
        raise ValueError(f"Incomplete run for {prefix}")
    tests = defaultdict(Counter)
    with Path(f"{prefix}_test_detail.txt").open(encoding="utf-8") as file:
        for _, cls, selector, status, *_ in csv.reader(file, delimiter="\t"):
            tests[cls, selector][status] += 1
    return tests


def read_openai(directory):
    from openai_live import TESTS

    expected = {(cls, name) for cls, names in TESTS.items() for name in names}
    results = {}
    for vm in VMS:
        tests = read_results(directory / vm / "live")
        if tests.keys() != expected or any(sum(counts.values()) != 1 for counts in tests.values()):
            raise ValueError(f"Expected the five OpenAI tests exactly once on {vm}")
        results[vm] = tests
    return results


def compare(rows, directory, openai=None):
    cache = {}
    live = read_openai(openai) if openai is not None else {}
    used = set()
    for row in rows:
        counts = [int(row["ours_" + key]) for key in ("FAIL", "ERROR", "SKIP")]
        if not sum(counts):
            continue
        project = row["Project"]
        key = row["Class"], row["Test"]
        output = [row["Row"], project, *key, sum(counts), *counts]
        expected = sum(counts) + int(row["ours_PASS"])
        rerun = (live and project == "kasperosterbye-pharoaiactions"
                 and row["Row"] == "176" and key in live["ours"])
        if rerun:
            if expected != 1 or key in used:
                raise ValueError(f"Ambiguous OpenAI case {key}")
            used.add(key)
        for vm in VMS:
            prefix = directory / f"{project}.{vm}"
            if prefix not in cache:
                cache[prefix] = read_results(prefix)
            statuses = cache[prefix].get(key, {})
            # A selector can include both passing and failing parameters.
            if sum(statuses.values()) != expected:
                raise ValueError(f"{prefix} {key} needs {expected} results, found {sum(statuses.values())}")
            if len(statuses) != 1:
                raise ValueError(f"{prefix} {key} has mixed results {dict(statuses)}. Check the parameters.")
            output.append(next(iter(live[vm][key] if rerun else statuses)))
        yield output
    if live and used != live["ours"].keys():
        raise ValueError("The baseline lacks one or more OpenAI cases")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("results", type=Path, help="The res directory from the package runner")
    parser.add_argument("--openai", type=Path, help="Directory with live runs for ours, cog and x86")
    args = parser.parse_args()
    with args.baseline.open(encoding="utf-8") as file:
        rows = list(compare(csv.DictReader(file, delimiter="\t"), args.results, args.openai))
    if not rows:
        parser.error("No open ARM64 cases in the input")
    writer = csv.writer(sys.stdout, delimiter="\t", lineterminator="\n")
    writer.writerow(FIELDS)
    writer.writerows(rows)
    for index, name in enumerate(VMS.values(), start=8):
        counts = Counter()
        for row in rows:
            counts[row[index]] += row[4]
        print(name, dict(counts), file=sys.stderr)
    return int(any(row[8:] != ["PASS"] * len(VMS) for row in rows))


if __name__ == "__main__":
    sys.exit(main())
