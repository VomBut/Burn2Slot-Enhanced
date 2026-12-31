#!/usr/bin/env bash
set -euo pipefail
bash .github/ci/models.sh
python3 -B .github/ci/test_resume.py
python3 -B tests/test_release_check.py
sh tests/run.sh
sh tests/run_sd_check.sh
sh tests/run_save_confidence.sh
