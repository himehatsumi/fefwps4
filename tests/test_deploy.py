"""Tests for host/scripts/deploy.py using a mocked ftplib.FTP and a local socket server."""
import ftplib
import json
import socket
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host" / "scripts"))

import deploy  # noqa: E402

DEV = {"host": "192.0.2.1", "ftp_port": 2121, "payload_port": 9090, "log_port": 9025}


class FakeFTP:
    """In-memory stand-in for ftplib.FTP."""

    instances: list["FakeFTP"] = []
    size_override: int | None = None

    def __init__(self) -> None:
        self.dirs = {"/"}
        self.files: dict[str, bytes] = {"/data/fefwps4/a.log": b"hello", "/data/fefwps4/b.txt": b"x"}
        self.calls: list[tuple] = []
        FakeFTP.instances.append(self)

    def __enter__(self) -> "FakeFTP":
        return self

    def __exit__(self, *exc) -> None:
        return None

    def connect(self, host, port, timeout) -> None:
        self.calls.append(("connect", host, port, timeout))

    def login(self) -> None:
        self.calls.append(("login",))

    def set_pasv(self, flag) -> None:
        self.calls.append(("pasv", flag))

    def voidcmd(self, cmd) -> None:
        self.calls.append(("cmd", cmd))

    def cwd(self, path) -> None:
        if path not in self.dirs:
            raise ftplib.error_perm("550 no such dir")

    def mkd(self, path) -> None:
        self.dirs.add(path)
        self.calls.append(("mkd", path))

    def storbinary(self, cmd, fh, blocksize, callback) -> None:
        data = fh.read()
        callback(data)
        self.files[cmd.removeprefix("STOR ")] = data

    def size(self, path) -> int:
        return FakeFTP.size_override if FakeFTP.size_override is not None else len(self.files[path])

    def nlst(self, path) -> list[str]:
        return [p for p in self.files if p.startswith(path + "/")]

    def retrbinary(self, cmd, callback, blocksize) -> None:
        callback(self.files[cmd.removeprefix("RETR ")])

    def retrlines(self, cmd, callback) -> None:
        callback("-rw-r--r-- 1 x x 5 Jan 1 a.log")


class FtpTests(unittest.TestCase):
    def setUp(self) -> None:
        FakeFTP.instances.clear()
        FakeFTP.size_override = None
        patcher = mock.patch.object(deploy.ftplib, "FTP", FakeFTP)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_push_pkg_creates_dir_and_verifies(self) -> None:
        pkg = self.root / "x.pkg"
        pkg.write_bytes(b"0123456789")
        deploy.push_pkg(DEV, pkg)
        ftp = FakeFTP.instances[0]
        self.assertIn(("mkd", "/data"), ftp.calls)
        self.assertIn(("mkd", "/data/pkg"), ftp.calls)
        self.assertIn(("pasv", True), ftp.calls)
        self.assertIn(("cmd", "TYPE I"), ftp.calls)
        self.assertIn(("connect", "192.0.2.1", 2121, deploy.TIMEOUT), ftp.calls)
        self.assertEqual(ftp.files["/data/pkg/x.pkg"], b"0123456789")

    def test_push_pkg_size_mismatch(self) -> None:
        pkg = self.root / "x.pkg"
        pkg.write_bytes(b"abc")
        FakeFTP.size_override = 1
        with self.assertRaises(deploy.DeployError):
            deploy.push_pkg(DEV, pkg)

    def test_pull_and_pull_logs(self) -> None:
        dest = self.root / "sub" / "a.log"
        deploy.pull(DEV, "/data/fefwps4/a.log", dest)
        self.assertEqual(dest.read_bytes(), b"hello")
        saved = deploy.pull_logs(DEV, self.root / "logs")
        self.assertEqual([p.name for p in saved], ["a.log"])

    def test_progress_line(self) -> None:
        self.assertIn("50.0%", deploy.format_progress(1, 2))

    def test_load_device(self) -> None:
        cfg = self.root / "device.json"
        with self.assertRaises(deploy.DeployError):
            deploy.load_device(cfg)
        cfg.write_text(json.dumps(DEV))
        self.assertEqual(deploy.load_device(cfg)["host"], "192.0.2.1")


class LogTests(unittest.TestCase):
    def test_read_log_stream_until_close(self) -> None:
        srv = socket.socket()
        srv.bind(("127.0.0.1", 0))
        srv.listen(1)
        self.addCleanup(srv.close)

        def serve() -> None:
            conn, _ = srv.accept()
            with conn:
                conn.sendall(b"line1\nline2\n")

        threading.Thread(target=serve, daemon=True).start()
        seen: list[bytes] = []
        data = deploy.read_log_stream("127.0.0.1", srv.getsockname()[1], seen.append, timeout=5)
        self.assertEqual(data, b"line1\nline2\n")
        self.assertEqual(b"".join(seen), data)

    def test_stream_log_saves(self) -> None:
        srv = socket.socket()
        srv.bind(("127.0.0.1", 0))
        srv.listen(1)
        self.addCleanup(srv.close)
        threading.Thread(target=lambda: (lambda c: (c[0].sendall(b"hi"), c[0].close()))(srv.accept()), daemon=True).start()
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "l" / "probe.log"
            deploy.stream_log({**DEV, "host": "127.0.0.1"}, srv.getsockname()[1], out)
            self.assertEqual(out.read_bytes(), b"hi")

    def test_default_log_name(self) -> None:
        import datetime
        name = deploy.log_output_path(datetime.datetime(2026, 1, 2, 3, 4, 5)).name
        self.assertEqual(name, "20260102-030405-probe.log")


if __name__ == "__main__":
    unittest.main()
