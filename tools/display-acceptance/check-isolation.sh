#!/bin/sh
# Fail if a display-facing check stops containing itself.
#
# The rule this enforces is the one that was broken before: a check may open windows and take the
# clipboard, but only inside a display it created. So every `run-*.sh` here must source
# `private-display.sh` and call `tsg_private_display_start`, and must not carry the old precondition
# that quietly required the person's own DISPLAY.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
status=0

for script in "$root"/tools/display-acceptance/run-*.sh; do
    name=${script##*/}
    if ! grep -qE '^[[:space:]]*\.[[:space:]]+.*private-display\.sh' "$script"; then
        echo "FAIL: $name does not source private-display.sh"
        status=1
    fi
    if ! grep -q 'tsg_private_display_start' "$script"; then
        echo "FAIL: $name never starts a private display"
        status=1
    fi
    if grep -q 'DISPLAY is unset' "$script"; then
        echo "FAIL: $name still requires the ambient DISPLAY"
        status=1
    fi
done

# xclip/xsel may only be used to *read* the session clipboard as evidence, never to set it. A write would
# put test content in front of the person using the machine.
for script in "$root"/tools/display-acceptance/*.sh; do
    name=${script##*/}
    if grep -nE 'xclip|xsel' "$script" | grep -vE '^\s*[0-9]+:\s*#' | grep -qE '(^|[^-])-(i|in|input)|xclip -o?[^ ]* -t'; then
        echo "FAIL: $name writes to a selection"
        status=1
    fi
done

if [ "$status" -eq 0 ]; then
    echo 'PASS: display-facing checks create their own display and leave the ambient one alone'
fi
exit "$status"
