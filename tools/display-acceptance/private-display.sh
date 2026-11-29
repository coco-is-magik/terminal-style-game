# private-display.sh — give a test its own X server, so nothing it does reaches the desktop.
#
# Sourced by the display-facing checks:
#
#     . "$(dirname -- "$0")/private-display.sh"
#     tsg_private_display_start || exit 3
#     trap tsg_private_display_stop EXIT
#
# What it guarantees, and why each part is needed:
#
#   * A display number that is **not** the one the person at the machine is using. It is chosen by
#     probing for a free number and passed to Xvfb explicitly, so the ambient `DISPLAY` is never read,
#     inherited or acted on. A test that cannot get its own server fails (`exit 3`) rather than quietly
#     running against the session.
#   * Its own `XAUTHORITY` with a fresh cookie, so other clients on the machine cannot connect to the
#     test's server even if they guess the number, and the test cannot be disturbed by them.
#   * `-nolisten tcp`: no socket off the machine.
#   * No window manager. The tests that use this look for the application's window directly; requiring a
#     WM would make the suite depend on which WM a machine happens to run, which is the same portability
#     mistake as depending on a renderer.
#
# The server is killed by `tsg_private_display_stop`, which also removes the temporary authority file.
# `TSG_PRIVATE_DISPLAY=1` is exported so helpers (the X11 driver) know they may accept unmanaged windows.

TSG_PRIVATE_DISPLAY_WIDTH=${TSG_PRIVATE_DISPLAY_WIDTH:-1920}
TSG_PRIVATE_DISPLAY_HEIGHT=${TSG_PRIVATE_DISPLAY_HEIGHT:-1080}
TSG_PRIVATE_DISPLAY_TMP=""
TSG_PRIVATE_DISPLAY_PID=""
TSG_PRIVATE_DISPLAY_NUMBER=""

# A display number is free when no server is listening on it *and* no lock or socket is left behind. Both
# halves matter: a stale lock with no server is as much of a leftover as a live server, and it is exactly
# what a previous run that failed to clean up leaves.
tsg_private_display_is_free() {
    _n=$1
    [ -e "/tmp/.X11-unix/X$_n" ] && return 1
    [ -e "/tmp/.X$_n-lock" ] && return 1
    if xdpyinfo -display ":$_n" >/dev/null 2>&1; then
        return 1
    fi
    return 0
}

tsg_private_display_start() {
    if ! command -v Xvfb >/dev/null 2>&1; then
        echo 'FAIL-MISSING-TOOL: reason=Xvfb'
        return 3
    fi
    if ! command -v xauth >/dev/null 2>&1; then
        echo 'FAIL-MISSING-TOOL: reason=xauth'
        return 3
    fi
    if ! command -v xdpyinfo >/dev/null 2>&1; then
        echo 'FAIL-MISSING-TOOL: reason=xdpyinfo'
        return 3
    fi

    TSG_PRIVATE_DISPLAY_TMP=$(mktemp -d "${TMPDIR:-/tmp}/tsg-display.XXXXXX") || return 3
    number=90
    while [ "$number" -lt 130 ]; do
        if tsg_private_display_is_free "$number"; then
            break
        fi
        echo "note: display :$number is in use or has leftovers; trying the next one"
        number=$((number + 1))
    done
    if [ "$number" -ge 130 ]; then
        echo 'FAIL-MISSING-TOOL: reason=no-free-display-number'
        rm -rf "$TSG_PRIVATE_DISPLAY_TMP"
        return 3
    fi
    TSG_PRIVATE_DISPLAY_NUMBER=$number

    XAUTHORITY=$TSG_PRIVATE_DISPLAY_TMP/Xauthority
    export XAUTHORITY
    cookie=$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')
    if ! xauth -f "$XAUTHORITY" add ":$number" MIT-MAGIC-COOKIE-1 "$cookie" >/dev/null 2>&1; then
        echo 'FAIL-MISSING-TOOL: reason=xauth-cookie'
        rm -rf "$TSG_PRIVATE_DISPLAY_TMP"
        return 3
    fi

    Xvfb ":$number" -auth "$XAUTHORITY" -screen 0 "${TSG_PRIVATE_DISPLAY_WIDTH}x${TSG_PRIVATE_DISPLAY_HEIGHT}x24" \
        -nolisten tcp >"$TSG_PRIVATE_DISPLAY_TMP/xvfb.log" 2>&1 &
    TSG_PRIVATE_DISPLAY_PID=$!

    DISPLAY=":$number"
    export DISPLAY
    TSG_PRIVATE_DISPLAY=1
    export TSG_PRIVATE_DISPLAY

    attempt=0
    while [ "$attempt" -lt 100 ]; do
        if xdpyinfo >/dev/null 2>&1; then
            echo "private_display=$DISPLAY pid=$TSG_PRIVATE_DISPLAY_PID"
            return 0
        fi
        if ! kill -0 "$TSG_PRIVATE_DISPLAY_PID" 2>/dev/null; then
            echo 'FAIL-MISSING-TOOL: reason=xvfb-exited'
            cat "$TSG_PRIVATE_DISPLAY_TMP/xvfb.log" 2>/dev/null
            rm -rf "$TSG_PRIVATE_DISPLAY_TMP"
            return 3
        fi
        sleep 0.1
        attempt=$((attempt + 1))
    done
    echo 'FAIL-MISSING-TOOL: reason=xvfb-not-ready'
    return 3
}

tsg_private_display_stop() {
    _number=${TSG_PRIVATE_DISPLAY_NUMBER:-}
    if [ -n "${TSG_PRIVATE_DISPLAY_PID:-}" ]; then
        if kill -0 "$TSG_PRIVATE_DISPLAY_PID" 2>/dev/null; then
            kill "$TSG_PRIVATE_DISPLAY_PID" 2>/dev/null || true
            wait "$TSG_PRIVATE_DISPLAY_PID" 2>/dev/null || true
        fi
        TSG_PRIVATE_DISPLAY_PID=""
    fi
    if [ -n "${TSG_PRIVATE_DISPLAY_TMP:-}" ]; then
        rm -rf "$TSG_PRIVATE_DISPLAY_TMP"
        TSG_PRIVATE_DISPLAY_TMP=""
    fi
    # Wait for the server's own socket and lock to go, then say whether the display is genuinely free. The
    # caller decides what a failure means; this returns non-zero so a test that leaks a display is visible.
    if [ -n "$_number" ]; then
        _attempt=0
        while [ "$_attempt" -lt 50 ]; do
            if tsg_private_display_is_free "$_number"; then
                TSG_PRIVATE_DISPLAY_NUMBER=""
                return 0
            fi
            sleep 0.1
            _attempt=$((_attempt + 1))
        done
        echo "FAIL: display :$_number is still in use after cleanup" >&2
        TSG_PRIVATE_DISPLAY_NUMBER=""
        return 1
    fi
    return 0
}
