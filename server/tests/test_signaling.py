import hashlib
import hmac
import json
import secrets
import time

import pytest
from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from app.main import app, auth_nonces, hosts, sessions

SIGNALING_SECRET = "test-only-signaling-secret-value-0123456789"


def signed_headers(method, path, device_id, body=b"", nonce=None, timestamp=None, secret=SIGNALING_SECRET):
    timestamp = str(int(time.time()) if timestamp is None else timestamp)
    nonce = secrets.token_urlsafe(24) if nonce is None else nonce
    body_hash = hashlib.sha256(body).hexdigest()
    message = "\n".join((method.upper(), path, timestamp, nonce, body_hash)).encode()
    signature = hmac.new(secret.encode(), message, hashlib.sha256).hexdigest()
    return {"Authorization": f"WD-HMAC {device_id}:{timestamp}:{nonce}:{signature}"}


@pytest.fixture(autouse=True)
def isolated_state(monkeypatch):
    monkeypatch.setenv("WD_SIGNALING_SECRET", SIGNALING_SECRET)
    hosts.clear()
    sessions.clear()
    auth_nonces.clear()
    yield
    hosts.clear()
    sessions.clear()
    auth_nonces.clear()


def test_authenticated_session_approval_sdp_ice_heartbeat_and_disconnect():
    with TestClient(app) as client:
        host_path = "/v1/hosts/windows-test"
        host_headers = signed_headers("GET", host_path, "windows-test")
        with client.websocket_connect(host_path, headers=host_headers) as host_control:
            assert client.get(
                "/v1/hosts",
                headers=signed_headers("GET", "/v1/hosts", "android-test"),
            ).json() == {"hosts": ["windows-test"]}

            body = json.dumps(
                {"host_id": "windows-test", "device_id": "android-test"},
                separators=(",", ":"),
            ).encode()
            response = client.post(
                "/v1/sessions",
                content=body,
                headers={
                    **signed_headers("POST", "/v1/sessions", "android-test", body),
                    "Content-Type": "application/json",
                },
            )
            assert response.status_code == 201
            session_id = response.json()["session_id"]
            assert len(session_id) == 32
            requested = host_control.receive_json()
            assert requested["type"] == "session.requested"
            assert requested["session_id"] == session_id

            viewer_path = f"/v1/sessions/{session_id}?role=viewer"
            viewer_headers = signed_headers("GET", viewer_path, "android-test")
            with client.websocket_connect(viewer_path, headers=viewer_headers) as viewer:
                assert viewer.receive_json()["type"] == "session.pending"

                host_control.send_json({"type": "session.approve", "session_id": session_id})
                assert host_control.receive_json()["type"] == "session.approved"
                assert viewer.receive_json()["type"] == "session.approved"

                offer = {"type": "offer", "sdp": "test-offer-sdp"}
                viewer.send_json(offer)
                candidate = {
                    "type": "ice_candidate",
                    "candidate": "candidate:viewer-to-host",
                    "sdp_mid": "0",
                    "sdp_mline_index": 0,
                }
                viewer.send_json(candidate)

                host_session_path = f"/v1/sessions/{session_id}?role=host"
                host_session_headers = signed_headers("GET", host_session_path, "windows-test")
                with client.websocket_connect(
                    host_session_path, headers=host_session_headers
                ) as host_media:
                    assert host_media.receive_json()["type"] == "session.approved"
                    assert host_media.receive_json() == offer
                    assert host_media.receive_json() == candidate
                    answer = {"type": "answer", "sdp": "test-answer-sdp"}
                    host_media.send_json(answer)
                    assert viewer.receive_json() == answer
                    candidate = {
                        "type": "ice_candidate",
                        "candidate": "candidate:host-to-viewer",
                        "sdp_mid": "0",
                        "sdp_mline_index": 0,
                    }
                    host_media.send_json(candidate)
                    assert viewer.receive_json() == candidate

                    heartbeat = {"type": "heartbeat", "sequence": 7}
                    viewer.send_json(heartbeat)
                    assert viewer.receive_json() == heartbeat
                    assert host_media.receive_json() == heartbeat

                    viewer.send_json({"type": "disconnect", "reason": "user_cancelled"})
                    assert host_media.receive_json() == {
                        "type": "disconnected",
                        "reason": "user_cancelled",
                    }
    assert not sessions
    assert not hosts


def test_rejects_missing_invalid_replayed_and_expired_authentication():
    with TestClient(app) as client:
        assert client.get("/v1/hosts").status_code == 401
        assert client.get(
            "/v1/hosts",
            headers=signed_headers("GET", "/v1/hosts", "android-test", secret="wrong-secret"),
        ).status_code == 401
        assert client.get(
            "/v1/hosts",
            headers=signed_headers(
                "GET", "/v1/hosts", "android-test",
                timestamp=int(time.time()) - 120,
            ),
        ).status_code == 401

        nonce = secrets.token_urlsafe(24)
        headers = signed_headers("GET", "/v1/hosts", "android-test", nonce=nonce)
        assert client.get("/v1/hosts", headers=headers).status_code == 200
        assert client.get("/v1/hosts", headers=headers).status_code == 401


def test_rejects_malformed_requests_and_signaling_messages():
    with TestClient(app) as client:
        path = "/v1/hosts/windows-test"
        with client.websocket_connect(path, headers=signed_headers("GET", path, "windows-test")) as host:
            body = b'{"host_id":"windows-test","device_id":"android-test","unexpected":true}'
            response = client.post(
                "/v1/sessions",
                content=body,
                headers={
                    **signed_headers("POST", "/v1/sessions", "android-test", body),
                    "Content-Type": "application/json",
                },
            )
            assert response.status_code == 422

            with pytest.raises(WebSocketDisconnect) as error:
                host.send_json({"type": "session.approve", "session_id": "bad", "unexpected": True})
                host.receive_json()
            assert error.value.code == 1008


def test_rejects_unapproved_host_and_unknown_host():
    with TestClient(app) as client:
        body = json.dumps(
            {"host_id": "offline-host", "device_id": "android-test"},
            separators=(",", ":"),
        ).encode()
        response = client.post(
            "/v1/sessions",
            content=body,
            headers={
                **signed_headers("POST", "/v1/sessions", "android-test", body),
                "Content-Type": "application/json",
            },
        )
        assert response.status_code == 409


def test_abrupt_viewer_disconnect_closes_host_peer_and_removes_session():
    with TestClient(app) as client:
        host_path = "/v1/hosts/windows-test"
        with client.websocket_connect(
            host_path,
            headers=signed_headers("GET", host_path, "windows-test"),
        ) as host_control:
            body = json.dumps(
                {"host_id": "windows-test", "device_id": "android-test"},
                separators=(",", ":"),
            ).encode()
            response = client.post(
                "/v1/sessions",
                content=body,
                headers={
                    **signed_headers("POST", "/v1/sessions", "android-test", body),
                    "Content-Type": "application/json",
                },
            )
            session_id = response.json()["session_id"]
            host_control.receive_json()
            viewer_path = f"/v1/sessions/{session_id}?role=viewer"
            with client.websocket_connect(
                viewer_path,
                headers=signed_headers("GET", viewer_path, "android-test"),
            ) as viewer:
                assert viewer.receive_json()["type"] == "session.pending"
                host_control.send_json({"type": "session.approve", "session_id": session_id})
                assert host_control.receive_json()["type"] == "session.approved"
                assert viewer.receive_json()["type"] == "session.approved"
                host_media_path = f"/v1/sessions/{session_id}?role=host"
                with client.websocket_connect(
                    host_media_path,
                    headers=signed_headers("GET", host_media_path, "windows-test"),
                ) as host_media:
                    assert host_media.receive_json()["type"] == "session.approved"
                    viewer.close()
                    assert host_media.receive_json() == {
                        "type": "disconnected",
                        "reason": "session_expired",
                    }
                    with pytest.raises(WebSocketDisconnect):
                        host_media.receive_json()
            assert session_id not in sessions
