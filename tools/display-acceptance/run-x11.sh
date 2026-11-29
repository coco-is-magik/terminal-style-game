#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/tools/display-acceptance/private-display.sh"
output=${DISPLAY_ACCEPTANCE_OUTPUT:-$root/build/display-acceptance/linux-x11}
duration=${DISPLAY_ACCEPTANCE_DURATION:-12}
log="$output/application.log"
host_log="$output/host.log"
screenshot="$output/presentation.png"

mkdir -p "$output"
rm -f "$log" "$host_log" "$screenshot"
# The display is this check's own (see private-display.sh): the ambient DISPLAY is never used, so nothing
# here can appear on, capture, or be disturbed by the desktop the person at the machine is using.
tsg_private_display_start || exit 3
trap tsg_private_display_stop EXIT HUP INT TERM
command -v import >/dev/null 2>&1 || { echo 'FAIL-MISSING-TOOL: ImageMagick import'; exit 2; }

{
    printf 'session_type=x11\n'
    printf 'display_scope=private\n'
    printf 'session_context=local-non-remote\n'
    printf 'display=%s\n' "$DISPLAY"
    printf 'keyboard_device=Virtual core keyboard\n'
    printf 'pointer_device=Virtual core pointer\n'
    printf 'input_method=synthetic-host-XTest-not-physical\n'
    printf 'capture_method=ImageMagick-import-native-X11-window\n'
    printf 'resize_method=standard-EWMH-fullscreen-request\n'
    printf 'command=make display-acceptance-linux\n'
    printf 'duration_limit_seconds=%s\n' "$duration"
    xdpyinfo | sed -n '1,6p'
} >"$host_log"

cd "$root"
./build/ascii-fps --display-acceptance "$duration" >"$log" 2>&1 &
app_pid=$!
cleanup() {
    if kill -0 "$app_pid" 2>/dev/null; then
        kill "$app_pid" 2>/dev/null || true
        wait "$app_pid" 2>/dev/null || true
    fi
}
trap 'cleanup; tsg_private_display_stop' HUP INT TERM EXIT

if ! PYTHONDONTWRITEBYTECODE=1 tools/display-acceptance/x11_drive.py "$screenshot" >>"$host_log" 2>&1; then
    echo "FAIL-TOOL: native X11 driver failed; details=$host_log"
    exit 3
fi
status=0
wait "$app_pid" || status=$?
# The trap stays installed: it is the single owner of both the application and the private display, so
# every exit path below — pass or fail — cleans up. Clearing it here is what left servers running.
test "$status" -eq 0 || {
    cat "$log"
    echo "FAIL-PRODUCT: native X11 display acceptance status=$status"
    exit "$status"
}
test -s "$screenshot" || { echo 'FAIL-TOOL: presentation capture is empty'; exit 3; }
grep -F '"display_acceptance":"pass"' "$log" >/dev/null || {
    cat "$log"
    echo 'FAIL-PRODUCT: passing acceptance record missing'
    exit 1
}
cat "$log"
echo "PASS: native X11 display/input acceptance on a private display; evidence=$output"