# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from resume import check, REPO, WORKFLOWS


class Resume(unittest.TestCase):
    def setUp(self):
        self.pr = dict(state="open", number=116, mergeable=True, merge_commit_sha="c"*40,
                       head=dict(sha="a"*40), base=dict(sha="b"*40, ref="master",
                                                       repo=dict(full_name=REPO)))
        self.runs, self.records = [], []
        for n, (job, path) in enumerate(WORKFLOWS.items(), 1):
            self.runs.append(dict(id=n, repository=dict(full_name=REPO), path=path,
                                  head_sha="a"*40, event="pull_request", run_number=3,
                                  run_attempt=2, pull_requests=[self.pr], status="completed",
                                  conclusion="success"))
            self.records.append(dict(schema=1, pr=116, head="a"*40, base="b"*40,
                                     tested="c"*40, job=job, run=str(n), attempt="2",
                                     checks="success", hardware="BLOCKED", repository=REPO,
                                     event="pull_request"))

    def decision(self):
        return check(self.pr, dict(total_count=len(self.runs), workflow_runs=self.runs),
                     self.records)

    def test_pair(self):
        self.assertEqual(self.decision(), "CHECK_ARTIFACTS")
        self.records.pop()
        self.assertIn("arm=CHECK_SUMMARY", self.decision())

    def test_no_old_success_fallback(self):
        newer = dict(self.runs[0], id=9, run_number=4, conclusion=None, status="queued")
        self.runs.insert(0, newer)
        self.assertIn("host=WAIT", self.decision())
        for state in ("failure", "timed_out", "cancelled", "skipped", None):
            newer.update(status="completed", conclusion=state)
            self.assertIn("host=INSPECT_RUN", self.decision())

    def test_stale_or_wrong_summary(self):
        for key in self.records[1]:
            with self.subTest(key=key):
                old = self.records[1][key]
                self.records[1][key] = "wrong"
                self.assertIn("arm=CHECK_SUMMARY", self.decision())
                self.records[1][key] = old
        self.records.append(self.records[0])
        self.assertIn("host=CHECK_SUMMARY", self.decision())

    def test_wrong_run(self):
        for key, value in (("event", "push"), ("head_sha", "d"*40), ("path", "other"),
                           ("repository", dict(full_name="other")),
                           ("pull_requests", [dict(self.pr, number=999)])):
            old = self.runs[0][key]
            self.runs[0][key] = value
            self.assertIn("host=NO_MATCH", self.decision())
            self.runs[0][key] = old
        self.runs[0]["pull_requests"] = [dict(self.pr, base=dict(sha="e"*40))]
        self.assertIn("host=STALE", self.decision())

    def test_unlinked_newer_run_blocks_fallback(self):
        newer = dict(self.runs[0], id=99, run_number=4, pull_requests=[])
        self.runs.append(newer)
        for status, conclusion in (("queued", None), ("completed", "failure"),
                                   ("completed", "success")):
            newer.update(status=status, conclusion=conclusion)
            self.assertIn("host=CHECK_LINK", self.decision())
        newer["pull_requests"] = [dict(self.pr, number=999)]
        self.assertEqual(self.decision(), "CHECK_ARTIFACTS")
        newer.update(pull_requests=[], run_number=1)
        self.assertEqual(self.decision(), "CHECK_ARTIFACTS")

    def test_incomplete(self):
        self.assertEqual(check(self.pr, dict(total_count=3, workflow_runs=self.runs),
                               self.records), "INCOMPLETE_LIST")
        self.pr["mergeable"] = None
        self.assertEqual(self.decision(), "CHECK_PR")


if __name__ == "__main__":
    unittest.main()
