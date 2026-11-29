#!/bin/sh
# Run every display-facing check, and prove the machine is left as it was found.
#
# Containment is not only "the test used its own display"; it is also "and it cleaned up". This wrapper
# records what exists before, runs the checks, and compares afterwards: servers, sockets, lock files,
# temporary directories, and stray application processes. A run that passes its assertions while leaking a
# server is a failed run, so the comparison is what decides the exit status.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"

snapshot() {
    _servers=$(pgrep -c Xvfb 2>/dev/null || true)
    _sockets=$(ls /tmp/.X11-unix/ 2>/dev/null | wc -l)
    _locks=$(ls /tmp/.X*-lock 2>/dev/null | wc -l)
    _temps=$(ls -d /tmp/tsg-display.* 2>/dev/null | wc -l)
    _apps=$(pgrep -c ascii-fps 2>/dev/null || true)
    printf '%s %s %s %s %s' "${_servers:-0}" "$_sockets" "$_locks" "$_temps" "${_apps:-0}"
}

before=$(snapshot)

status=0
for check in run-app-isolated.sh run-x11.sh; do
    echo "=== $check"
    "tools/display-acceptance/$check" || status=$?
done
for case_name in empty paste image audio commands; do
    echo "=== run-x11-text.sh ($case_name)"
    TEXT_ACCEPTANCE_CASE=$case_name tools/display-acceptance/run-x11-text.sh || status=$?
done

after=$(snapshot)

echo "cleanup_before=\"$before\""
echo "cleanup_after=\"$after\""
if [ "$before" != "$after" ]; then
    echo "FAIL: the suite left something behind (servers sockets locks temp-dirs apps): $before -> $after"
    status=1
fi
[ "$status" -eq 0 ] || { echo "FAIL: at least one check failed (status=$status)"; exit "$status"; }

echo 'PASS: every display check passed and the machine was left as it was found'
