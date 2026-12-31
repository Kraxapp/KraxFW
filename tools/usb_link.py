"""Small synchronous KraxFW USB CDC client. No automatic port selection or retries."""
import json
import re
import sys
import time
from contextlib import contextmanager


def configure_cli_output():
    """Keep redirected diagnostics and measurements readable on legacy Windows code pages."""
    for stream in (sys.stdout, sys.stderr):
        if not stream.isatty():
            stream.reconfigure(encoding="utf-8", errors="backslashreplace")


class BoardError(RuntimeError):
    """The device rejected a command, or the reply was inconsistent."""


def unique_fields(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError("Duplicate JSON field")
    return result


class Link:
    def __init__(self, port, uid=None):
        self.port = port
        self.uid = uid

    def request(self, op, *, error=None, timeout=6, **fields):
        if self.uid:
            if "target" in fields and fields["target"] != self.uid:
                raise BoardError("Cannot override the selected Cardputer")
            fields["target"] = self.uid
        line = json.dumps(dict(v=1, op=op, **fields), separators=(",", ":")).encode() + b"\n"
        if len(line) > 2048:
            raise ValueError("USB command exceeds the firmware buffer")
        if self.port.write(line) != len(line):
            raise OSError("Short USB write")

        end = time.monotonic() + timeout
        buf = bytearray()
        while time.monotonic() < end:
            buf.extend(self.port.read_until(b"\n", size=8193 - len(buf)))
            if len(buf) > 8192:
                raise BoardError("USB reply too long")
            if not buf.endswith(b"\n"):
                continue
            raw = buf.strip()
            buf.clear()
            if not raw.startswith(b"{"):
                continue  # boot log
            try:
                reply = json.loads(raw, object_pairs_hook=unique_fields)
            except (json.JSONDecodeError, UnicodeDecodeError):
                continue
            except (ValueError, RecursionError) as exc:
                raise BoardError("Invalid USB JSON object") from exc
            if not isinstance(reply, dict) or reply.get("op", op) != op or "ok" not in reply:
                continue
            if type(reply.get("v")) is not int or reply["v"] != 1:
                raise BoardError("Invalid USB protocol version")
            expect_success = error is None
            if reply.get("error") != error or reply["ok"] is not expect_success:
                code = reply.get("error")
                if not isinstance(code, str) or not re.fullmatch(r"[a-z0-9_]{1,48}", code):
                    code = "unexpected_reply"
                raise BoardError(f"{op}: {code}")
            return reply
        raise TimeoutError(f"USB timeout during {op}")

    def identify(self, timeout=5):
        hello = self.request("hello", timeout=timeout)
        uid = hello.get("hw_uid")
        if (hello.get("op") != "hello" or hello.get("board") != "cardputer-adv"
                or not isinstance(uid, str) or not re.fullmatch(r"[0-9a-fA-F]{12}", uid)):
            raise BoardError("Expected KraxFW with a Cardputer-Adv hardware ID")
        if self.uid and uid.upper() != self.uid.upper():
            raise BoardError("A different Cardputer is connected")
        self.uid = uid
        return hello

    def catalog(self):
        files = {}
        total = None
        while True:
            page = self.request("addon_list", offset=len(files))
            items = page.get("addons")
            if total is None:
                total = page.get("total")
            if (page.get("op") != "addon_list" or type(page.get("total")) is not int
                    or not 0 <= total <= 8192 or page["total"] != total
                    or type(page.get("offset")) is not int or page["offset"] != len(files)
                    or not isinstance(items, list) or len(items) > 8):
                raise BoardError("Inconsistent add-on catalogue")
            for item in items:
                if not isinstance(item, dict):
                    raise BoardError("Invalid catalogue entry")
                slug, size, crc = item.get("slug"), item.get("size"), item.get("crc32")
                if (item.get("ext") != "kbc" or not isinstance(slug, str)
                        or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{1,39}", slug) or slug in files
                        or type(size) is not int or not 0 <= size <= 0x1e0000
                        or not isinstance(crc, str) or not re.fullmatch(r"[0-9a-fA-F]{8}", crc)):
                    raise BoardError("Invalid or duplicate catalogue entry")
                files[slug] = (size, crc.lower())
            if page.get("has_more") is False and total == len(files):
                return files
            if page.get("has_more") is not True or not items or len(files) >= total:
                raise BoardError("Incomplete add-on catalogue")


@contextmanager
def connect(name, uid=None):
    try:
        import serial
    except ImportError as exc:
        raise BoardError("Use the PlatformIO Python environment or install pyserial") from exc
    with serial.Serial(name, 115200, timeout=0.15, write_timeout=3) as port:
        time.sleep(0.25)
        port.reset_input_buffer()
        port.write(b"\n")
        yield Link(port, uid)
