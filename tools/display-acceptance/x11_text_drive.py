#!/usr/bin/env python3
"""Type into the text-acceptance window through XTest.

This is the native half of the text path that no headless test can reach: real X11 key events, delivered to a
real SDL window, feeding the real editor host. The application prints one JSON line when its run ends; the
runner script asserts on it, so this script's job is only to type.

It reuses `x11_drive.py`'s X11 plumbing instead of duplicating 250 lines of ctypes — the window lookup, the
focus handling and the XTest bindings are already there and already proven.
"""

from __future__ import annotations

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from x11_drive import X11Driver  # noqa: E402  (path is set up above)
from x11_clipboard import ClipboardOwner  # noqa: E402


class Typist:
    def __init__(self, driver: X11Driver) -> None:
        self.driver = driver
        self.x11 = driver.x11
        self.xtst = driver.xtst
        self.display = driver.display

    def _keycode(self, name: str) -> int:
        keysym = self.x11.XStringToKeysym(name.encode())
        if not keysym:
            raise RuntimeError(f"no keysym for {name!r}")
        keycode = self.x11.XKeysymToKeycode(self.display, keysym)
        if keycode == 0:
            raise RuntimeError(f"no keycode for {name!r}")
        return keycode

    def tap(self, name: str, modifiers: tuple[str, ...] = ()) -> None:
        """Press and release `name` while `modifiers` are held, with the timing a person has.

        The pauses matter and are not politeness: `input_process` reads `SDL_GetModState()` when it polls, so a
        modifier that is pressed and released inside one flush is *never observed held* — Shift+Left would arrive
        as a plain Left and Ctrl+V as the letter `v`. Found by running it: the field got "bc" with the caret at 0
        instead of the selection this script meant to make.
        """
        codes = [self._keycode(modifier) for modifier in modifiers]
        for code in codes:
            self.xtst.XTestFakeKeyEvent(self.display, code, 1, 0)
        if codes:
            self.x11.XFlush(self.display)
            time.sleep(0.10)
        code = self._keycode(name)
        self.xtst.XTestFakeKeyEvent(self.display, code, 1, 0)
        self.xtst.XTestFakeKeyEvent(self.display, code, 0, 0)
        self.x11.XFlush(self.display)
        time.sleep(0.10)
        for code in reversed(codes):
            self.xtst.XTestFakeKeyEvent(self.display, code, 0, 0)
        if codes:
            self.x11.XFlush(self.display)
            time.sleep(0.10)

    def type_text(self, text: str) -> None:
        for character in text:
            self.tap(character)


def main() -> int:
    if len(sys.argv) != 1:
        print("usage: x11_text_drive.py", file=sys.stderr)
        return 2
    # The key script comes from the runner so a failure can be narrowed down without editing this file:
    # `TEXT_SCRIPT="text:abc key:Left key:Left+Shift_L"`, where a key is `name` or `name+Modifier+…`.
    script = os.environ.get(
        "TEXT_SCRIPT",
        "text:abc key:Left key:Left+Shift_L key:v+Control_L key:BackSpace",
    )
    driver = X11Driver()
    # Taking the selection is what makes the paste assertion hermetic: without it, Ctrl+V reads whatever
    # the desktop's clipboard holds, and the run reports the host's state as a product result.
    owner = None
    clipboard_payload = os.environ.get("TEXT_CLIPBOARD")
    try:
        window = driver.find_window("ASCII FPS Prototype", time.monotonic() + 10.0)
        print(f"x11_text_window_id={hex(window)}", file=sys.stderr, flush=True)
        driver.x11.XSetInputFocus(driver.display, window, 1, 0)
        driver.x11.XRaiseWindow(driver.display, window)
        driver.x11.XFlush(driver.display)
        time.sleep(0.8)

        typist = Typist(driver)
        if clipboard_payload is not None:
            owner = ClipboardOwner(clipboard_payload, os.environ.get("TEXT_CLIPBOARD_KIND", "text"))
            owner.start()
            print(f"x11_clipboard_owned={owner.window:#x} kind={owner.kind} "
                  f"bytes={len(owner.payload)}", file=sys.stderr, flush=True)
        for token in script.split():
            if token.startswith("text:"):
                typist.type_text(token[len("text:"):])
            elif token.startswith("key:"):
                parts = token[len("key:"):].split("+")
                typist.tap(parts[0], tuple(parts[1:]))
            else:
                raise RuntimeError(f"unrecognised script token: {token!r}")
        time.sleep(0.6)
    finally:
        if owner is not None:
            owner.stop()
        driver.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
