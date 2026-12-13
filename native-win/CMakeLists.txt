cmake_minimum_required(VERSION 3.20)
project(guibao LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED OPENVINO_GENAI_INCLUDE_DIR)
    message(FATAL_ERROR "Please pass -DOPENVINO_GENAI_INCLUDE_DIR=<path/to/openvino_genai/runtime/include>")
endif()

add_library(sqlite3 STATIC third_party/sqlite/sqlite3.c)
target_include_directories(sqlite3 PUBLIC third_party/sqlite)
target_compile_definitions(sqlite3 PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION=1)
set_target_properties(sqlite3 PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded")

add_executable(guibao WIN32
    src/pet_state.cpp
    src/storage.cpp
    src/updater.cpp
    src/model_downloader.cpp
    src/window_watcher.cpp
    src/clipboard_watcher.cpp
    src/npu_brain.cpp
    src/d2d_utils.cpp
    src/slime_window.cpp
    src/speech_bubble.cpp
    src/chat_panel.cpp
    src/dashboard_panel.cpp
    src/tray_icon.cpp
    src/main.cpp
    app.rc
)

set_target_properties(guibao PROPERTIES
    OUTPUT_NAME "硅宝"
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

target_include_directories(guibao PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${OPENVINO_GENAI_INCLUDE_DIR}"
)

target_compile_definitions(guibao PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(guibao PRIVATE /utf-8 /W3 /O2 /EHsc)
endif()

target_link_libraries(guibao PRIVATE
    sqlite3
    user32 gdi32 d2d1 dwrite dwmapi shell32 ole32 advapi32 winhttp
)
