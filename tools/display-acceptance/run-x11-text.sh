#!/bin/sh
# Native text acceptance: a real window, real X11 keys, the real editor host.
#
# What this proves that no headless test can: the key events a user produces reach `input_process`, the host
# adapter and the workspace field, and the field ends up holding what was typed. The expected result is derived
# from the key script in `x11_text_drive.py`, and the assertion is on the application's own report.
#
# **This gate needs the display to itself.** It calls `XSetInputFocus` and then types through XTest, so for its
# duration the machine's keyboard focus belongs to the test window: keys a person types go there instead of
# wherever they were typing, and a window manager that re-focuses another window mid-run sends them somewhere
# else, producing a failure that says nothing about the product. It is therefore deliberately not part of
# `make test`, and it is not a gate to loop on a machine in use — one deliberate run on an idle session, or
# none. Making it safe to run beside other work needs a private X server it can focus inside, which is a
# separate piece of work (see the platform-verification notes).
#
# Two cases, chosen by TEXT_ACCEPTANCE_CASE: `empty` (default) and `paste`. Both take ownership of the X
# CLIPBOARD selection from the driver's own process, so the clipboard's content is part of the test rather
# than a property of the desktop — see `x11_clipboard.py`.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
output=${TEXT_ACCEPTANCE_OUTPUT:-$root/build/display-acceptance/linux-x11-text}
# The run must outlive the driver's own window search plus the typing: the driver waits up to ten seconds for the
# window to appear, and a duration close to that made this gate flaky under load (observed: one run of two failed
# while cppcheck was saturating the machine, because the application had already exited when the keys arrived).
duration=${TEXT_ACCEPTANCE_DURATION:-20}
log="$output/application.log"
host_log="$output/host.log"

# Which clipboard case to assert. Both cases take ownership of the X selection, so neither depends on
# what the desktop's clipboard happens to hold: `empty` offers zero bytes, `paste` offers a known
# payload from another process. Before ownership, the empty case failed on any machine whose clipboard
# had content — the run pasted that content and reported it as a product failure — and the foreign-owner
# case did not exist at all. Ownership is set up by `x11_text_drive.py` from TEXT_CLIPBOARD.
case_name=${TEXT_ACCEPTANCE_CASE:-empty}
case "$case_name" in
    empty)
        TEXT_CLIPBOARD=${TEXT_CLIPBOARD-}
        TEXT_SCRIPT=${TEXT_SCRIPT:-"text:abc key:Left key:Left+Shift_L key:v+Control_L key:BackSpace"}
        # Typed "abc", Left, Shift+Left (selects "b"), Ctrl+V (empty: silent, nothing changes),
        # Backspace deletes the selection.
        expected='"text":"ac"'*'"length":2'*'"cursor":1'*'"clipboard":1'
        ;;
    paste)
        # Typed "abc", Left, Shift+Left (selects "b"), Ctrl+V with "XY" owned by another process: the
        # paste replaces the selection, and clipboard 0 is PLATFORM_CLIPBOARD_OK.
        TEXT_CLIPBOARD=${TEXT_CLIPBOARD-XY}
        TEXT_SCRIPT=${TEXT_SCRIPT:-"text:abc key:Left key:Left+Shift_L key:v+Control_L"}
        expected='"text":"aXYc"'*'"length":4'*'"cursor":3'*'"clipboard":0'
        ;;
    *)
        echo "FAIL-TOOL: unknown TEXT_ACCEPTANCE_CASE=$case_name (empty|paste)"
        exit 2
        ;;
esac
export TEXT_CLIPBOARD TEXT_SCRIPT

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
    *$expected*)
        echo "PASS: native X11 text acceptance ($case_name case); typed, moved, selected, read the clipboard"
        ;;
    *)
        echo 'FAIL-PRODUCT: the field did not hold what the keys should have produced'
        echo "$line"
        exit 1
        ;;
esac
