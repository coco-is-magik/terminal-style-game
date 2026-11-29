#!/usr/bin/env python3
"""Own the X CLIPBOARD selection, so the paste path can be tested against a *foreign* owner.

Why this exists: `run-x11-text.sh` presses Ctrl+V and asserts what the application did with the
clipboard. Until now that assertion depended on the clipboard being **empty**, which is a property of
the desktop the run happens on, not of the application — on a machine whose clipboard held a file path,
the run pasted that path and reported a product failure that was really the host's state.

A client cannot empty somebody else's selection (only the owner can disown it), but it *can* take
ownership: after `XSetSelectionOwner`, the application's `SDL_GetClipboardText` reaches this process
instead of the desktop's clipboard. That makes the paste test hermetic **and** turns it into the test
the platform-verification list asked for — "a foreign clipboard owner" — because the text now crosses a
process boundary through the X selection protocol.

The selection is served the way ICCCM clients expect: `TARGETS` returns what we can offer, string
targets return the UTF-8 bytes, and anything else is refused with `property = None` so the requestor can
fall back rather than hang.
"""

from __future__ import annotations

import ctypes
import ctypes.util
import threading

# Event codes from X11/X.h. Named here because ctypes has no header to read them from.
SELECTION_CLEAR = 29
SELECTION_REQUEST = 30
SELECTION_NOTIFY = 31

PROP_MODE_REPLACE = 0
CURRENT_TIME = 0


class _SelectionRequest(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p),
        ("owner", ctypes.c_ulong),
        ("requestor", ctypes.c_ulong),
        ("selection", ctypes.c_ulong),
        ("target", ctypes.c_ulong),
        ("property", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
    ]


class _SelectionNotify(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p),
        ("requestor", ctypes.c_ulong),
        ("selection", ctypes.c_ulong),
        ("target", ctypes.c_ulong),
        ("property", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
    ]


class _Event(ctypes.Union):
    """XEvent is a 192-byte union; only these two members are read."""

    _fields_ = [("selection_request", _SelectionRequest), ("selection_notify", _SelectionNotify),
                ("pad", ctypes.c_long * 24)]



class ClipboardOwner:
    """Take CLIPBOARD and answer requests for `text` until stopped or displaced."""

    def __init__(self, text: str) -> None:
        name = ctypes.util.find_library("X11")
        if not name:
            raise RuntimeError("X11 runtime library is unavailable")
        self.x11 = ctypes.CDLL(name)
        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        self.x11.XDefaultRootWindow.restype = ctypes.c_ulong
        self.x11.XCreateSimpleWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int,
                                                 ctypes.c_int, ctypes.c_uint, ctypes.c_uint,
                                                 ctypes.c_uint, ctypes.c_ulong, ctypes.c_ulong]
        self.x11.XCreateSimpleWindow.restype = ctypes.c_ulong
        self.x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
        self.x11.XInternAtom.restype = ctypes.c_ulong
        self.x11.XSetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong,
                                                ctypes.c_ulong]
        self.x11.XGetSelectionOwner.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        self.x11.XGetSelectionOwner.restype = ctypes.c_ulong
        self.x11.XNextEvent.argtypes = [ctypes.c_void_p, ctypes.POINTER(_Event)]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        self.x11.XChangeProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong,
                                             ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                             ctypes.c_char_p, ctypes.c_int]
        self.x11.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int,
                                        ctypes.c_long, ctypes.POINTER(_Event)]

        self.display = self.x11.XOpenDisplay(None)
        if not self.display:
            raise RuntimeError("cannot open DISPLAY")
        root = self.x11.XDefaultRootWindow(self.display)
        # An unmapped window is enough: ownership needs a window, not a visible one.
        self.window = self.x11.XCreateSimpleWindow(self.display, root, -10, -10, 1, 1, 0, 0, 0)
        if not self.window:
            raise RuntimeError("cannot create the selection-owner window")

        self.clipboard = self.x11.XInternAtom(self.display, b"CLIPBOARD", 0)
        self.targets = self.x11.XInternAtom(self.display, b"TARGETS", 0)
        self.utf8_string = self.x11.XInternAtom(self.display, b"UTF8_STRING", 0)
        self.text_atom = self.x11.XInternAtom(self.display, b"TEXT", 0)
        self.plain = self.x11.XInternAtom(self.display, b"STRING", 0)
        self.payload = text.encode("utf-8")

        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._serve, name="clipboard-owner", daemon=True)

    def start(self) -> None:
        self.x11.XSetSelectionOwner(self.display, self.clipboard, self.window, CURRENT_TIME)
        self.x11.XFlush(self.display)
        owner = self.x11.XGetSelectionOwner(self.display, self.clipboard)
        if owner != self.window:
            raise RuntimeError(f"selection ownership was refused (owner={owner:#x})")
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        # Disowning tells the next owner it has the selection; the thread is a daemon and exits with the
        # process, so a blocked XNextEvent here costs nothing.
        self.x11.XSetSelectionOwner(self.display, self.clipboard, 0, CURRENT_TIME)
        self.x11.XFlush(self.display)


    # -- serving ---------------------------------------------------------------------------------
    def _reply(self, request: _SelectionRequest) -> None:
        property_atom = request.property if request.property else request.target
        if request.target == self.targets:
            offered = (ctypes.c_ulong * 4)(self.targets, self.utf8_string, self.text_atom, self.plain)
            self.x11.XChangeProperty(self.display, request.requestor, property_atom,
                                     ctypes.c_ulong(4), 32, PROP_MODE_REPLACE,
                                     ctypes.cast(offered, ctypes.c_char_p), 4)
        elif request.target in (self.utf8_string, self.text_atom, self.plain):
            self.x11.XChangeProperty(self.display, request.requestor, property_atom, request.target,
                                     8, PROP_MODE_REPLACE, self.payload, len(self.payload))
        else:
            property_atom = 0
        notify = _Event()
        notify.selection_notify.type = SELECTION_NOTIFY
        notify.selection_notify.send_event = 1
        notify.selection_notify.display = self.display
        notify.selection_notify.requestor = request.requestor
        notify.selection_notify.selection = request.selection
        notify.selection_notify.target = request.target
        notify.selection_notify.property = property_atom
        notify.selection_notify.time = request.time
        self.x11.XSendEvent(self.display, request.requestor, 0, 0, ctypes.byref(notify))
        self.x11.XFlush(self.display)

    def _serve(self) -> None:
        while not self._stop.is_set():
            event = _Event()
            self.x11.XNextEvent(self.display, ctypes.byref(event))  # blocks until something arrives
            kind = event.selection_request.type
            if kind == SELECTION_REQUEST and event.selection_request.selection == self.clipboard:
                self._reply(event.selection_request)
            elif kind == SELECTION_CLEAR:
                self._stop.set()
