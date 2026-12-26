#!/usr/bin/env bash
# Re-runs a `native` run whose only problem is that GitHub never found a runner for some of its jobs
# (in practice the macOS queue). Called by .github/workflows/rerun-queued.yml.
#
# A real failure is never retried: every job that did not succeed or skip must have run no step and
# carry GitHub's "not acquired by Runner" annotation. A job that hit its timeout, a gate that went red
# and a run cancelled by hand or by the concurrency group all fail that test.
#
# Env: GH_TOKEN, REPO, RUN_ID, ATTEMPT. DRY_RUN=1 prints the decision and re-runs nothing.
set -euo pipefail

MAX_ATTEMPTS=3   # the first run and two re-runs

stop() { echo "Not re-running: $*"; exit 0; }

[[ $ATTEMPT -lt $MAX_ATTEMPTS ]] || stop "attempt $ATTEMPT is the last one"

bad=$(gh api "repos/$REPO/actions/runs/$RUN_ID/attempts/$ATTEMPT/jobs?per_page=100" \
  --jq '.jobs[] | select(.conclusion != "success" and .conclusion != "skipped") | [.id, .conclusion, (.steps | length), .name] | @tsv')
[[ -n "$bad" ]] || stop "no job failed"

while IFS=$'\t' read -r id conclusion steps name; do
  [[ "$conclusion" == cancelled && "$steps" == 0 ]] || stop "$name is $conclusion after $steps steps"
  notes=$(gh api "repos/$REPO/check-runs/$id/annotations" --jq '.[].message')
  [[ "$notes" == *"was not acquired by Runner"* ]] || stop "$name was cancelled for another reason"
  echo "$name never got a runner"
done <<< "$bad"

# Re-running an old run would cancel a newer one on the same branch (the concurrency group).
read -r workflow branch < <(gh api "repos/$REPO/actions/runs/$RUN_ID" --jq '"\(.workflow_id) \(.head_branch)"')
newest=$(gh api -X GET "repos/$REPO/actions/workflows/$workflow/runs" -f branch="$branch" -f per_page=1 \
  --jq '.workflow_runs[0].id')
[[ "$newest" == "$RUN_ID" ]] || stop "run $newest on $branch is newer"

if [[ "${DRY_RUN:-}" == 1 ]]; then echo "Would re-run the failed jobs."; exit 0; fi
gh run rerun "$RUN_ID" --failed -R "$REPO"
