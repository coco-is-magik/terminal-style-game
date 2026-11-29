#!/usr/bin/env python3
"""Check that the application as launched presents a real, drawing window, and optionally type into it.

The point of this file is the *launch*, not the harness: it works on whatever is already on the display,
so the check runs the same binary `make run` runs (`./build/ascii-fps --mode raycast`) instead of a
harness-only mode. If the canonical launch cannot produce a window with pixels in it, this fails — which
is the failure a person would meet typing `make run` themselves.

It is deliberately a thin, reusable tool: window lookup, geometry, capture and one keystroke, each
optional. Later compatibility checks (drag, resize, tiling, fullscreen) add a flag here rather than a new
copy of the X plumbing.
"""

from __future__ import annotations

import argparse
import ctypes
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from x11_drive import X11Driver  # noqa: E402  (path is set up above)
from x11_text_drive import Typist  # noqa: E402  (reuse the input plumbing rather than duplicate it)


def geometry(driver: X11Driver, window: int) -> tuple[int, int]:
    x = ctypes.c_int()
    y = ctypes.c_int()
    width = ctypes.c_uint()
    height = ctypes.c_uint()
    border = ctypes.c_uint()
    depth = ctypes.c_uint()
    root = ctypes.c_ulong()
    driver.x11.XGetGeometry.argtypes = [
        ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int),
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
        ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
    ]
    driver.x11.XGetGeometry(driver.display, window, ctypes.byref(root), ctypes.byref(x),
                            ctypes.byref(y), ctypes.byref(width), ctypes.byref(height),
                            ctypes.byref(border), ctypes.byref(depth))
    return int(width.value), int(height.value)


def unique_colours(path: Path) -> int:
    """Distinct colours in a capture — the cheap, renderer-agnostic proof that something was drawn.

    Nothing here identifies *which* renderer produced the pixels: a blank window of any kind has one
    colour, and any drawn frame has more. Asserting on that keeps the check portable across machines
    whose SDL chooses differently.
    """
    result = subprocess.run(
        ["convert", str(path), "-format", "%k", "info:"],
        check=False, capture_output=True, text=True,
    )
    if result.returncode != 0:
        raise RuntimeError(f"cannot count colours in {path}: {result.stderr.strip()}")
    return int(result.stdout.strip())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--title", default="ASCII FPS Prototype")
    parser.add_argument("--deadline", type=float, default=10.0)
    parser.add_argument("--capture", type=Path, default=None)
    parser.add_argument("--min-colours", type=int, default=2)
    parser.add_argument("--key", default=None, help="one keysym name to tap after the capture")
    parser.add_argument("--min-width", type=int, default=64)
    parser.add_argument("--min-height", type=int, default=48)
    parser.add_argument("--settle", type=float, default=3.0,
                        help="seconds to keep capturing until the window draws something")
    args = parser.parse_args()

    driver = X11Driver()
    try:
        window = driver.find_window(args.title, time.monotonic() + args.deadline)
        width, height = geometry(driver, window)
        print(f"window={window:#x} width={width} height={height}")
        if width < args.min_width or height < args.min_height:
            print(f"FAIL-PRODUCT: window too small ({width}x{height})", file=sys.stderr)
            return 1
        if args.capture is not None:
            # A window exists before its first frame does, so a single capture can catch a blank buffer and
            # report "nothing was drawn" about an application that is drawing perfectly well. Poll until the
            # frame has content, and fail only if it never does — that way the check distinguishes a slow
            # first frame from a window that never draws.
            deadline = time.monotonic() + args.settle
            colours = 0
            while True:
                capture = subprocess.run(
                    ["import", "-window", hex(window), str(args.capture)],
                    check=False, capture_output=True, text=True,
                )
                if capture.returncode != 0:
                    print(f"FAIL-TOOL: capture failed: {capture.stderr.strip()}", file=sys.stderr)
                    return 3
                colours = unique_colours(args.capture)
                if colours >= args.min_colours or time.monotonic() >= deadline:
                    break
                time.sleep(0.2)
            print(f"capture={args.capture} distinct_colours={colours}")
            if colours < args.min_colours:
                print(f"FAIL-PRODUCT: nothing was drawn ({colours} colour(s))", file=sys.stderr)
                return 1
        if args.key:
            driver.x11.XSetInputFocus(driver.display, window, 1, 0)
            driver.x11.XRaiseWindow(driver.display, window)
            driver.x11.XFlush(driver.display)
            Typist(driver).tap(args.key)
            print(f"key={args.key}")
        return 0
    finally:
        driver.close()


if __name__ == "__main__":
    raise SystemExit(main())
