"""Drive the local updater through a fake serial port using the actual PlatformIO image."""
import base64
import io
import json
import os
import subprocess
from contextlib import contextmanager
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from pack_firmware import BUILD, make_archive, read_build, sha
from usb_link import BoardError, Link
from usb_update import read_package, run


class Port:
    """No device access. Keep the written bytes to check exact delivery and commit count."""

    def __init__(self, image):
        self.target = image
        self.uid = "010203040506"
        self.operation = []
        self.pending = b"boot log\n"
        self.data = bytearray()
        self.connected = 0
        self.fault = ""
        self.hello = dict(board="cardputer-adv", fw_version="0.2.2", elf_sha256="b" * 64, boot_ok=True,
                          ota_slot="app1", boot_slot="app1", ota_state="valid", hw_uid=self.uid,
                          supports_target=True, supports_offsets=True, supports_usb_ota=True, vm_active=False,
                          transfer="idle", fs_ready=True, image_format=1, ota_capacity=0x300000)

    @contextmanager
    def connect(self, name, uid=None):
        assert name == "TEST"
        self.connected += 1
        self.target_required = uid is not None
        if self.operation and self.operation[-1] == "ota_commit":
            assert uid == self.uid
            if self.fault == "port_busy" and self.connected == 2:
                raise OSError("Still rebooting")
        yield Link(self, uid)

    def write(self, data):
        assert data.endswith(b"\n") and len(data) <= 2048
        self.pending += self.respond(json.loads(data))
        return len(data)

    def read_until(self, sep, size):
        assert self.pending, "No response queued"
        # Fragment every reply, including inside the JSON key/value pairs.
        n = min(size, 37, self.pending.index(sep) + 1)
        result, self.pending = self.pending[:n], self.pending[n:]
        return result

    def respond(self, cmd):
        op = cmd["op"]
        if op != "hello" or self.target_required:
            assert cmd["target"] == self.uid
        self.operation.append(op)
        reply = dict(v=1, op=op, ok=True)
        if op == "hello":
            reply.update(self.hello)
            if self.connected == 1 and self.operation.count("hello") > 1:
                if self.fault == "started":
                    reply.update(vm_active=True)
                if self.fault == "new_boot":
                    reply.update(ota_slot="app0", boot_slot="app0")
                if self.fault == "new_elf":
                    reply.update(elf_sha256="0a" * 32)
                if self.fault == "wrong_target":
                    reply.update(hw_uid="abcdef123456")
            if self.fault == "duplicate":
                return b'{"ok": false, ' + json.dumps(reply).encode()[1:] + b"\n"
        elif op == "addon_list":
            crc = "44445555" if self.fault == "changed" and self.connected > 1 else "88881111"
            reply.update(total=1, offset=0, has_more=False, addons=[dict(slug="demo", ext="kbc", size=89, crc32=crc)])
            if self.fault == "partial":
                reply.update(total=3)
            if self.fault == "offset_type":
                reply.update(offset=False)
            if self.fault == "file_type":
                reply["addons"][0]["ext"] = "lua"
            if self.fault == "file_name":
                reply["addons"][0]["slug"] = "invalid/path"
        elif op == "ota_begin":
            assert cmd["sha256"] == self.target.digest and cmd["elf_sha256"] == self.target.elf
            assert cmd["fw_version"] == self.target.version and cmd["size"] == len(self.target.data)
            reply.update(bound=self.fault != "unbound", max_chunk=1024, size=cmd["size"])
        elif op == "ota_chunk":
            assert cmd["offset"] == len(self.data)
            block = base64.b64decode(cmd["data"], validate=True)
            assert 0 < len(block) <= 1024
            self.data.extend(block)
            if self.fault == "disconnect":
                raise OSError("Cable removed")
            if self.fault == "rejected":
                reply.update(ok=False, error="ota_write_failed")
            reply.update(bytes=len(self.data) - int(self.fault == "offset"))
            if self.fault == "float":
                reply.update(bytes=float(len(self.data)))
        elif op == "ota_commit":
            assert self.data == self.target.data and sha(self.data) == cmd["sha256"]
            reply.update(bytes=len(self.data), sha256=cmd["sha256"], boot_slot="app0", rebooting=True)
            if self.fault != "rollback":
                self.hello.update(ota_slot="app0", boot_slot="app0", fw_version=self.target.version,
                                  elf_sha256=self.target.elf)
            if self.fault == "different":
                self.hello.update(hw_uid="050505050505")
            if self.fault == "stale_elf":
                self.hello.update(elf_sha256="0" * 64)
            if self.fault == "wrong_slot":
                self.hello.update(ota_slot="app1")
            if self.fault == "pending":
                self.hello.update(ota_state="pending", boot_ok=False)
            if self.fault == "commit_ack":
                reply.update(bytes=2)
            if self.fault in ("lost_ack", "rollback"):
                raise OSError("USB disappeared")
        elif op != "ota_abort":
            raise AssertionError(op)
        return json.dumps(reply).encode() + b"\n"


class UpdateTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.archive = make_archive(*read_build(BUILD))
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "build.zip"
            path.write_bytes(cls.archive)
            cls.image = read_package(path, sha(cls.archive))

    def setUp(self):
        self.port = Port(self.image)
        self.messages = []

    def drive(self, apply=True, verify=False):
        with patch("usb_update.time.sleep"):
            run(self.image, "TEST", apply, verify, self.port.connect, self.messages.append)
        self.assertNotIn(self.port.uid, str(self.messages))

    def test_read_only(self):
        self.drive(apply=False)
        self.assertEqual(self.port.operation, ["hello", "addon_list"])
        with self.assertRaises(BoardError):
            self.drive(apply=False, verify=True)

    def test_target_cannot_change_mid_session(self):
        with self.port.connect("TEST") as link:
            link.identify()
            with self.assertRaisesRegex(BoardError, "Cannot override"):
                link.request("ota_begin", target="111111111111")
            self.assertEqual(self.port.operation, ["hello"])
            self.assertEqual(link.uid, self.port.uid)
            self.assertEqual(link.identify()["hw_uid"], self.port.uid)

    def test_cli_with_legacy_output_encoding(self):
        script = Path(__file__).resolve().parents[2] / "tools" / "usb_update.py"
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "build.zip"
            path.write_bytes(self.archive)
            for digest, code, message in ((sha(self.archive), 0, "Проверен архив"), ("0" * 64, 1, "Ошибка.")):
                result = subprocess.run(
                    [sys.executable, str(script), str(path), "--sha256", digest],
                    env=dict(os.environ, PYTHONIOENCODING="cp1252"), capture_output=True,
                    encoding="utf-8", timeout=15, check=False,
                )
                self.assertEqual(result.returncode, code)
                self.assertIn(message, result.stderr if code else result.stdout)
                self.assertNotIn("Traceback", result.stderr)

    def test_bad_preflight(self):
        for key, value in (("transfer", "addon"), ("vm_active", True), ("ota_capacity", 1),
                           ("boot_slot", "app0"), ("fw_version", "99.0.0"), ("fw_version", self.image.version),
                           ("supports_offsets", False), ("supports_target", False), ("image_format", 0),
                           ("ota_slot", []), ("image_format", True), ("image_format", 1.0), ("vm_paused", True),
                           ("fs_ready", "true"), ("elf_sha256", "bad"), ("v", True), ("ok", 1)):
            with self.subTest(key=key):
                self.port = Port(self.image)
                self.port.hello[key] = value
                with self.assertRaises(BoardError):
                    self.drive()
                self.assertEqual(self.port.operation, ["hello"])

    def test_recheck_before_writing(self):
        for fault in ("started", "new_boot", "new_elf", "wrong_target", "duplicate",
                      "partial", "file_type", "file_name", "offset_type"):
            with self.subTest(fault=fault):
                self.port = Port(self.image)
                self.port.fault = fault
                with self.assertRaises(BoardError):
                    self.drive()
                self.assertNotIn("ota_begin", self.port.operation)
                self.assertNotIn("ota_commit", self.port.operation)

    def test_cancel_on_bad_chunk(self):
        for fault in ("unbound", "rejected", "offset", "disconnect", "float"):
            with self.subTest(fault=fault):
                self.port = Port(self.image)
                self.port.fault = fault
                with self.assertRaises((BoardError, OSError)):
                    self.drive()
                self.assertNotIn("ota_commit", self.port.operation)
                self.assertEqual(self.port.operation[-1], "ota_abort")

    def test_confirm_running_build_once(self):
        for fault in ("", "lost_ack", "port_busy"):
            with self.subTest(fault=fault):
                self.port = Port(self.image)
                self.port.fault = fault
                self.messages.clear()
                self.drive()
                self.assertEqual(self.port.data, self.image.data)
                self.assertTrue(any("100%" in message for message in self.messages))
                self.drive(apply=False, verify=True)
                self.drive()
                self.assertEqual(self.port.operation.count("ota_begin"), 1)
                self.assertEqual(self.port.operation.count("ota_commit"), 1)

    def test_boot_mismatch_never_reports_completion(self):
        for fault in ("rollback", "different", "stale_elf", "wrong_slot", "pending", "commit_ack", "changed"):
            with self.subTest(fault=fault):
                self.port = Port(self.image)
                self.port.fault = fault
                self.messages.clear()
                with self.assertRaises(BoardError):
                    self.drive()
                self.assertEqual(self.port.operation.count("ota_commit"), 1)
                self.assertNotIn("ota_abort", self.port.operation)
                self.assertFalse(any("100%" in message for message in self.messages))

    def test_edited_package(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "changed.zip"
            path.write_bytes(self.archive)
            with self.assertRaises(ValueError):
                read_package(path, "0" * 64)
            with zipfile.ZipFile(io.BytesIO(self.archive)) as original:
                entries = {name: original.read(name) for name in original.namelist()}
            with self.assertRaises(ValueError):
                read_package(path, "")
            for field, value in (("offset", 1), ("offset", False), ("size", 15104.0), ("sha256", None)):
                with self.subTest(field=field, value=value):
                    meta = json.loads(entries["manifest.json"])
                    meta["parts"][0][field] = value
                    with zipfile.ZipFile(path, "w") as edited:
                        for name, blob in entries.items():
                            edited.writestr(name, json.dumps(meta) if name == "manifest.json" else blob)
                    with self.assertRaises(ValueError):
                        read_package(path)


if __name__ == "__main__":
    unittest.main()
