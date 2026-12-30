"""Small recovery record. The final Actions conclusion remains authoritative."""
import json
import os
from pathlib import Path


def record(env, event):
    sha = env["GITHUB_SHA"]
    pr = event.get("pull_request")
    if env["GITHUB_EVENT_NAME"] == "pull_request" and not pr:
        raise ValueError("Missing pull request context")
    return dict(schema=1, event=env["GITHUB_EVENT_NAME"], job=env["GITHUB_JOB"],
                tested=sha, head=pr["head"]["sha"] if pr else sha,
                base=pr["base"]["sha"] if pr else None,
                pr=pr["number"] if pr else None, run=env["GITHUB_RUN_ID"],
                attempt=env["GITHUB_RUN_ATTEMPT"], checks=env["CHECK_STATUS"],
                hardware="BLOCKED", repository=env["GITHUB_REPOSITORY"])


if __name__ == "__main__":
    data = record(os.environ, json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text()))
    text = json.dumps(data, indent=2, sort_keys=True) + "\n"
    (Path(os.environ["RUNNER_TEMP"]) / "b2s-check.json").write_text(text)
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as out:
        out.write("### B2S · before summary upload\n\n```json\n" + text + "```\n")
