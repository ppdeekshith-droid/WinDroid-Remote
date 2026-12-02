import base64
import hashlib
import hmac
import json
import secrets
import time
import pytest
from fastapi.testclient import TestClient

from app.main import (
    app,
    failed_pair_attempts,
    host_pairings,
    host_paired_devices,
    hosts,
    sessions,
    auth_nonces,
    get_configured_ice_servers,
    PIN_TTL_SECONDS,
    MAX_FAILED_PAIR_ATTEMPTS,
)

SIGNALING_SECRET = "test-only-signaling-secret-value-0123456789"


def signed_headers(method, path, device_id, body=b"", nonce=None, timestamp=None, secret=SIGNALING_SECRET):
    timestamp = str(int(time.time()) if timestamp is None else timestamp)
    nonce = secrets.token_urlsafe(24) if nonce is None else nonce
    body_hash = hashlib.sha256(body).hexdigest()
    message = "\n".join((method.upper(), path, timestamp, nonce, body_hash)).encode()
    signature = hmac.new(secret.encode(), message, hashlib.sha256).hexdigest()
    return {"Authorization": f"WD-HMAC {device_id}:{timestamp}:{nonce}:{signature}"}


@pytest.fixture(autouse=True)
def clean_state(monkeypatch):
    monkeypatch.setenv("WD_SIGNALING_SECRET", SIGNALING_SECRET)
    hosts.clear()
    sessions.clear()
    auth_nonces.clear()
    host_pairings.clear()
    host_paired_devices.clear()
    failed_pair_attempts.clear()
    yield
    hosts.clear()
    sessions.clear()
    auth_nonces.clear()
    host_pairings.clear()
    host_paired_devices.clear()
    failed_pair_attempts.clear()


def test_dynamic_turn_credentials_generation(monkeypatch):
    monkeypatch.setenv("WD_TURN_SECRET", "super-secret-turn-key")
    monkeypatch.setenv("WD_TURN_URLS", "turn:relay.example.com:3478,turns:relay.example.com:5349")
    servers = get_configured_ice_servers("android-client-1")
    assert len(servers) >= 2
    turn_entry = next(s for s in servers if "turn:relay.example.com:3478" in s["urls"])
    assert ":" in turn_entry["username"]
    assert "android-client-1" in turn_entry["username"]
    assert turn_entry["credential"]
    # Check HMAC-SHA1 signature validity
    expected_hmac = base64.b64encode(
        hmac.new(b"super-secret-turn-key", turn_entry["username"].encode(), hashlib.sha1).digest()
    ).decode()
    assert turn_entry["credential"] == expected_hmac


def test_pairing_rate_limiting_lockout():
    with TestClient(app) as client:
        # Register host
        client.post("/v1/pair", json={"host_id": "host-lockout", "pin": "123456"})

        # Connect host websocket
        host_path = "/v1/hosts/host-lockout"
        host_headers = signed_headers("GET", host_path, "host-lockout")
        with client.websocket_connect(host_path, headers=host_headers):
            # 5 failed attempts
            for i in range(MAX_FAILED_PAIR_ATTEMPTS):
                resp = client.post("/v1/join", json={"host_id": "host-lockout", "pin": "wrong-pin"})
                assert resp.status_code == 401

            # 6th attempt should trigger 429 Too Many Requests
            resp = client.post("/v1/join", json={"host_id": "host-lockout", "pin": "wrong-pin"})
            assert resp.status_code == 429
            assert "Too many failed" in resp.json()["detail"]


def test_pin_expiration(monkeypatch):
    with TestClient(app) as client:
        client.post("/v1/pair", json={"host_id": "host-expiry", "pin": "123456"})
        host_path = "/v1/hosts/host-expiry"
        host_headers = signed_headers("GET", host_path, "host-expiry")
        with client.websocket_connect(host_path, headers=host_headers):
            # Artificially age the pairing
            host_pairings["host-expiry"].registered_at = time.time() - (PIN_TTL_SECONDS + 10)

            resp = client.post("/v1/join", json={"host_id": "host-expiry", "pin": "123456"})
            assert resp.status_code == 401
            assert "expired" in resp.json()["detail"].lower()


def test_persistent_device_token_and_revocation():
    with TestClient(app) as client:
        client.post("/v1/pair", json={"host_id": "host-token", "pin": "654321"})
        host_path = "/v1/hosts/host-token"
        host_headers = signed_headers("GET", host_path, "host-token")
        with client.websocket_connect(host_path, headers=host_headers):
            # Initial join with PIN
            join_resp = client.post(
                "/v1/join",
                json={
                    "host_id": "host-token",
                    "pin": "654321",
                    "device_id": "device-mobile-1",
                    "device_name": "Test Pixel 8",
                },
            )
            assert join_resp.status_code == 200
            data = join_resp.json()
            assert data["approved"] is True
            auth_token = data.get("auth_token")
            assert auth_token is not None
            assert len(auth_token) == 64

            # Subsequent join using auth_token instead of PIN
            reconnect_resp = client.post(
                "/v1/join",
                json={
                    "host_id": "host-token",
                    "device_id": "device-mobile-1",
                    "auth_token": auth_token,
                },
            )
            assert reconnect_resp.status_code == 200
            assert reconnect_resp.json()["approved"] is True

            # Verify device list endpoint
            dev_list = client.get("/v1/hosts/host-token/devices").json()
            assert len(dev_list["devices"]) == 1
            assert dev_list["devices"][0]["device_id"] == "device-mobile-1"
            assert dev_list["devices"][0]["revoked"] is False

            # Host revokes device (should also terminate active sessions for that device)
            revoke_resp = client.post("/v1/hosts/host-token/devices/device-mobile-1/revoke")
            assert revoke_resp.status_code == 200
            assert revoke_resp.json()["revoked"] is True
            assert revoke_resp.json()["terminated_sessions"] == 2

            # Reconnection with revoked auth_token should now fail
            fail_resp = client.post(
                "/v1/join",
                json={
                    "host_id": "host-token",
                    "device_id": "device-mobile-1",
                    "auth_token": auth_token,
                },
            )
            assert fail_resp.status_code == 401
            assert "revoked" in fail_resp.json()["detail"].lower()
