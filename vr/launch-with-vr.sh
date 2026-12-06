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
    local vr_job
    for vr_job in $(jobs -p); do
      if [[ "$vr_job" == "$vr_owned" ]]; then
        kill -TERM "$vr_owned" 2>/dev/null || true
        local vr_i
        for vr_i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
          kill -0 "$vr_owned" 2>/dev/null || break
          sleep 0.1
        done
        if kill -0 "$vr_owned" 2>/dev/null; then
          kill -KILL "$vr_owned" 2>/dev/null || true
        fi
        break
      fi
    done
    wait "$vr_owned" 2>/dev/null || true
  fi
}
vr_stop() {
  local vr_code="${1:-143}"
  local vr_job
  for vr_job in $(jobs -p); do
    if [[ "$vr_job" == "$vr_command" ]]; then kill -TERM "$vr_job" 2>/dev/null || true; fi
  done
  vr_cleanup
  exit "$vr_code"
}
trap vr_cleanup EXIT
trap 'vr_stop 130' INT
trap 'vr_stop 143' TERM
if [[ -n "$vr_here" && -x "$vr_here/ed-vr-haptics" ]]; then
  "$vr_here/ed-vr-haptics" --auto --parent-pid "$$" </dev/null >&2 &
  vr_child=$!
fi
# Keep the launcher's stdin when running it as a Bash asynchronous job.
"$@" <&0 &
vr_command=$!
wait "$vr_command"
vr_result=$?
vr_command=""
exit "$vr_result"
