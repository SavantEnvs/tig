#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

# Upstream's own suite (test/**/*-test, what `make test` runs): each test drives tig through a
# TIG_SCRIPT and diffs the rendered screen / stdout / stderr against expected golden files.
# It runs the normal-flags tig + test-graph that build.sh stashed in mayhem/build-test (PATH first,
# as `make test SYSTEM_TIG=1` does). Every test needs a controlling tty: `script` provides a pty.
TESTBIN="$SRC/mayhem/build-test"
for b in tig test-graph; do
  [ -x "$TESTBIN/$b" ] || { echo "missing $TESTBIN/$b — run mayhem/build.sh first" >&2; emit_ctrf tig-test-suite 0 1; exit 1; }
done
command -v script >/dev/null || { echo "util-linux 'script' is required" >&2; emit_ctrf tig-test-suite 0 1; exit 1; }

rm -rf test/tmp
export PATH="$TESTBIN:$SRC/test/tools:$PATH"
for t in $(find test -type f -name '*-test' | LC_ALL=C sort); do
  script -qec "sh $t" /dev/null </dev/null >/dev/null 2>&1 || true
done

passed=0; failed=0; skipped=0
for t in $(find test -type f -name '*-test' | LC_ALL=C sort); do
  name=${t#test/}
  d="test/tmp/$name"
  if [ -e "$d/.test-skipped" ]; then
    skipped=$((skipped + 1))
  elif [ -f "$d/.test-result" ] && ! grep -q '^ *\[FAIL\]' "$d/.test-result" \
       && grep -q '^ *\[OK\]' "$d/.test-result"; then
    passed=$((passed + 1))
  else
    failed=$((failed + 1))
    echo "FAIL: $t"
    [ -f "$d/.test-result" ] && grep -a '^ *\[FAIL\]' "$d/.test-result" | head -5
  fi
done
emit_ctrf tig-test-suite "$passed" "$failed" "$skipped"
