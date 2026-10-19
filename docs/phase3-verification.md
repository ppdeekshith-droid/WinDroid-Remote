# Phase 3 verification — Windows-to-Android Wi-Fi video

**Status: implementation and build checks pass; end-to-end Phase 3 is not verified.**

This report records the current implementation and only claims results actually observed. In particular, it does not claim that a phone received or displayed the Windows desktop.

## 1. Source files

### Added

- `host/src/stream/CapturedFrameAdapter.h/.cpp` — validates and converts CPU BGRA capture frames to bounded-size I420 frames.
- `host/src/stream/DesktopVideoSource.h/.cpp` — adapts the converted frame to the selected WebRTC video source.
- `host/src/stream/VideoTrackManager.h/.cpp` — creates the outgoing video track and constrains codec preferences to H.264.
- `host/src/stream/WebRtcPeerManager.h/.cpp` — owns the peer, creates an answer to the Android offer, exchanges ICE candidates, submits frames, and reports local frame statistics.
- `host/src/stream/SignalingClient.h/.cpp` — authenticated WinHTTP TLS WebSockets, Windows-side session approval signaling, and peer lifetime management.
- `host/src/stream/StreamStatistics.h/.cpp` — capture/submission/conversion counters.
- `tests/cpp/webrtc_dependency_smoke.cpp` and `tests/cpp/webrtc_frame_adapter_tests.cpp`.
- `android/app/src/main/java/com/windroid/remote/{SignalingClient.kt,WebRtcClient.kt,RemoteVideoRenderer.kt,ConnectionRepository.kt,StreamStatistics.kt}`.
- `server/tests/test_signaling.py` — authentication, approval, SDP/ICE relay, heartbeat, malformed-message, and disconnect cases.
- This report.

### Modified

- `CMakeLists.txt` — pins and imports the Windows WebRTC distribution, links the host modules, copies the runtime DLL, and builds native smoke/adapter tests.
- `android/app/build.gradle.kts`, `android/gradle/verification-metadata.xml`, and `android/app/src/main/AndroidManifest.xml` — pins dependencies/checksums, packages WebRTC, and grants internet permission without enabling cleartext traffic. The debug source set permits user-installed CA roots for authorized local testing only.
- `android/app/src/main/java/com/windroid/remote/MainActivity.kt` — Compose setup/discovery/session UI, approval wait state, renderer, and statistics.
- `server/app/main.py` — HMAC-authenticated device discovery/session APIs; host approval; bounded SDP/ICE relay; heartbeat/session expiration and disconnect cleanup.
- `server/tests/test_health.py`, `server/tests/test_live_server.py`; `server/tests/test_phase1.py` was removed because it asserted the obsolete open-relay protocol.
- `host/src/host_window.h`, `host/src/main.cpp`, `host/src/host_window.cpp` — optional signaling configuration, explicit approval prompt, capture readback reuse, and remote-session capture cleanup.
- `README.md` — current build, setup, security, and verification state.

## 2. WebRTC dependency revision, provenance, hashes, and compatibility

| Platform | Pinned dependency | Source and artifact integrity |
| --- | --- | --- |
| Windows x64 | `webrtc-sdk/libwebrtc`, release `libwebrtc.m150.7871.01`; file `libwebrtc-win-x64-release.zip` | [Release](https://github.com/webrtc-sdk/libwebrtc/releases/tag/libwebrtc.m150.7871.01); SHA-256 `7c1fe2d4c7624567bd3205ce783d917575bcaef39d6921f0eca52695984d0ffd`, enforced by CMake `URL_HASH`. |
| Android | Maven Central `io.github.webrtc-sdk:android:150.7871.01` | [AAR](https://repo1.maven.org/maven2/io/github/webrtc-sdk/android/150.7871.01/android-150.7871.01.aar); SHA-256 `0a1627b1a48c2bc17d9a40d62fc47bd45166f44a311e95917f147c402de379b0`, enforced by Gradle dependency verification. The SDK changelog identifies upstream engine commit `73cb8180f7258ee292878d6edd05177f41883962`. |

Both artifacts use the M150.7871.01 distribution label. The Android changelog supplies the engine commit above; the Windows wrapper archive does not identify a corresponding immutable upstream WebRTC source commit or publish a complete reproducible GN argument set in its packaged metadata. Thus, the Windows binary is pinned exactly by release asset and SHA-256, but a common engine source commit and fully reproducible upstream build flags cannot be independently established from the distribution. This is recorded rather than inferred.

The Windows package contains x64 headers, an import library, and `libwebrtc.dll`; the binary was inspected as x64 and its runtime dependencies were checked for MSVC ABI compatibility (no dynamic MSVC runtime DLL imports; static runtime linkage). The host consumes the DLL with `LIB_WEBRTC_API_DLL` and `RTC_DESKTOP_DEVICE` defined. These are consumer compile definitions, not claims about unpublished GN build arguments.

APK inspection confirmed WebRTC native libraries for `arm64-v8a`, `armeabi-v7a`, `x86`, and `x86_64`. Dependency verification is enabled. JCenter is not used.

### License record

- The Windows wrapper distribution includes an MIT license; upstream WebRTC components are Apache-2.0.
- The Android AAR POM declares BSD-3-Clause. The `webrtc-sdk/android` source distribution is MIT-licensed; bundled upstream WebRTC components are Apache-2.0.
- OkHttp `4.12.0` is Apache-2.0.
- Review the respective release/package license and NOTICE files when redistributing the binaries, including their transitive third-party notices.

## 3. Windows build results

Command:

```powershell
cmake --build out\phase2 --config Debug --parallel 4
```

**PASS.** The MSVC 2022 x64 Debug build compiled and linked the Windows host with the pinned WebRTC DLL.

`ctest --test-dir out\phase2 -C Debug --output-on-failure`: **6/6 passed**:

1. `protocol_tests`
2. `capture_unit`
3. `capture_integration`
4. `qt_shutdown`
5. `webrtc_dependency_smoke`
6. `webrtc_frame_adapter`

The smoke test establishes that the library initializes and its source/factory API can be used by this executable. It does not establish successful peer negotiation or media encoding.

## 4. Android APK build results

`assembleDebug` with JDK 17 and Gradle 8.9: **BUILD SUCCESSFUL**. The APK was produced at `android/app/build/outputs/apk/debug/app-debug.apk` (62,612,697 bytes); SHA-256 `61d3222958f41b34ccfcae432cf35dba3655b990fd580e12f554ce1131b89927`.

Kotlin compilation, resource processing, JNI packaging, and APK assembly passed. No install or runtime test is implied by this build result.

## 5. Signaling and unit-test results

`.\.venv\Scripts\python.exe -m pytest server\tests -q -p no:cacheprovider`: **7 passed**, with one Starlette/AnyIO deprecation warning.

The tests cover authenticated discovery and session creation, explicit host approval, SDP/ICE relay and queueing, heartbeat extension, graceful and abrupt peer disconnect cleanup, replay/expired/missing authentication, malformed messages, and unknown hosts. The native Windows HMAC/WinHTTP client has not yet been exercised against a live TLS FastAPI server; Python protocol tests are not cross-language interoperability proof.

## 6. Physical Android reception

**NOT RUN.** `adb devices -l` returned no connected devices. The current environment also has no configured signaling URL/device credentials or trusted TLS endpoint. Therefore Windows-to-phone SDP/ICE/DTLS negotiation and actual desktop video display have not been demonstrated.

## 7. FPS, network, and latency

| Metric | Measured result |
| --- | --- |
| Captured steady-state FPS during a separate sustained-motion run | Not measured |
| Encoded FPS / selected encoder / hardware acceleration | Not measured |
| Android decoded FPS | Not measured |
| Android rendered FPS | Not measured |
| Network RTT / packet loss | Not measured |
| Capture-to-display latency | Not measured |
| Sustained 720p30 reception | Not verified |
| 1080p60 | Not attempted |

The earlier Phase 2 60-second test included four capture start/stop cycles and a monitor switch. Its 1,476 published and 739 preview-painted frames are aggregate counts across changing conditions, not a steady-state FPS result. No separate sustained-motion 60 FPS test was run in this phase.

## 8. Current limitations and blockers

- **Physical-device validation is the release blocker.** A real Android phone must connect over the intended Wi-Fi network, receive and display the desktop at the intended 720p30 target, then pass stop/reconnect testing before Phase 3 can be called complete. The sender cap is implemented but has not been measured end-to-end.
- Native WinHTTP HMAC interoperability, TLS WebSocket upgrade, SDP/ICE exchange, H.264 negotiation, decoder behavior, and keyframe recovery remain untested end-to-end.
- The sender currently reuses the existing CPU readback rather than submitting a D3D texture directly. It scales/converts BGRA to I420 at up to 1280x720 and caps submission at 30 FPS as the initial target. This adds CPU work and does not preserve the original WGC capture timestamp in the selected wrapper's public frame API. No claim of zero-copy, low latency, or hardware encoding is made.
- Android and Windows request H.264 capabilities, but actual negotiated codec and hardware/software encoder selection require a real peer test.
- Signaling is designed for a trusted local TLS endpoint; the project does not provision certificates or modify Windows firewall rules. A restrictive operator-managed LAN firewall configuration may still be needed for direct ICE host-candidate connectivity.
- There is no TURN service, remote control, system audio, or Phase 4 implementation.

No Phase 4 work should begin until physical-device video reception and the performance/reconnect requirements above are measured and documented.
