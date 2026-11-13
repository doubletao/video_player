cmake_minimum_required(VERSION 3.21)
project(video_player VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets OpenGL Multimedia)
find_package(FFMPEG REQUIRED)

if(MSVC)
    add_compile_options(/utf-8)
endif()

add_executable(video_player
    src/main.cpp
    src/ui/HistoryWindow.h
    src/ui/HistoryWindow.cpp
    src/ui/PlayerWindow.h
    src/ui/PlayerWindow.cpp
    src/ui/ProgressSlider.h
    src/ui/ProgressSlider.cpp
    src/config/AppConfig.h
    src/config/AppConfig.cpp
    src/core/FFmpegUtils.h
    src/core/PacketQueue.h
    src/core/AudioOutput.h
    src/core/AudioOutput.cpp
    src/core/VideoRenderer.h
    src/core/VideoRenderer.cpp
    src/core/PlayerCore.h
    src/core/PlayerCore.cpp
    src/core/SubtitleProcessor.h
    src/core/SubtitleProcessor.cpp
    src/core/SystemVolume.h
    src/core/SystemVolume.cpp
    src/core/AudioTempo.h
)

target_include_directories(video_player PRIVATE src ${FFMPEG_INCLUDE_DIRS})
target_link_directories(video_player PRIVATE ${FFMPEG_LIBRARY_DIRS})

target_link_libraries(video_player PRIVATE
    Qt5::Core
    Qt5::Gui
    Qt5::Widgets
    Qt5::OpenGL
    Qt5::Multimedia
    ${FFMPEG_LIBRARIES}
)

if(WIN32)
    target_link_libraries(video_player PRIVATE ole32 mmdevapi uuid)
    set_target_properties(video_player PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

# 部署 Qt DLL 到输出目录
if(WIN32)
    find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "${Qt5_DIR}/../../../bin")
    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET video_player POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}" --no-translations --no-system-d3d-compiler
                    "$<TARGET_FILE:video_player>"
            COMMENT "Deploying Qt runtime"
        )
    endif()
endif()
