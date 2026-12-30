# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only PR check. Run trusted code, never execute files from an artifact.

python3 resume.py pr.json runs.json [host/b2s-check.json arm/b2s-check.json]
Use fresh GitHub REST pulls/N and actions/runs?event=pull_request&head_sha=HEAD
responses for this repository (complete collection). Supply the two summary
JSONs from the latest attempts. Exit 0 means inspect artifacts next, never
merge authorization, binary integrity, RELEASE or hardware acceptance.
"""
import json
import re
import sys
from pathlib import Path

REPO = "VomBut/Burn2Slot-Enhanced"
WORKFLOWS = {"host": ".github/workflows/host-tests.yml",
             "arm": ".github/workflows/arm-build.yml"}


def check(pr, page, summaries):
    if (pr["state"] != "open" or pr["base"]["repo"]["full_name"] != REPO
            or pr["base"]["ref"] != "master" or pr["mergeable"] is not True):
        return "CHECK_PR"
    head, base, tested = pr["head"]["sha"], pr["base"]["sha"], pr["merge_commit_sha"]
    if not all(re.fullmatch("[0-9a-f]{40}", x or "") for x in (head, base, tested)):
        return "CHECK_PR"
    runs = page["workflow_runs"]
    if len(runs) != page["total_count"] or len({r["id"] for r in runs}) != len(runs):
        return "INCOMPLETE_LIST"
    result = {}
    for job, path in WORKFLOWS.items():
        candidates = [r for r in runs if r["repository"]["full_name"] == REPO
                      and r["event"] == "pull_request" and r["path"] == path
                      and r["head_sha"] == head
                      and (not r["pull_requests"] or
                           any(p["number"] == pr["number"] for p in r["pull_requests"]))]
        if not candidates:
            result[job] = "NO_MATCH"
            continue
        run = max(candidates, key=lambda r: (r["run_number"], r["id"]))
        # Missing association cannot rule out a newer attempt for this PR.
        if not run["pull_requests"]:
            result[job] = "CHECK_LINK"
        elif not any(p["number"] == pr["number"] and p["base"]["sha"] == base
                   and p["head"]["sha"] == head for p in run["pull_requests"]):
            result[job] = "STALE"
        elif run["status"] in ("queued", "in_progress", "requested", "pending", "waiting"):
            result[job] = "WAIT"
        elif run["status"] != "completed" or run["conclusion"] != "success":
            result[job] = "INSPECT_RUN"
        else:
            expected = dict(schema=1, repository=REPO, event="pull_request", job=job,
                            pr=pr["number"], head=head, base=base, tested=tested,
                            run=str(run["id"]), attempt=str(run["run_attempt"]),
                            checks="success", hardware="BLOCKED")
            matches = [s for s in summaries if s["job"] == job]
            result[job] = "OK" if matches == [expected] else "CHECK_SUMMARY"
    if all(v == "OK" for v in result.values()) and len(summaries) == 2:
        return "CHECK_ARTIFACTS"
    return " ".join(f"{k}={v}" for k, v in result.items()) + " HOLD"


def main(paths):
    try:
        pr, page, *summaries = [json.loads(Path(p).read_text(encoding="utf-8")) for p in paths]
        decision = check(pr, page, summaries)
    except (OSError, ValueError, TypeError, KeyError):
        print("INVALID_INPUT")
        return 2
    print(decision)
    return 0 if decision == "CHECK_ARTIFACTS" else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
