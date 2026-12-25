#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Prints the names of the jobs of this workflow run that did not pass, with a comma between the names.
# Prints nothing when the nightly packages can be published.
#
# A macOS job that got no runner is not in the list: GitHub cancels such a job after some time in the queue,
# and the job has no runner. Jobs that still run or wait are not in the list.
#
# Environment: GH_TOKEN (needs "actions: read"), GITHUB_REPOSITORY and GITHUB_RUN_ID.
set -euo pipefail

gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/jobs?per_page=100" --jq '
  # True for a macOS job that GitHub cancelled before a runner took it.
  def no_macos_runner:
    .conclusion == "cancelled" and (.runner_id // 0) == 0 and (.labels | any(startswith("macos")));
  [.jobs[]
   | select(.status == "completed" and .conclusion != "success" and .conclusion != "skipped")
   | select(no_macos_runner | not)
   | .name]
  | join(", ")'
