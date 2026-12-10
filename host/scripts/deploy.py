"""Talk to a GoldHEN PS4: upload pkgs and files over FTP, fetch logs over FTP and the TCP log server.

Device settings come from the git-ignored host/device.json (copy host/device.example.json). Every network operation
has a timeout, and every subcommand says what it is about to do before it does it.

Usage: python deploy.py {push-pkg PKG | pull REMOTE LOCAL | ls REMOTE | log [--port P] [--out FILE] | pull-logs}
"""
from __future__ import annotations

import argparse
import datetime
import fnmatch
import ftplib
import json
import socket
import sys
from pathlib import Path, PurePosixPath

REPO = Path(__file__).resolve().parents[2]
DEVICE_JSON = REPO / "host" / "device.json"
LOG_DIR = REPO / "out" / "logs"
REMOTE_PKG_DIR = "/data/pkg"
REMOTE_LOG_DIR = "/data/fefwps4"
TIMEOUT = 15.0
CHUNK = 64 * 1024


class DeployError(Exception):
    """Configuration or transfer failure."""


def load_device(path: Path = DEVICE_JSON) -> dict:
    """Read device settings (host, ftp_port, payload_port, log_port)."""
    if not path.exists():
        raise DeployError(f"{path} not found; copy host/device.example.json to host/device.json and edit it")
    dev = json.loads(path.read_text(encoding="utf-8"))
    for key in ("host", "ftp_port", "log_port"):
        if key not in dev:
            raise DeployError(f"{path} is missing {key!r}")
    return dev


def connect(dev: dict) -> ftplib.FTP:
    """Open a passive-mode FTP session to the device."""
    print(f"ftp: connecting to {dev['host']}:{dev['ftp_port']}")
    ftp = ftplib.FTP()
    ftp.connect(dev["host"], int(dev["ftp_port"]), timeout=TIMEOUT)
    ftp.login()
    ftp.set_pasv(True)
    ftp.voidcmd("TYPE I")
    return ftp


def ensure_remote_dir(ftp: ftplib.FTP, remote_dir: str) -> None:
    """Create remote_dir (and parents) if missing."""
    current = ""
    for part in PurePosixPath(remote_dir).parts:
        current = f"{current.rstrip('/')}/{part}" if current else part
        if current == "/":
            continue
        try:
            ftp.cwd(current)
        except ftplib.error_perm:
            ftp.mkd(current)
    ftp.cwd("/")


def format_progress(done: int, total: int) -> str:
    """One progress line, e.g. '  42.0% 12.3/29.3 MB'."""
    mb = 1024 * 1024
    return f"  {100 * done / total:5.1f}% {done / mb:.1f}/{total / mb:.1f} MB" if total else "  empty file"


def upload(ftp: ftplib.FTP, local: Path, remote: str) -> None:
    """Upload a file in binary mode with progress, then verify the remote size."""
    total = local.stat().st_size
    done = 0

    def on_block(block: bytes) -> None:
        nonlocal done
        done += len(block)
        print(format_progress(done, total) + "\r", end="", flush=True)

    with local.open("rb") as fh:
        ftp.storbinary(f"STOR {remote}", fh, blocksize=CHUNK, callback=on_block)
    print()
    remote_size = ftp.size(remote)
    if remote_size != total:
        # GoldHEN's FTP server decrypts SELF/PRX files for SIZE and RETR, so those report the decrypted ELF; LIST shows the
        # size on disk.
        remote_size = list_size(ftp, remote)
    if remote_size != total:
        raise DeployError(f"size mismatch for {remote}: local {total}, remote {remote_size}")
    print(f"  verified {remote} ({remote_size} bytes)")


def list_size(ftp: ftplib.FTP, remote: str) -> int | None:
    """Size of one remote file from a LIST of its directory (the 5th column), None when it is not listed."""
    parent, _, name = remote.rpartition("/")
    lines: list[str] = []
    ftp.retrlines(f"LIST {parent or '/'}", lines.append)
    for line in lines:
        parts = line.split(None, 8)
        if len(parts) == 9 and parts[8] == name and parts[4].isdigit():
            return int(parts[4])
    return None


def push_pkg(dev: dict, pkg: Path) -> None:
    """Upload a pkg to /data/pkg/."""
    if not pkg.is_file():
        raise DeployError(f"{pkg} is not a file")
    remote = f"{REMOTE_PKG_DIR}/{pkg.name}"
    print(f"push-pkg: {pkg} -> {dev['host']}:{remote}")
    with connect(dev) as ftp:
        ensure_remote_dir(ftp, REMOTE_PKG_DIR)
        upload(ftp, pkg, remote)


def download(ftp: ftplib.FTP, remote: str, local: Path) -> None:
    """Download one remote file to a local path."""
    local.parent.mkdir(parents=True, exist_ok=True)
    with local.open("wb") as fh:
        ftp.retrbinary(f"RETR {remote}", fh.write, blocksize=CHUNK)
    print(f"  {remote} -> {local} ({local.stat().st_size} bytes)")


def pull(dev: dict, remote: str, local: Path) -> None:
    """Download a remote file."""
    print(f"pull: {dev['host']}:{remote} -> {local}")
    with connect(dev) as ftp:
        download(ftp, remote, local)


def list_remote(dev: dict, remote: str) -> None:
    """Print a directory listing."""
    print(f"ls: {dev['host']}:{remote}")
    with connect(dev) as ftp:
        ftp.retrlines(f"LIST {remote}", print)


def pull_logs(dev: dict, out_dir: Path = LOG_DIR) -> list[Path]:
    """Download /data/fefwps4/*.log into out_dir; return the local paths."""
    print(f"pull-logs: {dev['host']}:{REMOTE_LOG_DIR}/*.log -> {out_dir}")
    saved: list[Path] = []
    with connect(dev) as ftp:
        names = [PurePosixPath(n).name for n in ftp.nlst(REMOTE_LOG_DIR)]
        for name in sorted(fnmatch.filter(names, "*.log")):
            dest = out_dir / name
            download(ftp, f"{REMOTE_LOG_DIR}/{name}", dest)
            saved.append(dest)
    if not saved:
        print("  no .log files found")
    return saved


def read_log_stream(host: str, port: int, on_data=None, timeout: float = TIMEOUT) -> bytes:
    """Connect to the TCP log server and read until the peer closes; `on_data` receives each chunk."""
    chunks: list[bytes] = []
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        while data := sock.recv(4096):
            chunks.append(data)
            if on_data:
                on_data(data)
    return b"".join(chunks)


def log_output_path(stamp: datetime.datetime | None = None) -> Path:
    """Default save path out/logs/<timestamp>-probe.log."""
    stamp = stamp or datetime.datetime.now()
    return LOG_DIR / f"{stamp:%Y%m%d-%H%M%S}-probe.log"


def stream_log(dev: dict, port: int | None, out: Path | None) -> None:
    """Print the device log stream, optionally saving it."""
    port = port or int(dev["log_port"])
    print(f"log: connecting to {dev['host']}:{port} (reads until the device closes the connection)")
    data = read_log_stream(
        dev["host"], port, lambda d: print(d.decode("utf-8", "replace"), end="", flush=True)
    )
    if out:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        print(f"\nlog: saved {len(data)} bytes to {out}")


def build_parser() -> argparse.ArgumentParser:
    """Argument parser for all subcommands."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--config", type=Path, default=DEVICE_JSON, help="device settings file")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("push-pkg", help="upload a pkg to /data/pkg/").add_argument("pkg", type=Path)
    p = sub.add_parser("pull", help="download a remote file")
    p.add_argument("remote")
    p.add_argument("local", type=Path)
    sub.add_parser("ls", help="list a remote directory").add_argument("remote")
    p = sub.add_parser("log", help="read the TCP log stream")
    p.add_argument("--port", type=int)
    p.add_argument("--out", nargs="?", const="", help="save to FILE (default out/logs/<timestamp>-probe.log)")
    sub.add_parser("pull-logs", help="download /data/fefwps4/*.log into out/logs/")
    return ap


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    args = build_parser().parse_args(argv)
    try:
        dev = load_device(args.config)
        if args.cmd == "push-pkg":
            push_pkg(dev, args.pkg)
        elif args.cmd == "pull":
            pull(dev, args.remote, args.local)
        elif args.cmd == "ls":
            list_remote(dev, args.remote)
        elif args.cmd == "log":
            out = None if args.out is None else (Path(args.out) if args.out else log_output_path())
            stream_log(dev, args.port, out)
        else:
            pull_logs(dev)
    except (DeployError, OSError, ftplib.Error) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
