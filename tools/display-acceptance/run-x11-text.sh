#!/bin/sh
# Native text acceptance: a real window, real X11 keys, the real editor host.
#
# What this proves that no headless test can: the key events a user produces reach `input_process`, the host
# adapter and the workspace field, and the field ends up holding what was typed. The expected result is derived
# from the key script in `x11_text_drive.py`, and the assertion is on the application's own report.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
output=${TEXT_ACCEPTANCE_OUTPUT:-$root/build/display-acceptance/linux-x11-text}
# The run must outlive the driver's own window search plus the typing: the driver waits up to ten seconds for the
# window to appear, and a duration close to that made this gate flaky under load (observed: one run of two failed
# while cppcheck was saturating the machine, because the application had already exited when the keys arrived).
duration=${TEXT_ACCEPTANCE_DURATION:-20}
log="$output/application.log"
host_log="$output/host.log"

mkdir -p "$output"
rm -f "$log" "$host_log"
test -n "${DISPLAY:-}" || { echo 'FAIL-MISSING-TOOL: DISPLAY is unset'; exit 2; }
command -v xdpyinfo >/dev/null 2>&1 || { echo 'FAIL-MISSING-TOOL: xdpyinfo'; exit 2; }

{
    printf 'session_type=x11\n'
    printf 'display=%s\n' "$DISPLAY"
    printf 'input_method=synthetic-host-XTest-not-physical\n'
    printf 'command=make text-acceptance-linux\n'
    printf 'duration_limit_seconds=%s\n' "$duration"
    xdpyinfo | sed -n '1,6p'
} >"$host_log"

cd "$root"
./build/ascii-fps --display-acceptance "$duration" --text-field >"$log" 2>&1 &
app_pid=$!
cleanup() {
    if kill -0 "$app_pid" 2>/dev/null; then
        kill "$app_pid" 2>/dev/null || true
        wait "$app_pid" 2>/dev/null || true
    fi
}
trap cleanup HUP INT TERM EXIT

if ! PYTHONDONTWRITEBYTECODE=1 tools/display-acceptance/x11_text_drive.py >>"$host_log" 2>&1; then
    echo "FAIL-TOOL: X11 text driver failed; details=$host_log"
    exit 3
fi
status=0
wait "$app_pid" || status=$?
trap - HUP INT TERM EXIT
if [ "$status" -ne 0 ]; then
    cat "$log"
    echo "FAIL-PRODUCT: text acceptance status=$status"
    exit "$status"
fi

line=$(grep -F '"text_acceptance":"result"' "$log" || true)
if [ -z "$line" ]; then
    cat "$log"
    echo 'FAIL-PRODUCT: result line missing'
    exit 1
fi
cat "$log"

# The key script types "abc", presses Left (caret 3 -> 2), then Shift+Left (caret 2 -> 1, selecting "b"),
# presses Ctrl+V with an empty clipboard (D-E rule 1: silent, nothing changes, and the reader must answer EMPTY),
# then Backspace deletes the selection. So the field must hold "ac" with the caret at 1, and the clipboard
# answer must be 1 (EMPTY). Each of those was observed before it was asserted: the first version of this script
# pressed Shift+Left and Ctrl+V inside a single flush, so the modifier was never seen held — the field held "bc"
# with the caret at 0 and the clipboard was never read at all.
case "$line" in
    *'"text_events":0'*)
        # The keys never reached the field. That is a harness problem — focus, window manager, or a machine too
        # loaded to deliver three keystrokes in time — not a product regression, and saying so saves an hour.
        echo 'FAIL-TOOL: no text events reached the window; nothing about the text path was tested'
        echo "$line"
        exit 3
        ;;
esac
case "$line" in
    *'"text":"ac"'*'"length":2'*'"cursor":1'*'"clipboard":1'*)
        echo 'PASS: native X11 text acceptance; typed, moved, selected, read the clipboard, deleted'
        ;;
    *)
        echo 'FAIL-PRODUCT: the field did not hold what the keys should have produced'
        echo "$line"
        exit 1
        ;;
esac
