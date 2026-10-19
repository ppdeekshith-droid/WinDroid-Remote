from __future__ import annotations

import asyncio
from contextlib import asynccontextmanager
from dataclasses import dataclass, field
import hashlib
import hmac
import logging
import os
import re
import time
from typing import Annotated, Literal, Union
from uuid import uuid4

from fastapi import FastAPI, HTTPException, Request, WebSocket, WebSocketDisconnect
from pydantic import BaseModel, ConfigDict, Field, TypeAdapter, ValidationError

logger = logging.getLogger(__name__)

SESSION_TTL_SECONDS = 120
AUTH_CLOCK_SKEW_SECONDS = 60
MAX_QUEUED_SIGNAL_MESSAGES = 128
DEVICE_ID_PATTERN = r"^[A-Za-z0-9_.-]{1,64}$"
NONCE_PATTERN = re.compile(r"^[A-Za-z0-9_-]{16,128}$")


class StrictModel(BaseModel):
    model_config = ConfigDict(extra="forbid", str_strip_whitespace=True)


class CreateSession(StrictModel):
    host_id: str = Field(pattern=DEVICE_ID_PATTERN)
    device_id: str = Field(pattern=DEVICE_ID_PATTERN)


class Offer(StrictModel):
    type: Literal["offer"]
    sdp: str = Field(min_length=1, max_length=2_000_000)


class Answer(StrictModel):
    type: Literal["answer"]
    sdp: str = Field(min_length=1, max_length=2_000_000)


class IceCandidate(StrictModel):
    type: Literal["ice_candidate"]
    candidate: str = Field(min_length=1, max_length=4096)
    sdp_mid: str | None = Field(default=None, max_length=256)
    sdp_mline_index: int = Field(ge=0, le=255)


class Heartbeat(StrictModel):
    type: Literal["heartbeat"]
    sequence: int = Field(ge=0, le=2**63 - 1)


class Disconnect(StrictModel):
    type: Literal["disconnect"]
    reason: str = Field(default="requested", max_length=128)


class Approve(StrictModel):
    type: Literal["session.approve"]
    session_id: str


class Reject(StrictModel):
    type: Literal["session.reject"]
    session_id: str
    reason: str = Field(default="rejected", max_length=128)


HostControlMessage = Annotated[Union[Approve, Reject, Heartbeat], Field(discriminator="type")]
SignalMessage = Annotated[
    Union[Offer, Answer, IceCandidate, Heartbeat, Disconnect],
    Field(discriminator="type"),
]
host_control_adapter = TypeAdapter(HostControlMessage)
signal_adapter = TypeAdapter(SignalMessage)


@dataclass
class Session:
    session_id: str
    host_id: str
    device_id: str
    created_at: float
    expires_at: float
    approved: bool = False
    closed: bool = False
    peers: dict[str, WebSocket] = field(default_factory=dict)
    pending: dict[str, list[dict[str, object]]] = field(
        default_factory=lambda: {"host": [], "viewer": []}
    )


hosts: dict[str, WebSocket] = {}
sessions: dict[str, Session] = {}
auth_nonces: dict[tuple[str, str], float] = {}


def _secret() -> bytes:
    value = os.environ.get("WD_SIGNALING_SECRET", "")
    if len(value.encode("utf-8")) < 32:
        raise HTTPException(status_code=503, detail="WD_SIGNALING_SECRET must contain at least 32 UTF-8 bytes")
    return value.encode("utf-8")


def _canonical_path(path: str, query: str) -> str:
    return path if not query else f"{path}?{query}"


def _signature(secret: bytes, method: str, path: str, timestamp: str, nonce: str, body: bytes) -> str:
    body_hash = hashlib.sha256(body).hexdigest()
    message = "\n".join((method.upper(), path, timestamp, nonce, body_hash)).encode("utf-8")
    return hmac.new(secret, message, hashlib.sha256).hexdigest()


def _verify_auth(
    authorization: str | None,
    method: str,
    path: str,
    body: bytes,
    expected_device: str | None = None,
) -> str:
    try:
        secret = _secret()
    except RuntimeError as error:
        raise HTTPException(status_code=503, detail=str(error)) from error

    if not authorization or not authorization.startswith("WD-HMAC "):
        raise HTTPException(status_code=401, detail="Authenticated device signature required")
    parts = authorization.removeprefix("WD-HMAC ").split(":")
    if len(parts) != 4:
        raise HTTPException(status_code=401, detail="Malformed device signature")
    device_id, timestamp, nonce, supplied_signature = parts
    if not re.fullmatch(DEVICE_ID_PATTERN, device_id) or (
        expected_device is not None and device_id != expected_device
    ):
        raise HTTPException(status_code=401, detail="Device identity mismatch")
    if not timestamp.isascii() or not timestamp.isdecimal():
        raise HTTPException(status_code=401, detail="Malformed signature timestamp")
    if not NONCE_PATTERN.fullmatch(nonce):
        raise HTTPException(status_code=401, detail="Malformed signature nonce")
    now = int(time.time())
    signed_at = int(timestamp)
    if abs(now - signed_at) > AUTH_CLOCK_SKEW_SECONDS:
        raise HTTPException(status_code=401, detail="Signature expired")
    if not re.fullmatch(r"[0-9a-f]{64}", supplied_signature):
        raise HTTPException(status_code=401, detail="Malformed signature digest")

    expected_signature = _signature(secret, method, path, timestamp, nonce, body)
    if not hmac.compare_digest(expected_signature, supplied_signature):
        raise HTTPException(status_code=401, detail="Invalid device signature")

    for key, expiry in tuple(auth_nonces.items()):
        if expiry <= now:
            auth_nonces.pop(key, None)
    nonce_key = (device_id, nonce)
    if nonce_key in auth_nonces:
        raise HTTPException(status_code=401, detail="Signature nonce was already used")
    auth_nonces[nonce_key] = now + AUTH_CLOCK_SKEW_SECONDS
    return device_id


async def _authenticate_request(request: Request, body: bytes, expected_device: str | None = None) -> str:
    return _verify_auth(
        request.headers.get("authorization"),
        request.method,
        _canonical_path(request.url.path, request.url.query),
        body,
        expected_device,
    )


def _authenticate_websocket(websocket: WebSocket, expected_device: str | None = None) -> str:
    query = websocket.scope.get("query_string", b"").decode("ascii")
    return _verify_auth(
        websocket.headers.get("authorization"),
        "GET",
        _canonical_path(websocket.scope["path"], query),
        b"",
        expected_device,
    )


async def _close_peer(peer: WebSocket, code: int = 4000) -> None:
    try:
        await peer.send_json({"type": "disconnected", "reason": "session_expired"})
    except (RuntimeError, WebSocketDisconnect):
        pass
    try:
        await peer.close(code=code)
    except (RuntimeError, WebSocketDisconnect):
        pass


async def _expire_sessions() -> None:
    while True:
        await asyncio.sleep(5)
        now = time.time()
        for session_id, session in tuple(sessions.items()):
            if session.expires_at > now:
                continue
            if session.closed:
                continue
            session.closed = True
            for peer in tuple(session.peers.values()):
                await _close_peer(peer)
            session.peers.clear()
            sessions.pop(session_id, None)


@asynccontextmanager
async def lifespan(_: FastAPI):
    cleanup = asyncio.create_task(_expire_sessions())
    try:
        yield
    finally:
        cleanup.cancel()
        try:
            await cleanup
        except asyncio.CancelledError:
            pass
        hosts.clear()
        sessions.clear()
        auth_nonces.clear()


app = FastAPI(title="WinDroid Remote Signaling", version="0.3.0", lifespan=lifespan)


@app.get("/health")
async def health() -> dict[str, str]:
    return {"status": "ok", "service": "signaling", "version": "0.3.0"}


@app.get("/v1/hosts")
async def list_hosts(request: Request) -> dict[str, list[str]]:
    await _authenticate_request(request, b"")
    return {"hosts": sorted(hosts)}


@app.post("/v1/sessions", status_code=201)
async def create_session(request: Request) -> dict[str, str | int]:
    body = await request.body()
    device_id = await _authenticate_request(request, body)
    try:
        payload = CreateSession.model_validate_json(body)
    except (ValidationError, ValueError) as error:
        raise HTTPException(status_code=422, detail="Malformed session request") from error
    if payload.device_id != device_id:
        raise HTTPException(status_code=401, detail="Authenticated identity does not match device_id")

    host = hosts.get(payload.host_id)
    if host is None:
        raise HTTPException(status_code=409, detail="Windows host is not connected")

    now = time.time()
    session_id = uuid4().hex
    session = Session(
        session_id=session_id,
        host_id=payload.host_id,
        device_id=device_id,
        created_at=now,
        expires_at=now + SESSION_TTL_SECONDS,
    )
    sessions[session_id] = session
    try:
        await host.send_json(
            {
                "type": "session.requested",
                "session_id": session_id,
                "device_id": device_id,
                "expires_in_seconds": SESSION_TTL_SECONDS,
            }
        )
    except (RuntimeError, WebSocketDisconnect) as error:
        sessions.pop(session_id, None)
        hosts.pop(payload.host_id, None)
        raise HTTPException(status_code=409, detail="Windows host disconnected") from error
    return {"session_id": session_id, "expires_in_seconds": SESSION_TTL_SECONDS}


@app.websocket("/v1/hosts/{host_id}")
async def host_signaling(websocket: WebSocket, host_id: str) -> None:
    try:
        _authenticate_websocket(websocket, host_id)
    except HTTPException as error:
        await websocket.close(code=4401 if error.status_code == 401 else 1011, reason=error.detail)
        return

    if not re.fullmatch(DEVICE_ID_PATTERN, host_id):
        await websocket.close(code=4400, reason="Invalid host identifier")
        return
    if host_id in hosts:
        await websocket.close(code=4409, reason="Host is already connected")
        return
    await websocket.accept()
    hosts[host_id] = websocket
    try:
        while True:
            try:
                payload = host_control_adapter.validate_python(await websocket.receive_json())
            except (ValidationError, ValueError, TypeError):
                logger.warning("Rejected malformed host control message")
                await websocket.close(code=1008, reason="Malformed host control message")
                return
            logger.info("Received host control message: %s", type(payload).__name__)
            if isinstance(payload, Heartbeat):
                await websocket.send_json({"type": "heartbeat", "sequence": payload.sequence})
                continue
            session = sessions.get(payload.session_id)
            if session is None or session.host_id != host_id or session.closed:
                logger.warning("Host control message referenced an unavailable session")
                await websocket.send_json({"type": "error", "code": "unknown_session"})
                continue
            if isinstance(payload, Approve):
                session.approved = True
                event = {"type": "session.approved", "session_id": session.session_id}
                logger.info("Host approved a streaming session")
            else:
                session.closed = True
                event = {
                    "type": "session.rejected",
                    "session_id": session.session_id,
                    "reason": payload.reason,
                }
            viewer = session.peers.get("viewer")
            if viewer is not None:
                await viewer.send_json(event)
            await websocket.send_json(event)
            if session.closed:
                sessions.pop(session.session_id, None)
    except WebSocketDisconnect:
        pass
    finally:
        if hosts.get(host_id) is websocket:
            hosts.pop(host_id, None)
        for session_id, session in tuple(sessions.items()):
            if session.host_id == host_id:
                session.closed = True
                for peer in tuple(session.peers.values()):
                    await _close_peer(peer, code=4001)
                sessions.pop(session_id, None)


@app.websocket("/v1/sessions/{session_id}")
async def session_signaling(websocket: WebSocket, session_id: str) -> None:
    role = websocket.query_params.get("role")
    if role not in ("host", "viewer"):
        await websocket.close(code=4400, reason="Role must be host or viewer")
        return
    session = sessions.get(session_id)
    if session is None or session.closed:
        await websocket.close(code=4404, reason="Session not found")
        return
    expected_device = session.host_id if role == "host" else session.device_id
    try:
        _authenticate_websocket(websocket, expected_device)
    except HTTPException as error:
        await websocket.close(code=4401 if error.status_code == 401 else 1011, reason=error.detail)
        return
    if role == "host" and not session.approved:
        await websocket.close(code=4403, reason="Host must approve the session first")
        return
    if role in session.peers:
        await websocket.close(code=4409, reason="This session role is already connected")
        return

    await websocket.accept()
    session.peers[role] = websocket
    try:
        await websocket.send_json(
            {
                "type": "session.approved" if session.approved else "session.pending",
                "session_id": session.session_id,
                "expires_in_seconds": max(0, int(session.expires_at - time.time())),
            }
        )
        for queued in session.pending[role]:
            await websocket.send_json(queued)
        session.pending[role].clear()
        while True:
            try:
                message = signal_adapter.validate_python(await websocket.receive_json())
            except (ValidationError, ValueError, TypeError):
                await websocket.close(code=1008, reason="Malformed signaling message")
                return
            if isinstance(message, Heartbeat):
                session.expires_at = time.time() + SESSION_TTL_SECONDS
                response = {"type": "heartbeat", "sequence": message.sequence}
                await websocket.send_json(response)
                peer = session.peers.get("host" if role == "viewer" else "viewer")
                if peer is not None:
                    await peer.send_json(response)
                continue
            if isinstance(message, Disconnect):
                session.closed = True
                event = {"type": "disconnected", "reason": message.reason}
                peer = session.peers.get("host" if role == "viewer" else "viewer")
                if peer is not None:
                    await peer.send_json(event)
                sessions.pop(session_id, None)
                return
            if not session.approved:
                await websocket.close(code=4403, reason="Session has not been approved")
                return
            if isinstance(message, Offer) and role != "viewer":
                await websocket.close(code=1008, reason="Only the viewer may send an SDP offer")
                return
            if isinstance(message, Answer) and role != "host":
                await websocket.close(code=1008, reason="Only the host may send an SDP answer")
                return
            peer = session.peers.get("host" if role == "viewer" else "viewer")
            if peer is not None:
                await peer.send_json(message.model_dump())
            else:
                pending = session.pending["host" if role == "viewer" else "viewer"]
                if len(pending) >= MAX_QUEUED_SIGNAL_MESSAGES:
                    await websocket.close(code=1008, reason="Signaling peer queue is full")
                    return
                pending.append(message.model_dump())
    except WebSocketDisconnect:
        pass
    finally:
        if session.peers.get(role) is websocket:
            session.peers.pop(role, None)
        if not session.closed:
            session.closed = True
            for peer in tuple(session.peers.values()):
                await _close_peer(peer, code=4001)
            session.peers.clear()
            sessions.pop(session_id, None)
