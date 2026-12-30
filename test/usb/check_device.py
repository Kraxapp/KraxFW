"""Opt-in Cardputer-Adv regression test. No OTA, WiFi changes or device data logs."""
import argparse
import base64
import json
from pathlib import Path
import secrets
import subprocess
import time
import zlib

import serial


class Board:
    def __init__(self, port):
        self.port = port
        self.uid = None

    def request(self, op, *, error=None, **args):
        if self.uid:
            args.setdefault("target", self.uid)
        line = json.dumps(dict(v=1, op=op, **args), separators=(",", ":"))
        self.port.write((line + "\n").encode())
        end = time.monotonic() + 6
        buf = b""
        while time.monotonic() < end:
            buf += self.port.readline()
            if not buf.endswith(b"\n"):
                continue
            raw, buf = buf.strip(), b""
            if not raw.startswith(b"{"):
                continue
            try:
                reply = json.loads(raw)
            except ValueError:
                continue
            if reply.get("v") != 1 or reply.get("op", op) != op or "ok" not in reply:
                continue
            if reply.get("error") != error or reply["ok"] != (error is None):
                raise RuntimeError(f'{op} expected {error or "ok"}, got {reply.get("error", "ok")}')
            return reply
        raise TimeoutError(op)

    def catalog(self):
        files = {}
        while True:
            page = self.request("addon_list", offset=len(files))
            assert page["offset"] == len(files)
            for item in page["addons"]:
                assert item["slug"] not in files
                files[item["slug"]] = (item["size"], item["crc32"])
            if not page["has_more"]:
                assert page["total"] == len(files)
                return files
            assert page["addons"]

    def upload(self, slug, fixture, failure=None):
        data = bytearray(base64.b64decode(fixture["bytes"]))
        if failure == "invalid_kbc":
            data[0] = 0
        crc = zlib.crc32(data) ^ int(failure == "crc32_mismatch")
        begin = self.request("addon_begin", slug=slug, size=len(data), ext="kbc")
        assert begin["slug"] == slug and begin["max_chunk"] == 1024
        for offset in range(0, len(data), 1024):
            chunk = data[offset:offset + 1024]
            args = dict(offset=offset, data=base64.b64encode(chunk).decode(), slug=slug)
            ack = self.request("addon_chunk", **args)
            assert ack["bytes"] == offset + len(chunk)
            if not offset:
                self.request("addon_chunk", **args, error="offset_mismatch")
        if failure == "abort":
            self.request("addon_abort", slug=slug)
            return
        checksum = f"{crc:08x}"
        ack = self.request("addon_commit", slug=slug, crc32=checksum, error=failure)
        if not failure:
            assert ack["slug"] == slug and ack["bytes"] == len(data) and ack["crc32"] == checksum
        return len(data), checksum

    def check_vm(self, slug, program, visits=1):
        session = secrets.randbelow(0xFFFFFFFE) + 1
        pc = program.get("pc", 65535)
        self.request("addon_run", slug=slug, session=session, breakpoint=pc)
        try:
            end = time.monotonic() + 4
            while time.monotonic() < end:
                status = self.request("debug", session=session, cmd="status")
                if status["paused"] or status["fault"]:
                    break
                time.sleep(0.04)
            else:
                raise TimeoutError("VM did not hit breakpoint or instruction limit")
            assert status["session"] == session
            if pc == 65535:
                assert status["fault"] == "Gas limit"
                return
            assert status["paused"] and status["pc"] == pc and not status["fault"]
            state = self.request("hello")
            assert state["vm_active"] and state["vm_paused"]
            for var in program["expected"]:
                actual = self.request("debug", session=session, cmd="global", slot=var["slot"])
                expected = str(visits) if var["name"] in ("read", "visits") else var["value"]
                assert actual["value"] == expected, var["name"]
            self.request("addon_del", slug=slug, error="addon_running")
            self.request("debug", session=session, cmd="continue")
        finally:
            self.request("debug", session=session, cmd="stop")
            assert not self.request("hello")["vm_active"]


def exercise(board):
    programs = json.loads(subprocess.check_output([
        "node", "--experimental-strip-types", str(Path(__file__).with_name("programs.mjs"))
    ]))
    before = board.catalog()
    slug = "qa-" + secrets.token_hex(12)
    if slug in before:
        raise RuntimeError("Unexpected test name collision")
    try:
        version = board.upload(slug, programs["stress"])
        assert board.catalog()[slug] == version
        for error in ("abort", "crc32_mismatch", "invalid_kbc", "missing_entrypoint"):
            board.upload(slug, programs["library"], error)
            assert board.catalog()[slug] == version
        board.upload(slug, programs["underflow"], "kbc_stack_underflow")
        assert board.catalog()[slug] == version
        board.check_vm(slug, programs["stress"])
        board.check_vm(slug, programs["stress"], 2)
        for name in ("reload", "limit", "draw"):
            assert board.upload(slug, programs[name]) == board.catalog()[slug]
            board.check_vm(slug, programs[name], 3)
    finally:
        board.request("addon_abort", slug=slug)
        board.request("addon_del", slug=slug)
        assert before == board.catalog()
    print("Upload, preservation, stack validation, VM parity, draw breakpoint, storage and gas tests passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--exercise", action="store_true", help="Install, run and remove a temporary test add-on")
    args = parser.parse_args()
    if not __debug__:
        parser.error("Run with assertions enabled")
    with serial.Serial(args.port, 115200, timeout=0.25, write_timeout=3) as port:
        time.sleep(0.3)
        port.write(b"\n")
        board = Board(port)
        hello = board.request("hello")
        assert hello["board"] == "cardputer-adv" and hello["hw_uid"]
        print("Firmware", hello["fw_version"], "slot", hello.get("ota_slot"), "state", hello.get("ota_state"))
        if args.exercise:
            assert all(hello.get(k) for k in ("boot_ok", "fs_ready", "supports_target", "supports_debug"))
            assert hello["transfer"] == "idle" and not hello["vm_active"]
            assert len(hello["elf_sha256"]) == 64
            board.uid = hello["hw_uid"]
            board.request("hello", target="wrong", error="wrong_device")
            exercise(board)


if __name__ == "__main__":
    main()
