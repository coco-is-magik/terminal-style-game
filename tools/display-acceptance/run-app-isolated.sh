#!/bin/sh
# Launch the development build the way a person does — `make run`, i.e. `./build/ascii-fps --mode raycast` —
# on a display of its own, and prove it produced a window with pixels in it.
#
# Why this exists rather than a harness-only mode: a check that starts the application differently from the
# way it is actually started can pass while `make run` is broken. So the command line here is the run
# target's, character for character, and only the display differs.
#
# Nothing touches the session: the display comes from private-display.sh, the capture is taken of a window
# on that display, and the invariants at the end are read-only comparisons against the session to prove it.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/tools/display-acceptance/private-display.sh"

output=${APP_LAUNCH_OUTPUT:-$root/build/display-acceptance/app-launch}
mkdir -p "$output"
rm -f "$output/application.log" "$output/window.png" "$output/record.txt"

# The session's display, captured before anything replaces it, so the invariants can be compared at the end.
session_display=${DISPLAY:-}
session_clipboard_before="unavailable"
if [ -n "$session_display" ] && command -v xclip >/dev/null 2>&1; then
    # Read-only, bounded: this is evidence, so a busy or absent owner is "unknown", not a failure.
    session_clipboard_before=$(DISPLAY="$session_display" timeout 3 xclip -o -selection clipboard 2>/dev/null | sha256sum | cut -d' ' -f1) || session_clipboard_before="unavailable"
fi
session_windows_before="unavailable"
if [ -n "$session_display" ] && command -v xwininfo >/dev/null 2>&1; then
    session_windows_before=$(DISPLAY="$session_display" timeout 3 xwininfo -root -children 2>/dev/null | wc -l)
fi

tsg_private_display_start || exit 3
trap tsg_private_display_stop EXIT

{
    printf 'check=app-launch\n'
    printf 'session_display=%s\n' "${session_display:-unset}"
    printf 'test_display=%s\n' "$DISPLAY"
    printf 'launch=./build/ascii-fps --mode raycast\n'
} >"$output/record.txt"

cd "$root"
# Exactly the run target's command, on the private display.
./build/ascii-fps --mode raycast >"$output/application.log" 2>&1 &
app_pid=$!
cleanup() {
    if kill -0 "$app_pid" 2>/dev/null; then
        kill "$app_pid" 2>/dev/null || true
        wait "$app_pid" 2>/dev/null || true
    fi
}
trap 'cleanup; tsg_private_display_stop' EXIT HUP INT TERM

if ! PYTHONDONTWRITEBYTECODE=1 tools/display-acceptance/x11_app_check.py \
        --capture "$output/window.png" --key Right >>"$output/record.txt" 2>&1; then
    sed -n '1,20p' "$output/record.txt"
    echo "FAIL-PRODUCT: the canonical launch produced no usable window; log=$output/application.log"
    exit 1
fi

# The keystroke must not have killed it: a window that draws once and dies on the first key would still
# have produced a capture.
if ! kill -0 "$app_pid" 2>/dev/null; then
    cat "$output/application.log"
    echo 'FAIL-PRODUCT: the application exited after its first keystroke'
    exit 1
fi

cleanup
trap tsg_private_display_stop EXIT
tsg_private_display_stop
trap - EXIT HUP INT TERM

session_clipboard_after="unavailable"
if [ -n "$session_display" ] && command -v xclip >/dev/null 2>&1; then
    session_clipboard_after=$(DISPLAY="$session_display" timeout 3 xclip -o -selection clipboard 2>/dev/null | sha256sum | cut -d' ' -f1) || session_clipboard_after="unavailable"
fi
session_windows_after="unavailable"
if [ -n "$session_display" ] && command -v xwininfo >/dev/null 2>&1; then
    session_windows_after=$(DISPLAY="$session_display" timeout 3 xwininfo -root -children 2>/dev/null | wc -l)
fi

{
    printf 'session_clipboard=%s->%s\n' "$session_clipboard_before" "$session_clipboard_after"
    printf 'session_windows=%s->%s\n' "$session_windows_before" "$session_windows_after"
} >>"$output/record.txt"

if [ "$session_clipboard_before" != "unavailable" ] && [ "$session_clipboard_after" != "unavailable" ] &&
        [ "$session_clipboard_before" != "$session_clipboard_after" ]; then
    echo 'FAIL-PRODUCT: the session clipboard changed during the run'
    exit 1
fi
if [ "$session_windows_before" != "unavailable" ] && [ "$session_windows_after" != "unavailable" ] &&
        [ "$session_windows_before" != "$session_windows_after" ]; then
    echo 'FAIL-PRODUCT: the session display gained or lost windows during the run'
    exit 1
fi

cat "$output/record.txt"
echo "PASS: canonical launch drew a window on a private display; evidence=$output"
