"""Unattended test loop for a GoldHEN PS4: send the launcher payload, (re)install the pkg, launch the app, fetch logs.

Subcommands:
  launch          write launcher.cfg (install=0), send out/devtools/launcher.bin to the BinLoader, wait for the launcher log
  install-launch  push the pkg over FTP, write launcher.cfg (install=1), send the payload, wait for install + launch
  logs            download fefw.log, crash.log, throw.log, launcher.log from /data/fefwps4 into out/logs/ (missing files ignored)

Device settings come from host/device.json (host, ftp_port, payload_port). FTP helpers are reused from deploy.py.
Build the payload first with build_launcher.py (done automatically when the .bin is missing).
Run through PowerShell, or prefix MSYS_NO_PATHCONV=1 under Git Bash, so remote paths are not rewritten.

Usage: python devloop.py {launch | install-launch [PKG] | logs} [--no-kill] [--wait SECONDS]
"""
from __future__ import annotations

import argparse
import ftplib
import io
import socket
import sys
import time
from pathlib import Path

import build_launcher
import deploy

REPO = deploy.REPO
PAYLOAD = REPO / "out" / "devtools" / "launcher.bin"
DEFAULT_PKG = REPO / "out" / "pkg" / "fefwps4.pkg"
CFG_LOCAL = REPO / "out" / "devtools" / "launcher.cfg"
REMOTE_CFG = f"{deploy.REMOTE_LOG_DIR}/launcher.cfg"
REMOTE_LAUNCHER_LOG = f"{deploy.REMOTE_LOG_DIR}/launcher.log"
LOG_NAMES = ("fefw.log", "crash.log", "throw.log", "launcher.log")
DONE_MARKERS = ("launcher: done", "launcher: install FAILED")
POLL_SECONDS = 3.0


def ensure_payload() -> Path:
    """Return the payload path, building it first when missing or older than its sources."""
    srcs = list((REPO / "ps4" / "devtools" / "launcher").glob("*"))
    if not PAYLOAD.exists() or any(s.stat().st_mtime > PAYLOAD.stat().st_mtime for s in srcs):
        print("devloop: payload missing or stale, building it")
        build_launcher.build()
    return PAYLOAD


def write_config(dev: dict, install: bool, kill: bool, pkg_name: str) -> None:
    """Upload launcher.cfg and remove the previous launcher.log so a stale log is never mistaken for a new run."""
    text = f"install={int(install)}\nkill={int(kill)}\npkg={deploy.REMOTE_PKG_DIR}/{pkg_name}\n"
    CFG_LOCAL.parent.mkdir(parents=True, exist_ok=True)
    CFG_LOCAL.write_bytes(text.encode("ascii"))
    print(f"devloop: writing {REMOTE_CFG}: {text.strip().replace(chr(10), ' ')}")
    with deploy.connect(dev) as ftp:
        deploy.ensure_remote_dir(ftp, deploy.REMOTE_LOG_DIR)
        deploy.upload(ftp, CFG_LOCAL, REMOTE_CFG)
        try:
            ftp.delete(REMOTE_LAUNCHER_LOG)
        except ftplib.error_perm:
            pass  # not there yet


def send_payload(dev: dict, payload: Path) -> None:
    """Send the payload bytes to the BinLoader port and close the connection."""
    host, port = dev["host"], int(dev.get("payload_port", 9090))
    data = payload.read_bytes()
    print(f"devloop: sending {payload.name} ({len(data)} bytes) to {host}:{port}")
    with socket.create_connection((host, port), timeout=deploy.TIMEOUT) as sock:
        sock.sendall(data)
        sock.shutdown(socket.SHUT_WR)
    print("devloop: payload sent")


def connect_quiet(dev: dict) -> ftplib.FTP:
    """Like deploy.connect without the per-call print (used while polling)."""
    ftp = ftplib.FTP()
    ftp.connect(dev["host"], int(dev["ftp_port"]), timeout=deploy.TIMEOUT)
    ftp.login()
    ftp.set_pasv(True)
    ftp.voidcmd("TYPE I")
    return ftp


def read_remote(dev: dict, remote: str) -> bytes | None:
    """Return a remote file's bytes, or None when it does not exist."""
    buf = io.BytesIO()
    try:
        with connect_quiet(dev) as ftp:
            ftp.retrbinary(f"RETR {remote}", buf.write)
    except ftplib.error_perm:
        return None
    return buf.getvalue()


def wait_for_launcher(dev: dict, timeout: float) -> bool:
    """Poll launcher.log until it reports completion; print new lines as they appear. True if the launch succeeded."""
    deadline = time.monotonic() + timeout
    shown = 0
    text = ""
    while time.monotonic() < deadline:
        data = read_remote(dev, REMOTE_LAUNCHER_LOG)
        if data is not None:
            text = data.decode("utf-8", "replace")
            if len(text) > shown:
                print(text[shown:], end="", flush=True)
                shown = len(text)
            if any(m in text for m in DONE_MARKERS):
                return "launcher: done OK" in text
        time.sleep(POLL_SECONDS)
    print(f"devloop: timed out after {timeout:.0f}s waiting for the launcher log" + ("" if text else " (no log appeared: payload not run?)"))
    return False


def pull_logs(dev: dict, out_dir: Path = deploy.LOG_DIR) -> list[Path]:
    """Download the known logs into out_dir, skipping files that do not exist."""
    print(f"logs: {dev['host']}:{deploy.REMOTE_LOG_DIR} -> {out_dir}")
    saved: list[Path] = []
    out_dir.mkdir(parents=True, exist_ok=True)
    for name in LOG_NAMES:
        data = read_remote(dev, f"{deploy.REMOTE_LOG_DIR}/{name}")
        if data is None:
            print(f"  {name}: not present")
            continue
        dest = out_dir / name
        dest.write_bytes(data)
        print(f"  {name}: {len(data)} bytes -> {dest}")
        saved.append(dest)
    return saved


def build_parser() -> argparse.ArgumentParser:
    """Argument parser."""
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--config", type=Path, default=deploy.DEVICE_JSON, help="device settings file")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name, help_ in (("launch", "send the payload, launch only"), ("install-launch", "push pkg, install, launch")):
        p = sub.add_parser(name, help=help_)
        p.add_argument("--no-kill", action="store_true", help="do not kill a running instance first")
        p.add_argument("--wait", type=float, help="seconds to wait for the launcher log (default 60 launch, 1800 install-launch)")
        if name == "install-launch":
            p.add_argument("pkg", nargs="?", type=Path, default=DEFAULT_PKG)
    sub.add_parser("logs", help="download the device logs into out/logs/")
    return ap


def main(argv: list[str] | None = None) -> int:
    """CLI entry point. Exit code 0 only when the launcher reported success."""
    args = build_parser().parse_args(argv)
    try:
        dev = deploy.load_device(args.config)
        if args.cmd == "logs":
            pull_logs(dev)
            return 0
        payload = ensure_payload()
        install = args.cmd == "install-launch"
        pkg_name = args.pkg.name if install else "fefwps4.pkg"
        if install:
            deploy.push_pkg(dev, args.pkg)
        write_config(dev, install, not args.no_kill, pkg_name)
        send_payload(dev, payload)
        ok = wait_for_launcher(dev, args.wait if args.wait is not None else (1800.0 if install else 60.0))
        print("devloop: launcher reported success" if ok else "devloop: launcher did not report success (see launcher.log)")
        return 0 if ok else 2
    except (deploy.DeployError, build_launcher.BuildError, OSError, ftplib.Error) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
