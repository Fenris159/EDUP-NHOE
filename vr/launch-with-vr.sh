#!/usr/bin/env bash
set -u
if [[ $# -eq 0 ]]; then echo "Steam launch command is missing." >&2; exit 2; fi
vr_here="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
vr_child=""
vr_command=""
vr_cleanup() {
  if [[ -n "$vr_child" ]]; then
    local vr_owned="$vr_child"
    vr_child=""
    kill -TERM "$vr_owned" 2>/dev/null || true
    wait "$vr_owned" 2>/dev/null || true
  fi
}
vr_stop() {
  local vr_job
  for vr_job in $(jobs -p); do
    if [[ "$vr_job" == "$vr_command" ]]; then kill -TERM "$vr_job" 2>/dev/null || true; fi
  done
  vr_cleanup
  exit 143
}
trap vr_cleanup EXIT
trap vr_stop INT TERM
if [[ -n "$vr_here" && -x "$vr_here/ed-vr-haptics" ]]; then
  "$vr_here/ed-vr-haptics" --auto --parent-pid "$$" >&2 &
  vr_child=$!
fi
# Keep the launcher's stdin when running it as a Bash asynchronous job.
"$@" <&0 &
vr_command=$!
wait "$vr_command"
vr_result=$?
vr_command=""
exit "$vr_result"
