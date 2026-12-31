#!/usr/bin/env bash
set -euo pipefail
# Standalone HOST contracts outside INT-02. Missing required coverage is fatal.
for test in tests/test_detect_absent.py tests/test_detect_sram.py tests/test_save_route_spec.py; do
  test -s "$test"
done
for test in tests/test_detect_*.py tests/test_save_*_spec.py; do
  python3 -B "$test"
done
