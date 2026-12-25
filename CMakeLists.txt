cmake_minimum_required(VERSION 3.24)

# src/version.h is read at configure time (below) and substituted into the
# runtime manifest template and the MSI ProductVersion. Ninja's RERUN_CMAKE
# rule only watches files it knows CMake listed as inputs, and a header read
# with file(READ) is not one of them - so a version-only bump rebuilt
# tray_icon.cpp (it includes version.h) while leaving the installed
# runtime-manifest.json and project(VERSION) on the OLD number until some
# unrelated edit forced a reconfigure. Declaring the dependency closes that
# gap: touch version.h and the next build reconfigures by itself.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h")

# 从 src/version.h 解析 APP_VERSION "x.y.z" → major/minor/patch（唯一版本源）
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h" _version_h)
if(_version_h MATCHES "APP_VERSION \"([0-9]+)\\.([0-9]+)\\.([0-9]+)\"")
    set(VOXMIC_VERSION_MAJOR ${CMAKE_MATCH_1})
    set(VOXMIC_VERSION_MINOR ${CMAKE_MATCH_2})
    set(VOXMIC_VERSION_PATCH ${CMAKE_MATCH_3})
else()
    message(FATAL_ERROR "Cannot parse APP_VERSION from src/version.h")
endif()

project(VoxMic
    VERSION ${VOXMIC_VERSION_MAJOR}.${VOXMIC_VERSION_MINOR}.${VOXMIC_VERSION_PATCH}
    LANGUAGES C CXX)

set(VOXMIC_PRODUCT_VERSION
    "${VOXMIC_VERSION_MAJOR}.${VOXMIC_VERSION_MINOR}.${VOXMIC_VERSION_PATCH}")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# windows.h 会定义 min/max 宏，与 std::min / std::max 冲突（C2589）。
# 统一在这里定义一次，避免散落在各头文件里（wasapi_output.h 曾单独定义）。
add_compile_definitions(NOMINMAX)

option(VOXMIC_ENABLE_DPDFNET
    "Compile the optional DPDFNet backend and expose it in settings" OFF)
option(VOXMIC_REQUIRE_DPDFNET_PAYLOAD
    "Require verified DPDFNet runtime/model files at configure and install" OFF)
set(VOXMIC_DPDFNET_DEPS_DIR "" CACHE PATH
    "Prepared DPDFNet dependency root (contains runtime/, model/, include/)")

if(VOXMIC_ENABLE_DPDFNET)
    if(VOXMIC_DPDFNET_DEPS_DIR STREQUAL "")
        set(VOXMIC_DPDFNET_RUNTIME_DIR "")
        set(VOXMIC_DPDFNET_MODEL "")
        set(VOXMIC_DPDFNET_INCLUDE_DIR
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dpdfnet/include")
    else()
        set(VOXMIC_DPDFNET_RUNTIME_DIR
            "${VOXMIC_DPDFNET_DEPS_DIR}/runtime")
        set(VOXMIC_DPDFNET_MODEL
            "${VOXMIC_DPDFNET_DEPS_DIR}/model/dpdfnet2_48khz_hr.onnx")
        set(VOXMIC_DPDFNET_INCLUDE_DIR
            "${VOXMIC_DPDFNET_DEPS_DIR}/include")
    endif()

    set(_dpdfnet_c_api_header
        "${VOXMIC_DPDFNET_INCLUDE_DIR}/sherpa-onnx/c-api/c-api.h")
    if(NOT EXISTS "${_dpdfnet_c_api_header}")
        message(FATAL_ERROR
            "DPDFNet is enabled but the pinned C API header is missing: ${_dpdfnet_c_api_header}")
    endif()

    set(_dpdfnet_required_files
        "${VOXMIC_DPDFNET_RUNTIME_DIR}/sherpa-onnx-c-api.dll"
        "${VOXMIC_DPDFNET_RUNTIME_DIR}/onnxruntime.dll"
        "${VOXMIC_DPDFNET_RUNTIME_DIR}/onnxruntime_providers_shared.dll"
        "${VOXMIC_DPDFNET_MODEL}"
        "${_dpdfnet_c_api_header}")
    if(VOXMIC_REQUIRE_DPDFNET_PAYLOAD)
        foreach(_dpdfnet_file IN LISTS _dpdfnet_required_files)
            if(_dpdfnet_file STREQUAL "" OR NOT EXISTS "${_dpdfnet_file}")
                message(FATAL_ERROR
                    "DPDFNet payload is required but missing: ${_dpdfnet_file}")
            endif()
        endforeach()
    endif()
endif()

add_executable(voxmic WIN32
    src/main.cpp
    src/wasapi_output.cpp
    src/device_enum.cpp
    src/socket_client.cpp
    src/adb_control.cpp
    src/tray_icon.cpp
    src/toast_popup.cpp
    src/config.cpp
    src/settings_dialog.cpp
    src/settings_layout.cpp
    src/mic_usage_monitor.cpp
    src/startup_registration.cpp
    src/runtime_paths.cpp
    src/runtime_log.cpp
    src/dsp/dpdfnet_processor.cpp
    src/dsp/rnnoise/celt_lpc.c
    src/dsp/rnnoise/denoise.c
    src/dsp/rnnoise/kiss_fft.c
    src/dsp/rnnoise/nnet.c
    src/dsp/rnnoise/nnet_default.c
    src/dsp/rnnoise/parse_lpcnet_weights.c
    src/dsp/rnnoise/pitch.c
    src/dsp/rnnoise/rnn.c
    src/dsp/rnnoise/rnnoise_tables.c
    src/dsp/rnnoise/rnnoise_data.c
    src/voxmic.rc
)

# `src` on the include path so shared headers (app_state.h) resolve the same way
# from every translation unit, including the ones under src/dsp/.
target_include_directories(voxmic PRIVATE src src/dsp/rnnoise)

if(VOXMIC_ENABLE_DPDFNET)
    target_include_directories(voxmic PRIVATE "${VOXMIC_DPDFNET_INCLUDE_DIR}")
    target_compile_definitions(voxmic PRIVATE VOXMIC_ENABLE_DPDFNET=1)
else()
    target_compile_definitions(voxmic PRIVATE VOXMIC_ENABLE_DPDFNET=0)
endif()

# /utf-8 保证含中文注释的源文件被正确解析
target_compile_options(voxmic PRIVATE
    /O2 /EHsc /W4 /WX- /wd4305 /wd4244 /utf-8)

# /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup（无控制台窗口的 main 入口）
# /MANIFEST:NO 关掉链接器自动生成的默认 manifest，改由 src/voxmic.rc 把
#   src/app.manifest 以 RT_MANIFEST 资源嵌进镜像。默认 manifest 只带 UAC 段，
#   缺 Common-Controls v6 与 PerMonitorV2，会让控件退回 Win95 外观、界面在
#   非 100% 缩放下被系统位图拉伸。两者必须成对存在，删一个即失效。
set_target_properties(voxmic PROPERTIES
    LINK_FLAGS "/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /MANIFEST:NO")

target_link_libraries(voxmic PRIVATE
    ws2_32 ole32 mmdevapi shell32 advapi32 comctl32 gdi32)

include(cmake/VoxMicRuntime.cmake)
voxmic_install_runtime(voxmic)

enable_testing()
add_executable(mic_session_state_test tests/mic_session_state_test.cpp)
target_include_directories(mic_session_state_test PRIVATE src)
target_compile_options(mic_session_state_test PRIVATE
    /O2 /EHsc /W4 /WX- /utf-8)
add_test(NAME mic_session_state_test COMMAND mic_session_state_test)

add_executable(adb_control_helpers_test tests/adb_control_helpers_test.cpp)
target_include_directories(adb_control_helpers_test PRIVATE src)
target_compile_options(adb_control_helpers_test PRIVATE
    /O2 /EHsc /W4 /WX- /utf-8)
add_test(NAME adb_control_helpers_test COMMAND adb_control_helpers_test)

add_executable(mic_usage_toggle_probe tests/mic_usage_toggle_probe.cpp)
target_compile_options(mic_usage_toggle_probe PRIVATE
    /O2 /EHsc /W4 /WX- /utf-8)
target_link_libraries(mic_usage_toggle_probe PRIVATE ole32 mmdevapi)

add_executable(settings_tab_order_test
    tests/settings_tab_order_test.cpp
    src/settings_layout.cpp)
target_include_directories(settings_tab_order_test PRIVATE src)
target_compile_options(settings_tab_order_test PRIVATE
    /O2 /EHsc /W4 /WX- /utf-8)
target_link_libraries(settings_tab_order_test PRIVATE
    user32 comctl32 gdi32)
add_test(NAME settings_tab_order_test COMMAND settings_tab_order_test)

add_executable(toast_popup_test
    tests/toast_popup_test.cpp
    src/toast_popup.cpp)
target_include_directories(toast_popup_test PRIVATE src)
target_compile_options(toast_popup_test PRIVATE
    /O2 /EHsc /W4 /WX- /utf-8)
target_link_libraries(toast_popup_test PRIVATE
    user32 gdi32)
add_test(NAME toast_popup_test COMMAND toast_popup_test)

if(VOXMIC_ENABLE_DPDFNET)
    add_executable(dpdfnet_smoke
        tests/dpdfnet_smoke.cpp
        src/dsp/dpdfnet_processor.cpp)
    target_include_directories(dpdfnet_smoke PRIVATE
        src "${VOXMIC_DPDFNET_INCLUDE_DIR}")
    target_compile_definitions(dpdfnet_smoke PRIVATE VOXMIC_ENABLE_DPDFNET=1)
    target_compile_options(dpdfnet_smoke PRIVATE
        /O2 /EHsc /W4 /WX- /utf-8)

    add_executable(dpdfnet_fallback_smoke
        tests/dpdfnet_fallback_smoke.cpp
        src/dsp/dpdfnet_processor.cpp
        src/dsp/rnnoise/celt_lpc.c
        src/dsp/rnnoise/denoise.c
        src/dsp/rnnoise/kiss_fft.c
        src/dsp/rnnoise/nnet.c
        src/dsp/rnnoise/nnet_default.c
        src/dsp/rnnoise/parse_lpcnet_weights.c
        src/dsp/rnnoise/pitch.c
        src/dsp/rnnoise/rnn.c
        src/dsp/rnnoise/rnnoise_tables.c
        src/dsp/rnnoise/rnnoise_data.c)
    target_include_directories(dpdfnet_fallback_smoke PRIVATE
        src src/dsp/rnnoise "${VOXMIC_DPDFNET_INCLUDE_DIR}")
    target_compile_definitions(dpdfnet_fallback_smoke PRIVATE
        VOXMIC_ENABLE_DPDFNET=1)
    target_compile_options(dpdfnet_fallback_smoke PRIVATE
        /O2 /EHsc /W4 /WX- /wd4305 /wd4244 /utf-8)

    add_executable(dpdfnet_pipeline_switch_smoke
        tests/dpdfnet_pipeline_switch_smoke.cpp
        src/dsp/dpdfnet_processor.cpp
        src/dsp/rnnoise/celt_lpc.c
        src/dsp/rnnoise/denoise.c
        src/dsp/rnnoise/kiss_fft.c
        src/dsp/rnnoise/nnet.c
        src/dsp/rnnoise/nnet_default.c
        src/dsp/rnnoise/parse_lpcnet_weights.c
        src/dsp/rnnoise/pitch.c
        src/dsp/rnnoise/rnn.c
        src/dsp/rnnoise/rnnoise_tables.c
        src/dsp/rnnoise/rnnoise_data.c)
    target_include_directories(dpdfnet_pipeline_switch_smoke PRIVATE
        src src/dsp/rnnoise "${VOXMIC_DPDFNET_INCLUDE_DIR}")
    target_compile_definitions(dpdfnet_pipeline_switch_smoke PRIVATE
        VOXMIC_ENABLE_DPDFNET=1 VOXMIC_DPDFNET_TEST_HOOKS=1)
    target_compile_options(dpdfnet_pipeline_switch_smoke PRIVATE
        /O2 /EHsc /W4 /WX- /wd4305 /wd4244 /utf-8)

    add_executable(dpdfnet_failure_smoke
        tests/dpdfnet_failure_smoke.cpp
        src/dsp/dpdfnet_processor.cpp)
    target_include_directories(dpdfnet_failure_smoke PRIVATE
        src "${VOXMIC_DPDFNET_INCLUDE_DIR}")
    target_compile_definitions(dpdfnet_failure_smoke PRIVATE
        VOXMIC_ENABLE_DPDFNET=1 VOXMIC_DPDFNET_TEST_HOOKS=1)
    target_compile_options(dpdfnet_failure_smoke PRIVATE
        /O2 /EHsc /W4 /WX- /utf-8)
endif()
