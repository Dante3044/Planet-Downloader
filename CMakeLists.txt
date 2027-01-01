cmake_minimum_required(VERSION 3.21)
project(PlanetDownloader VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(PD_BUILD_APP "Build the Windows desktop shell" ${WIN32})
option(PD_BUILD_TESTS "Build core tests" ON)
set(PD_WEBVIEW2_DIR "" CACHE PATH "Extracted Microsoft.Web.WebView2 NuGet package")

find_package(CURL CONFIG QUIET)  # vcpkg and upstream builds ship a config package
if(NOT CURL_FOUND)
  find_package(CURL REQUIRED)
endif()
find_package(Threads REQUIRED)
find_package(nlohmann_json CONFIG QUIET)

add_library(pd_core STATIC
  native/src/core/util.cpp
  native/src/core/store.cpp
  native/src/core/engine.cpp
  native/src/core/process.cpp
  native/src/core/media.cpp
  native/src/core/controller.cpp)
target_include_directories(pd_core PUBLIC native/include)
target_link_libraries(pd_core PUBLIC CURL::libcurl Threads::Threads)
if(nlohmann_json_FOUND)
  target_link_libraries(pd_core PUBLIC nlohmann_json::nlohmann_json)
else()
  set(PD_JSON_INCLUDE "" CACHE PATH "Directory containing nlohmann/json.hpp")
  target_include_directories(pd_core PUBLIC ${PD_JSON_INCLUDE})
endif()
if(MSVC)
  target_compile_options(pd_core PUBLIC /utf-8 /W3)
  target_compile_definitions(pd_core PUBLIC _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(pd_core PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()
if(WIN32)
  target_compile_definitions(pd_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
endif()

if(PD_BUILD_APP)
  if(NOT EXISTS "${PD_WEBVIEW2_DIR}/build/native/include/WebView2.h")
    message(FATAL_ERROR "Set PD_WEBVIEW2_DIR to the extracted Microsoft.Web.WebView2 package")
  endif()
  set(PD_UI_HTML "${CMAKE_SOURCE_DIR}/dist/index.html")
  if(NOT EXISTS "${PD_UI_HTML}")
    message(FATAL_ERROR "UI not built: run 'npm ci && npm run build' first")
  endif()
  set(PD_ICON "${CMAKE_SOURCE_DIR}/assets/app.ico")
  enable_language(RC)
  configure_file(native/resources/app.rc.in app.rc @ONLY)
  add_executable(PlanetDownloader WIN32
    native/src/win/main.cpp
    native/src/win/platform.cpp
    native/src/win/webview.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/app.rc)
  target_include_directories(PlanetDownloader PRIVATE "${PD_WEBVIEW2_DIR}/build/native/include" native/src/win)
  target_link_libraries(PlanetDownloader PRIVATE pd_core
    dwmapi shell32 shlwapi ole32 oleaut32 uuid user32 gdi32 advapi32 crypt32 winhttp rasapi32 iphlpapi comdlg32 comctl32)
  if(MSVC)
    target_link_options(PlanetDownloader PRIVATE /MANIFEST:NO)  # manifest comes from app.rc
  endif()
  # Loaded at runtime, so no import library is needed.
  add_custom_command(TARGET PlanetDownloader POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${PD_WEBVIEW2_DIR}/build/native/x64/WebView2Loader.dll" $<TARGET_FILE_DIR:PlanetDownloader>)
  install(TARGETS PlanetDownloader RUNTIME DESTINATION .)
  install(FILES "${PD_WEBVIEW2_DIR}/build/native/x64/WebView2Loader.dll" DESTINATION .)
endif()

if(PD_BUILD_TESTS)
  enable_testing()
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_executable(pd_tests native/tests/core_tests.cpp)
  target_link_libraries(pd_tests PRIVATE pd_core)
  add_test(NAME core COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/native/tests/run_tests.py $<TARGET_FILE:pd_tests>)
endif()
