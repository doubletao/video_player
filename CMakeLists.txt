cmake_minimum_required(VERSION 3.21)
project(video_player VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets Network)

if(MSVC)
    add_compile_options(/utf-8)
endif()

add_executable(video_player
    src/main.cpp
    src/config/AppConfig.h
    src/config/AppConfig.cpp
    src/playlist/PlayHistory.h
    src/playlist/PlayHistory.cpp
    src/playlist/DirectoryScanner.h
    src/playlist/DirectoryScanner.cpp
    src/vlc/VlcProcess.h
    src/vlc/VlcProcess.cpp
    src/ui/HistoryWindow.h
    src/ui/HistoryWindow.cpp
    src/ui/PlayerWindow.h
    src/ui/PlayerWindow.cpp
)

target_include_directories(video_player PRIVATE src)

target_link_libraries(video_player PRIVATE
    Qt5::Core
    Qt5::Gui
    Qt5::Widgets
    Qt5::Network
)

if(WIN32)
    set_target_properties(video_player PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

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
