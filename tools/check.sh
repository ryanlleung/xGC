#!/bin/sh
# The whole check: the PC tests of the settings record and the sequence,
# the simulator built from the firmware's files, the simulator's tests, then
# the Frappy driver's tests.
#   tools/check.sh
# Needs gcc (the PC tests), zig 0.13 (simulator/wasm/build.sh), node and
# python3; Playwright for the page test and frappy-core for the Frappy
# driver's tests, each skipped without it. Stops at the first failure.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
# Runs one step and shows its last line. A step that fails shows its last
# lines and stops the check.
step() { out=$("$@" 2>&1) || { echo "$out" | tail -5; exit 1; }; echo "$out" | tail -1; }
echo "== Settings record (tools/cfg-test)"
step "$ROOT/tools/cfg-test/run.sh"
echo "== Sequence safety rules (tools/seq-test)"
step "$ROOT/tools/seq-test/run.sh"
echo "== Simulator build (simulator/wasm/build.sh)"
step "$ROOT/simulator/wasm/build.sh"
cd "$ROOT/simulator/tests"
echo "== Scenarios (run.js)"
step node run.js
echo "== Text fit (text-fit.js)"
step node text-fit.js
echo "== Label jitter (label-jitter.js)"
step node label-jitter.js
echo "== Failures (faults.js)"
step node faults.js
echo "== TCP fixture (tcp-board-test.js)"
step node tcp-board-test.js
if node -e "require('playwright')" 2>/dev/null; then
  echo "== Page (page.js)"
  step node page.js
else
  echo "== Page (page.js): skipped, no Playwright"
fi
cd "$ROOT"
if python3 -c "import frappy" 2>/dev/null; then
  echo "== Frappy driver, stand-in board (secop/tests/run.py)"
  step python3 secop/tests/run.py
  echo "== Frappy driver, simulated board (secop/tests/run.py --sim)"
  step python3 secop/tests/run.py --sim
else
  echo "== Frappy driver (secop/tests/run.py): skipped, no frappy"
fi
echo "All checks passed"
