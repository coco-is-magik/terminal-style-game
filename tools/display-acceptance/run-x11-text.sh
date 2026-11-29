#!/bin/sh
# Native text acceptance: a real window, real X11 keys, the real editor host.
#
# What this proves that no headless test can: the key events a user produces reach `input_process`, the host
# adapter and the workspace field, and the field ends up holding what was typed. The expected result is derived
# from the key script in `x11_text_drive.py`, and the assertion is on the application's own report.
#
# **Each case runs on its own display** (see private-display.sh): the ambient DISPLAY is never used, so keys
# go to a server with no connection to the desktop, and the clipboard this test manipulates lives inside that
# server. Nothing appears on the machine's screen and nothing reads or writes its clipboard.
#
# It is still outside `make test`, for a different reason: it needs Xvfb, xauth and ImageMagick, and it
# exercises platform integration rather than product logic. `make display-suite` runs every display-facing
# check together.
#
# Two cases, chosen by TEXT_ACCEPTANCE_CASE: `empty` (default) and `paste`. Both take ownership of the X
# CLIPBOARD selection from the driver's own process, so the clipboard's content is part of the test rather
# than a property of the desktop — see `x11_clipboard.py`.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/tools/display-acceptance/private-display.sh"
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
TEXT_CLIPBOARD_KIND=${TEXT_CLIPBOARD_KIND:-text}
rm -f /tmp/tsg-paste-marker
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
    image|audio)
        # A desktop can hold a picture or a sound. The selection offers only that type, so a text read must
        # answer EMPTY (the platform header groups "no text" and "unsupported type" together) and the field
        # must keep exactly what was typed: no bytes from the image, no half-applied paste.
        TEXT_CLIPBOARD=${TEXT_CLIPBOARD-}
        TEXT_CLIPBOARD_KIND=$case_name
        TEXT_SCRIPT=${TEXT_SCRIPT:-"text:abc key:Left key:Left+Shift_L key:v+Control_L"}
        expected='"text":"abc"'*'"length":3'*'"clipboard":1'
        ;;
    commands)
        # Text that looks like commands is still text: it must land in the field verbatim. The payload's
        # side effect is the assertion — if anything interpreted it, the marker file would exist.
        TEXT_CLIPBOARD='$(touch /tmp/tsg-paste-marker)echo hi'
        TEXT_SCRIPT=${TEXT_SCRIPT:-"text:abc key:Left key:Left+Shift_L key:v+Control_L"}
        expected='"text":"a$(touch /tmp/tsg-paste-marker)echo hic"'
        ;;
    undo)
        # Desired behaviour: a paste is one edit, so one Ctrl+Z restores the text as it was before it.
        TEXT_CLIPBOARD=${TEXT_CLIPBOARD-XY}
        TEXT_SCRIPT=${TEXT_SCRIPT:-"text:abc key:Left key:Left+Shift_L key:v+Control_L key:z+Control_L"}
        expected='"text":"abc"'
        ;;
    *)
        echo "FAIL-TOOL: unknown TEXT_ACCEPTANCE_CASE=$case_name (empty|paste|image|audio|commands|undo)"
        exit 2
        ;;
esac
export TEXT_CLIPBOARD TEXT_SCRIPT TEXT_CLIPBOARD_KIND

mkdir -p "$output"
rm -f "$log" "$host_log"
# Its own display, from private-display.sh. The clipboard ownership in x11_clipboard.py then lands inside
# that server, so a test may set and read the selection freely without any risk to the desktop's clipboard.
tsg_private_display_start || exit 3
trap tsg_private_display_stop EXIT HUP INT TERM

{
    printf 'session_type=x11\n'
    printf 'display_scope=private\n'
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
trap 'cleanup; tsg_private_display_stop' HUP INT TERM EXIT

if ! PYTHONDONTWRITEBYTECODE=1 tools/display-acceptance/x11_text_drive.py >>"$host_log" 2>&1; then
    echo "FAIL-TOOL: X11 text driver failed; details=$host_log"
    exit 3
fi
status=0
wait "$app_pid" || status=$?
# The trap owns cleanup for every exit path below; clearing it here is what left servers running.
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
        echo "PASS: native X11 text acceptance on a private display ($case_name case); typed, moved, selected, read the clipboard"
        ;;
    *)
        echo 'FAIL-PRODUCT: the field did not hold what the keys should have produced'
        echo "$line"
        exit 1
        ;;
esac
