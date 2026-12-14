cmake_minimum_required(VERSION 3.21)

set(APP_VERSION "0.1.0" CACHE STRING "Application version")
project(PhotoEditorPlus VERSION ${APP_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

set(SOURCES
    src/main.cpp
    src/Theme.cpp
    src/Document.cpp
    src/CanvasView.cpp
    src/ToolBox.cpp
    src/OptionsBar.cpp
    src/ColorSwatches.cpp
    src/NewDocumentDialog.cpp
    src/MainWindow.cpp
    src/panels/ColorPanel.cpp
    src/panels/NavigatorPanel.cpp
    src/panels/InfoPanel.cpp
    src/panels/LayersPanel.cpp
    src/panels/HistoryPanel.cpp
)

set(HEADERS
    src/Theme.h
    src/Tools.h
    src/Document.h
    src/CanvasView.h
    src/ToolBox.h
    src/OptionsBar.h
    src/ColorSwatches.h
    src/NewDocumentDialog.h
    src/MainWindow.h
    src/panels/ColorPanel.h
    src/panels/NavigatorPanel.h
    src/panels/InfoPanel.h
    src/panels/LayersPanel.h
    src/panels/HistoryPanel.h
)

if(WIN32)
    set(PLATFORM_RESOURCES resources/app.rc)
endif()

add_executable(PhotoEditorPlus WIN32 ${SOURCES} ${HEADERS} resources/resources.qrc ${PLATFORM_RESOURCES})
target_include_directories(PhotoEditorPlus PRIVATE src)
target_compile_definitions(PhotoEditorPlus PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(PhotoEditorPlus PRIVATE Qt6::Widgets Qt6::Svg)

if(MSVC)
    target_compile_options(PhotoEditorPlus PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(PhotoEditorPlus PRIVATE -Wall -Wextra)
endif()
