"""Standalone launcher for WinDroid Remote (bundled TLS signaling + Qt host)."""

from __future__ import annotations

import os
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

import uvicorn


def _bundle_root() -> Path:
    if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS"):
        return Path(sys._MEIPASS)
    return Path(__file__).resolve().parent.parent


def _is_port_open(host: str, port: int, timeout: float = 0.25) -> bool:
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def _resolve_tls(root: Path) -> tuple[Path, Path]:
    user_tls = Path.home() / ".windroid_tls"
    user_cert = user_tls / "server-fullchain.pem"
    user_key = user_tls / "server-key.pem"
    if user_cert.is_file() and user_key.is_file():
        return user_cert, user_key
    return root / "tls" / "server-cert.pem", root / "tls" / "server-key.pem"


def main() -> int:
    if sys.stdout is None:
        sys.stdout = open(os.devnull, "w", encoding="utf-8")
    if sys.stderr is None:
        sys.stderr = open(os.devnull, "w", encoding="utf-8")

    root = _bundle_root()
    server_dir = root / "server"
    if str(server_dir) not in sys.path:
        sys.path.insert(0, str(server_dir))

    # Ensure imports are visible to PyInstaller and runtime.
    from app.main import app as signaling_app  # noqa: PLC0415

    env = os.environ.copy()
    env.setdefault(
        "WD_SIGNALING_SECRET",
        "508e94336700eb44f5db51af24fe517156c421e742e0e19ef4faea624ffcf977",
    )
    env.setdefault("WD_SIGNALING_URL", "https://127.0.0.1:8765")
    os.environ.update(env)

    args = sys.argv[1:]
    diagnostic_only = any(a in args for a in ("--shutdown-test", "--help", "-h", "--version", "-v"))

    server: uvicorn.Server | None = None
    server_thread: threading.Thread | None = None

    if not diagnostic_only and not _is_port_open("127.0.0.1", 8765):
        cert_file, key_file = _resolve_tls(root)
        config = uvicorn.Config(
            signaling_app,
            host="0.0.0.0",
            port=8765,
            ssl_keyfile=str(key_file),
            ssl_certfile=str(cert_file),
            log_config=None,
        )
        server = uvicorn.Server(config)
        server_thread = threading.Thread(target=server.run, daemon=True)
        server_thread.start()
        for _ in range(25):
            if _is_port_open("127.0.0.1", 8765, timeout=0.2):
                break
            time.sleep(0.2)

    host_exe = root / "host_bin" / "windroid-host.exe"
    if not host_exe.is_file():
        host_exe = root / "out" / "release" / "Release" / "windroid-host.exe"

    proc = subprocess.Popen([str(host_exe), *args], cwd=str(host_exe.parent), env=env)
    try:
        return proc.wait()
    finally:
        if server is not None:
            server.should_exit = True
        if server_thread is not None:
            server_thread.join(timeout=2.0)


if __name__ == "__main__":
    raise SystemExit(main())
