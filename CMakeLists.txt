cmake_minimum_required(VERSION 3.21)

set(APP_VERSION "0.1.0" CACHE STRING "Application version")
project(PhotoEditorPlus VERSION ${APP_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Concurrent)

set(SOURCES
    src/main.cpp
    src/Theme.cpp
    src/Layer.cpp
    src/Compositor.cpp
    src/PsdFormat.cpp
    src/Document.cpp
    src/ImageOps.cpp
    src/tools/Tool.cpp
    src/tools/SelectionTools.cpp
    src/tools/MoveTool.cpp
    src/tools/CropTool.cpp
    src/tools/BrushTool.cpp
    src/tools/FillTools.cpp
    src/dialogs/AdjustmentDialogs.cpp
    src/dialogs/SizeDialogs.cpp
    src/CanvasView.cpp
    src/ToolBox.cpp
    src/OptionsBar.cpp
    src/ScrubField.cpp
    src/BrushPicker.cpp
    src/HomePage.cpp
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
    src/Layer.h
    src/Compositor.h
    src/PsdFormat.h
    src/Document.h
    src/ToolSettings.h
    src/ImageOps.h
    src/tools/Tool.h
    src/tools/SelectionTools.h
    src/tools/MoveTool.h
    src/tools/CropTool.h
    src/tools/BrushTool.h
    src/tools/FillTools.h
    src/dialogs/AdjustmentDialogs.h
    src/dialogs/SizeDialogs.h
    src/CanvasView.h
    src/ToolBox.h
    src/OptionsBar.h
    src/ScrubField.h
    src/BrushPicker.h
    src/HomePage.h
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
target_link_libraries(PhotoEditorPlus PRIVATE Qt6::Widgets Qt6::Svg Qt6::Concurrent)

if(MSVC)
    target_compile_options(PhotoEditorPlus PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(PhotoEditorPlus PRIVATE -Wall -Wextra)
endif()

# Developer tool for checking .psd reading/writing (not shipped).
option(PEP_BUILD_TOOLS "Build developer tools" OFF)
if(PEP_BUILD_TOOLS)
    add_executable(psdtool tests/psdtool.cpp src/Layer.cpp src/Compositor.cpp src/PsdFormat.cpp src/Document.cpp src/Document.h src/ImageOps.cpp src/tools/Tool.cpp src/CanvasView.cpp src/CanvasView.h src/tools/SelectionTools.cpp src/tools/MoveTool.cpp src/tools/CropTool.cpp src/tools/BrushTool.cpp src/tools/FillTools.cpp)
    target_include_directories(psdtool PRIVATE src)
    target_link_libraries(psdtool PRIVATE Qt6::Widgets Qt6::Concurrent)
    add_executable(layerops tests/layerops.cpp src/Layer.cpp src/Compositor.cpp src/PsdFormat.cpp src/Document.cpp src/Document.h src/ImageOps.cpp src/tools/Tool.cpp src/CanvasView.cpp src/CanvasView.h src/tools/SelectionTools.cpp src/tools/MoveTool.cpp src/tools/CropTool.cpp src/tools/BrushTool.cpp src/tools/FillTools.cpp)
    target_include_directories(layerops PRIVATE src)
    target_link_libraries(layerops PRIVATE Qt6::Widgets Qt6::Concurrent)
endif()
