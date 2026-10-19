# Phase 1 verification — 2026-10-19

Repository: `C:/Users/asus/OneDrive/Desktop/WinDroid Remote`.

## Final results

| Check | Result | Evidence |
| --- | --- | --- |
| Visual Studio 2022 x64 CMake configure | PASS | Generator `Visual Studio 17 2022`, architecture `x64`, Qt prefix `C:/Qt/6.8.0/msvc2022_64` |
| Windows Qt host compilation/link | PASS | Debug GUI executable, MSVC 19.44.35229.0; no final compilation errors |
| Native protocol tests | PASS | CTest: 1/1 passed, 0 failed; Debug configuration keeps assertions enabled |
| Official Gradle wrapper generation | PASS | Gradle 8.9 `wrapper` task generated scripts, properties and 43,504-byte JAR |
| Android debug APK | PASS | `assembleDebug`: BUILD SUCCESSFUL in 2m 8s; 35 actionable tasks, 18 executed, 17 up-to-date |
| APK signature | PASS | SDK `apksigner verify --verbose`: v2 signature verified, one signer |
| Python tests | PASS | pytest: 4 passed, 0 failed, 1 dependency deprecation warning |
| Live FastAPI server | PASS | Uvicorn subprocess served HTTP health and relayed a WebSocket message over loopback TCP; subprocess cleaned up |
| Qt runtime startup | PASS | Hidden launch reached input-idle and reported `Responding=True` |
| Qt clean-shutdown automation | FAIL | Hidden-window `CloseMainWindow()` returned false; test-owned process terminated in cleanup. This does not establish a product shutdown defect. |
| Android device/emulator execution | NOT RUN | APK build/signature verification only; no rendering, interaction or device tests claimed |

The requested application-build verification passed. Phase 2 was not started. This is not certification of all original production requirements or a complete Phase 1 feature audit.

## Exact toolchain locations

- Visual Studio: `C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools`
- Compiler: `C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/cl.exe` (reports 19.44.35229)
- Windows SDK selected by CMake: 10.0.26100.0
- Qt: `C:/Qt/6.8.0/msvc2022_64`, version 6.8.0
- JDK: `C:/Program Files/Microsoft/jdk-17.0.20.101-hotspot`, reports OpenJDK 17.0.20.1
- Android SDK: `C:/Users/asus/AppData/Local/Android/Sdk`
- SDK platforms: android-34 pre-existing; android-35 revision 2 added for compileSdk/targetSdk 35
- SDK build-tools: 34.0.0, pre-existing and used for signature verification
- Android Gradle Plugin: 8.7.3; Kotlin and Compose compiler plugin: 2.0.21; Gradle: 8.9
- Python: 3.12.10; isolated environment at `.venv`; FastAPI 0.115.6, Uvicorn 0.34.0, Pydantic 2.10.4, pytest 8.3.4, HTTPX 0.28.1

MSVC, Qt and the Android SDK were not reinstalled. Java 25 was not used for Gradle 8.9. Compatibility reference: [AGP 8.7 release notes](https://developer.android.com/build/releases/agp-8-7-0-release-notes).

## Deliverables

- [Windows host executable](../out/vs2022/Debug/windroid-host.exe): 88,064 bytes, Debug x64. Qt debug DLLs/plugins were deployed beside it; this is not an installer or a standalone single-file distribution.
- [Native test executable](../out/vs2022/Debug/protocol_tests.exe): 75,264 bytes.
- [Android debug APK](../android/app/build/outputs/apk/debug/app-debug.apk): 9,445,032 bytes, application ID `com.windroid.remote`, version 0.1.0 (1), minSdk 26.
- APK SHA-256: `0c6c02b556b76ac048b221d58ce992b27b623decd227f52360b72c96eb69810c`.
- [Gradle wrapper JAR](../android/gradle/wrapper/gradle-wrapper.jar) SHA-256: `498495120a03b9a6ab5d155f5de3c8f0d986a449153702fb80fc80e134484f17`.
- Wrapper distribution SHA-256: `d725d707bfabd4dfdc958c624003b3c80accc03f7037b5122c4b1d0ef15cecab` (recorded in wrapper properties).

## Failures encountered and resolutions

1. Initial CMake configuration reported `No CMAKE_CXX_COMPILER could be found`. Its underlying MSBuild error was `MSB6001: Invalid command line switch for "CL.exe". System.ArgumentException: Item has already been added. Key in dictionary: 'PATH' Key being added: 'Path'`. Normalizing the child process's PATH resolved it; the compiler was installed throughout.
2. Sandbox network restrictions blocked pip/Gradle downloads. Approved retries succeeded. Dependencies were installed into the project virtual environment and Gradle caches, not the system Python environment.
3. A Python room-cleanup test asserted immediately after an asynchronous disconnect, before the server finished processing it. The test now checks cleanup after the client lifecycle has completed. Server cleanup also now uses `finally` so it executes on exceptional exits.
4. The first Android build failed at `:app:checkDebugDuplicateClasses` with `Could not move temporary workspace (...) to immutable location (...)` in the Gradle cache under OneDrive. This was a cache operation failure, not a duplicate-class diagnostic. Retrying with a fresh cache outside OneDrive, `--no-watch-fs` and `--max-workers=2` succeeded. The exact cause of the filesystem rename failure was not established.
5. The original Qt target used the console subsystem. It is now explicitly a `WIN32` GUI executable. A subsequent hidden launch was responsive, but the automated main-window close check failed as noted above.
6. Direct execution of the PowerShell build script was blocked in one restricted tool environment by execution policy. The VS Code task and inline CMake commands succeeded. No execution-policy change was made.

Non-fatal messages: optional Vulkan headers were not found; Qt deployment warned about absent dxcompiler/dxil and unset VCINSTALLDIR; Android packaged `libandroidx.graphics.path.so` without stripping; Starlette emitted an AnyIO BlockingPortal deprecation warning. No remaining C++ or Kotlin compiler errors were reported.

## Files created or changed in this verification

Created:

- [Official Unix wrapper](../android/gradlew), [Windows wrapper](../android/gradlew.bat), [wrapper properties](../android/gradle/wrapper/gradle-wrapper.properties), [wrapper JAR](../android/gradle/wrapper/gradle-wrapper.jar).
- [Windows build script](../scripts/build-windows.ps1) and [VS Code task](../.vscode/tasks.json).
- [Live server integration test](../server/tests/test_live_server.py).
- This report.

Changed:

- [CMake configuration](../CMakeLists.txt): require exact Qt 6.8.0 and build host as Windows GUI executable.
- [Android app build configuration](../android/app/build.gradle.kts): enable Compose and align Java/Kotlin JVM targets to 17.
- [Server implementation](../server/app/main.py): unconditional room cleanup.
- [HTTP/relay tests](../server/tests/test_health.py) and [room lifecycle test](../server/tests/test_phase1.py): replace trivial smoke assertions with behavioral checks.
- [Python requirements](../server/requirements.txt): add HTTPX 0.28.1 for tests.
- [Ignore rules](../.gitignore) and [setup/build instructions](../README.md).

Generated build products, dependencies and caches remain ignored; the official wrapper files are source deliverables. No commits were created.

## Reproduce and next checks

Use the exact commands in [README](../README.md). Windows tests must use `-C Debug` for the current assert-based test implementation. The successful Gradle cache is `C:/Users/asus/AppData/Local/Temp/windroid-gradle-8.9-verification`.

Remaining runtime checks: install/run the APK on an Android device/emulator, inspect the Windows UI interactively and verify normal close. Capture, WebRTC, pairing, authenticated input, hardware encoding, audio, TURN and production deployment remain unimplemented/unverified. The signaling skeleton remains unauthenticated and should be run on loopback for this verification.
