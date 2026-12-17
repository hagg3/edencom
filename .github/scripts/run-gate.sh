# run-gate.sh — run one native gate and, if it dies, say where. Sourced by the Linux job in
# .github/workflows/native.yml. Phase N Stage 3.1.
#
# WHY THIS EXISTS AS A FILE: these runners are the ONLY place the Linux and Windows builds ever
# execute, so a crash here has to be diagnosable from the log alone — there is no machine to
# reproduce it on. Two things get in the way by default and both have already cost a round-trip:
#
#   1. `binary 2>&1 | tee log` under `set -e` reports the PIPELINE's status, i.e. tee's, so a
#      segfault looks like success and surfaces several steps later as a missing assertion.
#   2. `local rc=$?` written after an `if` reads the compound statement's status (0 when the
#      condition was false and there is no else branch), not the binary's.
#
# So: no pipe, status captured directly, and a signal death (rc > 128) re-runs the same command
# under gdb for a backtrace in the same job. That backtrace is what turned "the 256z run exits
# silently" into "a data race between the render thread's autorelease pool and the world-load
# thread" in one iteration.
#
# usage:  run_gate <label> <command> [args...]

run_gate() {
  local label="$1"; shift
  # printf, not echo: `tr -c` maps echo's trailing newline to a dash too, so the file lands as
  # `gate-geometry-64z-.log` and the caller's `gate-geometry-64z.log` does not exist.
  local log="gate-$(printf '%s' "$label" | tr -c 'A-Za-z0-9' '-').log"
  local rc=0

  "$@" > "$log" 2>&1 || rc=$?
  if [ "$rc" -eq 0 ]; then
    echo "::group::$label — passed ($(wc -l < "$log") lines of output)"
    tail -n 20 "$log"
    echo "::endgroup::"
    return 0
  fi

  echo "::group::$label — FAILED, exit $rc — tail of $log"
  tail -n 40 "$log"
  echo "::endgroup::"
  # The tail is often debug chatter; the failing check names are what a reader needs — and the
  # diagnostics a check prints BEFORE its FAIL line (X.11: WorldBrowser's "preview ... did not
  # load" line was written for exactly this failure and then lost to a tail of texture chatter).
  echo "::group::$label — FAIL lines"
  grep -E ' FAIL|TIMEOUT|could not|did not load|not a PNG|fetch failed' "$log" | head -n 40 || true
  echo "::endgroup::"

  if [ "$rc" -gt 128 ] && command -v gdb >/dev/null 2>&1; then
    echo "::group::$label — backtrace"
    gdb -q -batch -ex run -ex "bt 40" -ex "info threads" --args "$@" 2>&1 | tail -n 80
    echo "::endgroup::"
  fi
  return "$rc"
}

# run_mutant <label> <fail-regex> <command> [args...]   (QA.11, audit A5-02)
#
# A mutation leg puts one fixed bug back and must see the gate go red FOR THAT BUG. "Exit non-zero"
# alone is not that: a renamed hook, an unknown --*-mutate= name (exit 2), a missing fixture
# (cwd not native/), a crash and a selftest broken for another reason all exit non-zero too, and
# each used to read as "mutation caught". So all three must hold, else the leg is red:
#   1. exit status exactly 1 (a selftest that ran and found failures; not 2 = unknown name or
#      usage, not 127, not a signal death);
#   2. the log has the `mutation: <name>` banner (the mode accepted the name: mutation_known());
#   3. the log has a FAIL line matching <fail-regex> (the check the mutation is meant to trip).
# <label> is `<mode>-<name>`; the banner is searched for as `mutation: <name>`, where a dashed name
# (`audio-shared-layer` = `shared-layer`) matches on its last word. The log is
# gate-mutant-<label>.log, tailed on a red leg.
run_mutant() {
  local label="$1" regex="$2"; shift 2
  local name="${label##*-}"
  local log="gate-mutant-$(printf '%s' "$label" | tr -c 'A-Za-z0-9' '-').log"
  local rc=0 why=""
  "$@" > "$log" 2>&1 || rc=$?
  if   [ "$rc" -eq 0 ]; then why="PASSED: the gate cannot see that mutation"
  elif [ "$rc" -ne 1 ]; then why="exited $rc, not 1 (2 = unknown mutation name, >128 = crash): not a caught mutation"
  elif ! grep -Eq "mutation: ([a-z0-9]+-)*$name\$" "$log"; then why="no 'mutation: $name' banner: the mode did not run the mutation"
  elif ! grep -E ' FAIL' "$log" | grep -Eq "$regex"; then why="failed, but no FAIL line matches /$regex/: caught by the wrong check"
  fi
  if [ -z "$why" ]; then
    echo "mutant $label — caught ($(grep -E ' FAIL' "$log" | grep -Ec "$regex") matching FAIL line(s))"
    return 0
  fi
  echo "::error::mutant $label — $why"
  echo "::group::mutant $label — log"; grep -v "^Texture2D" "$log" | tail -n 60; echo "::endgroup::"
  return 1
}
