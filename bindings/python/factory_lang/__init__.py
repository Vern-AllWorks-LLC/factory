"""Use Factory programs from Python.

    import factory_lang

    shop = factory_lang.load("shop.fact")
    shop.host["price"] = lambda sku: 25
    shop.call("total", lines=[{"sku": "bolt", "count": 4}])   # {"Ok": 100}

Values are what the json module makes of them. Authority is granted for one
call at a time: shop.call("read", {"path": "a.txt"}, options={"allow_read": "."}).

Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""

import ctypes
import json
import os
import sys
from ctypes.util import find_library
from pathlib import Path

__all__ = ["Fault", "Program", "ProgramError", "Refused", "load", "loads", "version"]


def _open():
    name = {"win32": "factory.dll", "darwin": "libfactory.dylib"}.get(sys.platform, "libfactory.so")
    for candidate in (os.environ.get("FACTORY_LIBRARY"), Path(__file__).with_name(name), find_library("factory")):
        if candidate and (os.path.exists(candidate) or candidate == find_library("factory")):
            return ctypes.CDLL(str(candidate))
    raise ImportError(f"{name} was not found beside this module; set FACTORY_LIBRARY to its path")


_lib = _open()
_CALLBACK = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_void_p)
for _name, _result, _arguments in [
    ("factory_version", ctypes.c_char_p, []),
    ("factory_load_file", ctypes.c_void_p, [ctypes.c_char_p]),
    ("factory_load_text", ctypes.c_void_p, [ctypes.c_char_p] * 3),
    ("factory_unload", None, [ctypes.c_void_p]),
    ("factory_ok", ctypes.c_int, [ctypes.c_void_p]),
    ("factory_diagnostics", ctypes.c_char_p, [ctypes.c_void_p]),
    ("factory_schema", ctypes.c_char_p, [ctypes.c_void_p]),
    ("factory_free", None, [ctypes.c_void_p]),
    ("factory_call_with", ctypes.c_void_p, [ctypes.c_void_p] + [ctypes.c_char_p] * 3 + [_CALLBACK, ctypes.c_void_p]),
    ("factory_reply_ok", None, [ctypes.c_void_p, ctypes.c_char_p]),
    ("factory_reply_error", None, [ctypes.c_void_p, ctypes.c_char_p]),
]:
    getattr(_lib, _name).restype = _result
    getattr(_lib, _name).argtypes = _arguments


class ProgramError(Exception):
    """The program has errors. `diagnostics` lists them."""

    def __init__(self, diagnostics):
        errors = [d for d in diagnostics if d.get("severity") == "error"]
        super().__init__("; ".join(f"{d.get('code')}: {d.get('message')}" for d in errors))
        self.diagnostics = diagnostics


class Fault(Exception):
    """The function faulted. `kind` names the fault, and `answer` has the details."""

    def __init__(self, answer):
        super().__init__(f"{answer['fault']['kind']}: {answer['fault']['message']}")
        self.kind = answer["fault"]["kind"]
        self.answer = answer


class Refused(Exception):
    """The call could not be made, for example because authority was missing."""

    def __init__(self, answer):
        super().__init__(answer["error"]["message"])
        self.kind = answer["error"]["kind"]


def _text(value):
    data = value.encode() if isinstance(value, str) else os.fsencode(value)
    if b"\0" in data:
        raise ValueError("the text contains U+0000")
    return data


def _json(value):
    return json.dumps(value, ensure_ascii=False, allow_nan=False).encode()


class Program:
    """A loaded program. `host` maps the names of its foreign functions to
    Python functions, which get the arguments by name."""

    def __init__(self, handle):
        self._handle = handle
        diagnostics = json.loads(_lib.factory_diagnostics(handle))
        if not _lib.factory_ok(handle):
            raise ProgramError(diagnostics)
        self.diagnostics = diagnostics
        self.schema = json.loads(_lib.factory_schema(handle))
        self.host = {}
        self._callback = _CALLBACK(self._answer)

    def __del__(self):
        if getattr(self, "_handle", None):
            _lib.factory_unload(self._handle)
            self._handle = None

    def _answer(self, _context, function, arguments, reply):
        name = function.decode()
        try:
            if name not in self.host:
                raise LookupError(f"the host has no function `{name}`")
            _lib.factory_reply_ok(reply, _json(self.host[name](**json.loads(arguments))))
        except Exception as e:  # it becomes an Err in the program
            _lib.factory_reply_error(reply, (str(e) or type(e).__name__).replace("\0", " ").encode(errors="replace"))

    def run(self, function, arguments=None, options=None, **named):
        """The whole answer: result, stdout, stderr, effects and steps."""
        callback = self._callback if self.host else _CALLBACK()
        text = _lib.factory_call_with(
            self._handle, _text(function), _json({**(arguments or {}), **named}), _json(options or {}), callback, None)
        try:
            answer = json.loads(ctypes.string_at(text))
        finally:
            _lib.factory_free(text)
        if "error" in answer:
            raise Refused(answer)
        if not answer["ok"]:
            raise Fault(answer)
        return answer

    def call(self, function, arguments=None, options=None, **named):
        """Call a function and return its result."""
        return self.run(function, arguments, options, **named)["result"]


def load(path):
    """Load a program from a file."""
    return Program(_lib.factory_load_file(_text(path)))


def loads(text, name="program.fact", modules=None):
    """Load a program from text. `modules` maps import paths to texts."""
    return Program(_lib.factory_load_text(_text(name), _text(text), _json(modules or {})))


def version():
    return _lib.factory_version().decode()
