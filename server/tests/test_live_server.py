"""Verify the actual Uvicorn TCP listener, not just the ASGI test adapter."""
import hashlib
import hmac
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import time
from urllib.error import URLError
from urllib.request import Request, urlopen

from websockets.sync.client import connect


SIGNALING_SECRET = "test-only-live-signaling-secret-value-0123456789"


def signed_headers(method, path, device_id, body=b""):
    timestamp = str(int(time.time()))
    nonce = secrets.token_urlsafe(24)
    body_hash = hashlib.sha256(body).hexdigest()
    message = "\n".join((method.upper(), path, timestamp, nonce, body_hash)).encode()
    signature = hmac.new(SIGNALING_SECRET.encode(), message, hashlib.sha256).hexdigest()
    return {"Authorization": f"WD-HMAC {device_id}:{timestamp}:{nonce}:{signature}"}


def test_live_health_and_websocket():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    environment = os.environ.copy()
    environment["WD_SIGNALING_SECRET"] = SIGNALING_SECRET
    process = subprocess.Popen(
        [sys.executable, "-m", "uvicorn", "app.main:app", "--host", "127.0.0.1",
         "--port", str(port)],
        cwd=Path(__file__).parents[1],
        env=environment,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    try:
        deadline = time.monotonic() + 15
        while True:
            if process.poll() is not None:
                raise AssertionError(process.stdout.read())
            try:
                with urlopen(f"http://127.0.0.1:{port}/health", timeout=1) as response:
                    assert json.load(response)["status"] == "ok"
                break
            except URLError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.1)
        host_path = "/v1/hosts/live-test"
        host_url = f"ws://127.0.0.1:{port}{host_path}"
        with connect(
            host_url,
            open_timeout=3,
            additional_headers=signed_headers("GET", host_path, "live-test"),
        ):
            path = "/v1/hosts"
            request = Request(
                f"http://127.0.0.1:{port}{path}",
                headers=signed_headers("GET", path, "android-test"),
            )
            with urlopen(request, timeout=3) as response:
                assert json.load(response) == {"hosts": ["live-test"]}
    finally:
        process.terminate()
        try:
            process.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate(timeout=5)
