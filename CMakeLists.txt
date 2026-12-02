cmake_minimum_required(VERSION 3.24)
project(WinDroidRemote VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(WD_BUILD_HOST "Build the Qt Windows host when Qt 6 is installed" ON)
option(WD_BUILD_TESTS "Build native unit tests" ON)
option(WD_ENABLE_WEBRTC "Fetch and link the pinned Windows WebRTC distribution" ON)
set(WD_WEBRTC_ROOT "" CACHE PATH "Path to the extracted libwebrtc-x64-release directory")

add_library(windroid_protocol INTERFACE)
target_include_directories(windroid_protocol INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/shared/cpp)

if(WIN32)
  add_library(windroid_capture STATIC
    host/src/capture/MonitorEnumerator.cpp
    host/src/capture/WgcCapture.cpp
    host/src/graphics/D3D11Device.cpp
  )
  target_include_directories(windroid_capture PUBLIC host/src)
  target_compile_definitions(windroid_capture PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
  target_compile_options(windroid_capture PRIVATE /W4 /permissive- /EHsc)
  target_link_libraries(windroid_capture PUBLIC d3d11 dxgi windowsapp user32)

  add_library(windroid_input STATIC
    host/src/input/CoordinateMapper.cpp
    host/src/input/MouseController.cpp
    host/src/input/KeyboardController.cpp
    host/src/input/InputValidator.cpp
    host/src/input/InputSessionManager.cpp
    host/src/input/InputController.cpp
  )
  target_include_directories(windroid_input PUBLIC host/src shared/cpp)
  target_compile_definitions(windroid_input PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
  target_compile_options(windroid_input PRIVATE /W4 /permissive- /EHsc)
  target_link_libraries(windroid_input PUBLIC user32)
endif()

if(WD_BUILD_HOST)
  find_package(Qt6 6.8.0 EXACT REQUIRED COMPONENTS Core Widgets Network)
  if(WIN32 AND WD_ENABLE_WEBRTC)
    if(NOT WD_WEBRTC_ROOT)
      include(FetchContent)
      FetchContent_Declare(wd_libwebrtc
        URL https://github.com/webrtc-sdk/libwebrtc/releases/download/libwebrtc.m150.7871.01/libwebrtc-win-x64-release.zip
        URL_HASH SHA256=7c1fe2d4c7624567bd3205ce783d917575bcaef39d6921f0eca52695984d0ffd
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      )
      FetchContent_GetProperties(wd_libwebrtc)
      if(NOT wd_libwebrtc_POPULATED)
        FetchContent_Populate(wd_libwebrtc)
      endif()
      set(WD_WEBRTC_ROOT "${wd_libwebrtc_SOURCE_DIR}/libwebrtc-x64-release")
    endif()

    set(WD_WEBRTC_DLL "${WD_WEBRTC_ROOT}/lib/libwebrtc.dll")
    set(WD_WEBRTC_IMPLIB "${WD_WEBRTC_ROOT}/lib/libwebrtc.dll.lib")
    if(NOT EXISTS "${WD_WEBRTC_ROOT}/include/libwebrtc.h" OR
       NOT EXISTS "${WD_WEBRTC_DLL}" OR
       NOT EXISTS "${WD_WEBRTC_IMPLIB}")
      message(FATAL_ERROR
        "WD_WEBRTC_ROOT must contain the pinned Windows x64 libwebrtc headers, DLL, and import library.")
    endif()

    add_library(windroid_webrtc SHARED IMPORTED GLOBAL)
    set_target_properties(windroid_webrtc PROPERTIES
      IMPORTED_LOCATION "${WD_WEBRTC_DLL}"
      IMPORTED_IMPLIB "${WD_WEBRTC_IMPLIB}"
      INTERFACE_INCLUDE_DIRECTORIES "${WD_WEBRTC_ROOT}/include"
      INTERFACE_COMPILE_DEFINITIONS "LIB_WEBRTC_API_DLL;RTC_DESKTOP_DEVICE"
    )
  endif()

  if(Qt6_FOUND)
    qt_standard_project_setup()
    qt_add_executable(windroid-host WIN32
      host/src/main.cpp
      host/src/host_window.cpp
      host/src/host_window.h
      host/src/ui/CapturePreviewWidget.cpp
      host/src/ui/CapturePreviewWidget.h
      host/src/update/UpdateChecker.cpp
      host/src/update/UpdateChecker.h
      $<$<PLATFORM_ID:Windows>:host/resources/windroid.rc>
    )
    qt_add_resources(windroid-host "app_resources"
      PREFIX "/"
      FILES host/resources/windroid.png
    )
    target_link_libraries(windroid-host PRIVATE Qt6::Core Qt6::Widgets Qt6::Network windroid_protocol windroid_capture windroid_input Wtsapi32 Psapi)
    if(WIN32 AND WD_ENABLE_WEBRTC)
      target_sources(windroid-host PRIVATE
        host/src/stream/CapturedFrameAdapter.cpp
        host/src/stream/DesktopVideoSource.cpp
        host/src/stream/VideoTrackManager.cpp
        host/src/stream/StreamStatistics.cpp
        host/src/stream/WebRtcPeerManager.cpp
        host/src/stream/SignalingClient.cpp
      )
      target_link_libraries(windroid-host PRIVATE windroid_webrtc)
      add_custom_command(TARGET windroid-host POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${WD_WEBRTC_DLL}" "$<TARGET_FILE_DIR:windroid-host>/libwebrtc.dll"
      )
    endif()
    target_compile_definitions(windroid-host PRIVATE QT_NO_KEYWORDS)
    if(MSVC)
      target_compile_options(windroid-host PRIVATE /openmp)
    endif()
    if(WIN32)
      find_program(WD_WINDEPLOYQT_EXECUTABLE
        NAMES windeployqt
        HINTS "${Qt6_DIR}/../../../bin"
        REQUIRED
      )
      add_custom_command(TARGET windroid-host POST_BUILD
        COMMAND "${WD_WINDEPLOYQT_EXECUTABLE}"
          $<IF:$<CONFIG:Debug>,--debug,--release>
          --no-translations
          "$<TARGET_FILE:windroid-host>"
        COMMENT "Deploying Qt runtime dependencies for windroid-host"
        VERBATIM
      )
    endif()
  else()
    message(WARNING "Qt 6 was not found; windroid-host is not configured. Install Qt 6.5+ to build the host.")
  endif()
endif()

if(WD_BUILD_TESTS)
  enable_testing()
  add_executable(protocol_tests tests/cpp/protocol_tests.cpp)
  target_link_libraries(protocol_tests PRIVATE windroid_protocol)
  add_test(NAME protocol_tests COMMAND protocol_tests)
  if(WIN32)
    add_executable(capture_tests tests/cpp/capture_tests.cpp)
    target_link_libraries(capture_tests PRIVATE windroid_capture)
    add_test(NAME capture_unit COMMAND capture_tests)

    add_executable(input_tests tests/cpp/input_tests.cpp)
    target_link_libraries(input_tests PRIVATE windroid_input windroid_capture)
    add_test(NAME input_tests COMMAND input_tests)

    add_executable(video_test_pattern WIN32 tests/cpp/video_test_pattern.cpp)
    target_link_libraries(video_test_pattern PRIVATE user32 gdi32)

    add_executable(capture_integration_tests tests/cpp/capture_integration_tests.cpp)
    target_link_libraries(capture_integration_tests PRIVATE windroid_capture)
    add_test(NAME capture_integration COMMAND capture_integration_tests)
    set_tests_properties(capture_integration PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77 LABELS "desktop;integration")
    if(TARGET windroid-host)
      add_test(NAME qt_shutdown COMMAND windroid-host --shutdown-test)
      set_tests_properties(qt_shutdown PROPERTIES TIMEOUT 20 ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:C:/Qt/6.8.0/msvc2022_64/bin")
    endif()
    if(TARGET windroid_webrtc)
      add_executable(webrtc_dependency_smoke tests/cpp/webrtc_dependency_smoke.cpp)
      target_link_libraries(webrtc_dependency_smoke PRIVATE windroid_webrtc)
      add_test(NAME webrtc_dependency_smoke COMMAND webrtc_dependency_smoke)
      set_tests_properties(webrtc_dependency_smoke PROPERTIES TIMEOUT 30)
      add_executable(webrtc_frame_adapter_tests
        tests/cpp/webrtc_frame_adapter_tests.cpp
        host/src/stream/CapturedFrameAdapter.cpp
      )
      target_link_libraries(webrtc_frame_adapter_tests PRIVATE windroid_capture windroid_webrtc)
      if(MSVC)
        target_compile_options(webrtc_frame_adapter_tests PRIVATE /openmp)
      endif()
      add_test(NAME webrtc_frame_adapter COMMAND webrtc_frame_adapter_tests)
      set_tests_properties(webrtc_frame_adapter PROPERTIES TIMEOUT 30)
      add_custom_command(TARGET webrtc_dependency_smoke POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${WD_WEBRTC_DLL}" "$<TARGET_FILE_DIR:webrtc_dependency_smoke>/libwebrtc.dll"
      )
      add_custom_command(TARGET webrtc_frame_adapter_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${WD_WEBRTC_DLL}" "$<TARGET_FILE_DIR:webrtc_frame_adapter_tests>/libwebrtc.dll"
      )
    endif()
  endif()
endif()
