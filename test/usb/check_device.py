"""Opt-in Cardputer-Adv regression test. No OTA, WiFi changes or device data logs."""
import argparse
from contextlib import contextmanager
from statistics import median
import base64
import json
from pathlib import Path
import secrets
import subprocess
import sys
import time
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from usb_link import Link, configure_cli_output


class Board(Link):
    def require_test_mode(self, hello):
        assert self.uid and self.uid == hello["hw_uid"]
        assert all(hello.get(k) for k in ("boot_ok", "fs_ready", "supports_target", "supports_debug"))
        assert hello["transfer"] == "idle" and not hello["vm_active"]
        assert len(hello["elf_sha256"]) == 64
        # A bound Link always addresses its own UID. Use a separate read-only
        # probe with a well-formed ID differing by one bit.
        other = f"{int(self.uid, 16) ^ 1:012X}"
        Link(self.port, other).request("hello", error="wrong_device")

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


def compile_fixtures(script):
    return json.loads(subprocess.check_output([
        "node", "--experimental-strip-types", str(Path(__file__).with_name(script))
    ]))


@contextmanager
def temporary_addon(board, programs):
    before = board.catalog()
    slug = "qa-" + secrets.token_hex(12)
    if slug in before:
        raise RuntimeError("Unexpected test name collision")
    images = [base64.b64decode(p["bytes"]) for p in programs.values()]
    known = {(len(data), f"{zlib.crc32(data):08x}") for data in images}
    try:
        yield slug
    finally:
        board.request("addon_abort", slug=slug)
        entry = board.catalog().get(slug)
        if entry:
            if entry not in known:
                raise RuntimeError("Test file changed on device, skipping deletion")
            board.request("addon_del", slug=slug)
        assert before == board.catalog()


def check_uploads(board, programs, slug):
    version = board.upload(slug, programs["stress"])
    assert board.catalog()[slug] == version
    for error in ("abort", "crc32_mismatch", "invalid_kbc", "missing_entrypoint"):
        board.upload(slug, programs["library"], error)
        assert board.catalog()[slug] == version
    board.upload(slug, programs["underflow"], "kbc_stack_underflow")
    assert board.catalog()[slug] == version


def exercise(board):
    programs = compile_fixtures("programs.mjs")
    with temporary_addon(board, programs) as slug:
        check_uploads(board, programs, slug)
        board.check_vm(slug, programs["stress"])
        board.check_vm(slug, programs["stress"], 2)
        for name in ("reload", "limit", "draw"):
            assert board.upload(slug, programs[name]) == board.catalog()[slug]
            board.check_vm(slug, programs[name], 3)
    print("Upload, preservation, stack validation, VM parity, draw breakpoint, storage and gas tests passed.")


def measure(board, slug, name, program, seconds):
    _, crc = board.upload(slug, program)
    session = secrets.randbelow(0xFFFFFFFE) + 1
    board.request("addon_run", slug=slug, session=session)

    def debug(cmd, **args):
        return board.request("debug", session=session, cmd=cmd, **args)

    samples, free = [], []
    try:
        time.sleep(0.45)
        start = time.monotonic()
        while True:
            status = debug("status")
            assert not status["fault"] and not status["paused"], status["fault"]
            hello = board.request("hello")
            assert hello["hw_uid"] == board.uid and hello["boot_ok"] and hello["vm_active"]
            assert hello["vm_peak_gas"] == program["gas"] and hello["vm_frame_us"] > 0
            samples.append(hello["vm_frame_us"])
            free.append(hello["heap_free"])
            if time.monotonic() - start >= seconds:
                break
            time.sleep(0.14 if seconds < 15 else 0.75)
        debug("pause")
        end = time.monotonic() + 2
        while not debug("status")["paused"]:
            if time.monotonic() >= end:
                raise TimeoutError("VM did not suspend")
            time.sleep(0.05)
        frames = int(debug("global", slot=program["slot"])["value"])
        assert frames > 0
        p90 = sorted(samples)[len(samples) * 9 // 10]
        print(f"{name} CRC {crc} · {frames} ticks · {len(samples)} samples · "
              f"median {median(samples):.1f} µs · p90 {p90} µs · max {max(samples)} µs · "
              f"heap {free[0]} → {free[-1]} B · stack min {hello['loop_stack_min']} B", flush=True)
    finally:
        debug("stop")
        assert not board.request("hello")["vm_active"]


def benchmark(board, seconds, soak):
    programs = compile_fixtures("benchmark.mjs")
    with temporary_addon(board, programs) as slug:
        for name, program in programs.items():
            if not soak or name == "mixed":
                measure(board, slug, name, program, seconds)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--benchmark", type=int, metavar="SECONDS", help="Run four temporary VM programs for SECONDS each")
    mode.add_argument("--soak", type=int, metavar="SECONDS", help="Run just the mixed workload")
    mode.add_argument("--exercise", action="store_true", help="Install, run and remove a temporary test add-on")
    args = parser.parse_args()
    duration = args.soak if args.soak is not None else args.benchmark
    if duration is not None and duration <= 0:
        parser.error("Provide a positive number of seconds")
    if not __debug__:
        parser.error("Run with assertions enabled")
    import serial
    with serial.Serial(args.port, 115200, timeout=0.25, write_timeout=3) as port:
        time.sleep(0.3)
        port.write(b"\n")
        board = Board(port)
        hello = board.identify()
        print("Firmware", hello["fw_version"], "slot", hello.get("ota_slot"), "state", hello.get("ota_state"))
        if args.exercise or duration is not None:
            board.require_test_mode(hello)
            if args.exercise:
                exercise(board)
            else:
                benchmark(board, duration, args.soak is not None)


if __name__ == "__main__":
    configure_cli_output()
    main()
