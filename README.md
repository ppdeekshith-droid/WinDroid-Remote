# WinDroid Remote

Windows-to-Android desktop streaming over a local network. The current implementation uses Windows Graphics Capture, native WebRTC video, a FastAPI signaling service, and an Android Compose receiver.

## Phase 3 status

The Windows host, Android APK, and authenticated signaling server build and pass their available automated tests. Phase 3 is **not yet end-to-end verified**: there is no Android device connected to ADB in the current environment, and no physical-phone reception, rendered video, media negotiation, latency, packet-loss, or sustained-motion result is claimed. Do not treat a successful build as proof that streaming works. See the [Phase 3 verification report](docs/phase3-verification.md).

Streaming is intentionally limited to 1280x720 and a 30 FPS submission cap as the initial target. It does not implement remote control, system audio, or internet TURN connectivity. The Windows sender currently reuses the existing CPU readback for preview and streaming, then scales/converts BGRA to I420; the chosen Windows wrapper does not expose a GPU texture submission API. This is not a zero-copy pipeline, and true capture-time timestamp preservation and hardware encoder use have not been verified.

## Dependencies and licenses

- Windows: `webrtc-sdk/libwebrtc` release `libwebrtc.m150.7871.01`, x64 DLL distribution. The archive is pinned by SHA-256 in [`CMakeLists.txt`](CMakeLists.txt); consumer compile definitions are `LIB_WEBRTC_API_DLL` and `RTC_DESKTOP_DEVICE`.
- Android: Maven Central `io.github.webrtc-sdk:android:150.7871.01`; its AAR SHA-256 is pinned in [`android/gradle/verification-metadata.xml`](android/gradle/verification-metadata.xml). The APK contains the `arm64-v8a`, `armeabi-v7a`, `x86`, and `x86_64` WebRTC native libraries.
- Android HTTP/WebSocket: OkHttp `4.12.0`. Gradle dependency verification is enabled; no JCenter dependencies are used.
- Debug APKs additionally trust user-installed CA certificates through a debug-only network security override; cleartext remains disabled. Release builds continue to use system-trusted certificates only.
- The Windows wrapper distribution declares MIT; upstream WebRTC components are Apache-2.0. The Android SDK POM declares BSD-3-Clause and its source distribution includes the WebRTC SDK wrapper license; upstream WebRTC is Apache-2.0. Consult the source distribution notices for transitive components.

The exact versions, hashes, provenance limits, and compatibility evidence are recorded in the [Phase 3 verification report](docs/phase3-verification.md).

## Build and test

Prerequisites: Windows 10/11, Visual Studio 2022 x64 C++ tools, CMake 3.24+, Qt 6.8.0 MSVC 2022 x64, Python 3.11+, Android SDK platform 35, and JDK 17.

Build the Windows host and run native tests from PowerShell:

```powershell
cmake -S . -B out/phase3 -G "Visual Studio 17 2022" -A x64 `
  -DWD_BUILD_HOST=ON -DWD_BUILD_TESTS=ON `
  -DCMAKE_PREFIX_PATH=C:/Qt/6.8.0/msvc2022_64
cmake --build out/phase3 --config Debug --parallel 4
ctest --test-dir out/phase3 -C Debug --output-on-failure
```

CMake downloads the pinned Windows WebRTC archive and verifies its SHA-256. For an already extracted matching package, `WD_WEBRTC_ROOT` can point to its `libwebrtc-x64-release` directory. The Windows build runs `windeployqt` after linking so the host folder contains the matching Qt runtime DLLs and plugins; launch the deployed executable from that folder.

Set a Python virtual environment and run the signaling tests:

```powershell
py -3 -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install -r server/requirements.txt
python -m pytest server/tests -q
```

Build the Android APK:

```powershell
$env:JAVA_HOME = 'C:\Program Files\Microsoft\jdk-17.0.20.101-hotspot'
$env:ANDROID_HOME = 'C:\Users\asus\AppData\Local\Android\Sdk'
Push-Location android
.\gradlew.bat assembleDebug --no-daemon --no-watch-fs --max-workers=2 --console=plain
Pop-Location
```

The debug APK is written to `android/app/build/outputs/apk/debug/app-debug.apk`. A build does not test the app on an Android device.

## Local Wi-Fi setup

1. Provide a TLS-enabled signaling URL reachable by both devices on the LAN. The URL must use a certificate trusted by both Windows and Android, with a host name that resolves to the server's LAN address. The Android app deliberately rejects cleartext HTTP/WS. Do not disable certificate validation.
2. Set the same strong secret (at least 32 UTF-8 bytes) in the server and Windows host. Keep it out of source control and logs.
3. Run the signaling service behind TLS. For example, when TLS certificates are already provisioned:

   ```powershell
   $env:WD_SIGNALING_SECRET = '<shared secret>'
   .\.venv\Scripts\python.exe -m uvicorn app.main:app --app-dir server `
     --host 0.0.0.0 --port 8765 `
     --ssl-keyfile .\tls\server-key.pem --ssl-certfile .\tls\server-cert.pem
   ```

   The TLS files are operator-provided and are not part of this repository. Configure the server host firewall narrowly for the chosen signaling port and trusted LAN; the application does not change Windows firewall rules.
4. In PowerShell, configure the Windows host with a unique device ID and the server URL:

   ```powershell
   $env:WD_SIGNALING_URL = 'https://<trusted-host-name>:8765'
   $env:WD_DEVICE_ID = 'windows-host'
   $env:WD_SIGNALING_SECRET = '<same shared secret>'
   .\out\phase3\Debug\windroid-host.exe
   ```

5. In the Android app, enter that same HTTPS server URL and secret, a different Android device ID, and the Windows host ID. Discover the host or enter its ID, then request a session. Approve the request in the Windows prompt.

Signaling requests and WebSocket upgrades use HMAC authentication with timestamped, single-use nonces. SDP and ICE messages are schema-validated. The server needs no public TURN service for this LAN-only phase; ICE uses host candidates. Network/firewall policy may still prevent direct peer connectivity. No unrestricted inbound firewall rule is installed automatically.

## Historical reports

- [Phase 1 verification](docs/phase1-verification.md) records the original shell/toolchain checks. Its historical descriptions of unauthenticated signaling and not-yet-implemented capture do not describe the current Phase 3 code.
- [Phase 3 verification](docs/phase3-verification.md) is the current source of truth for implementation, build/test results, dependency provenance, and blockers.
