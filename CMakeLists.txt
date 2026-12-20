cmake_minimum_required(VERSION 3.21)

set(APP_VERSION "0.1.0" CACHE STRING "Application version")
project(PhotoEditorPlus VERSION ${APP_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Concurrent PrintSupport OpenGL OpenGLWidgets)

# Little CMS 2 (MIT): colour profiles (ICC) and conversions.
file(GLOB LCMS2_SOURCES third_party/lcms2/src/*.c)
add_library(lcms2 STATIC ${LCMS2_SOURCES})
target_include_directories(lcms2 PUBLIC third_party/lcms2/include)
target_compile_definitions(lcms2 PUBLIC CMS_NO_REGISTER_KEYWORD=1)
set_target_properties(lcms2 PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(lcms2 PRIVATE /W0)
else()
    target_compile_options(lcms2 PRIVATE -w)
endif()

# Everything except main.cpp goes into one object library shared by the app and the dev tools.
file(GLOB_RECURSE PEP_ALL_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM PEP_ALL_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
add_library(pepcore OBJECT ${PEP_ALL_SOURCES})
target_include_directories(pepcore PUBLIC src)
target_compile_definitions(pepcore PUBLIC APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(pepcore PUBLIC lcms2 Qt6::Widgets Qt6::Svg Qt6::Concurrent Qt6::PrintSupport Qt6::OpenGL Qt6::OpenGLWidgets)

if(WIN32)
    set(PLATFORM_RESOURCES resources/app.rc)
    # Media Foundation: video import and MP4 export (Video timeline).
    target_link_libraries(pepcore PUBLIC mfplat mfreadwrite mfuuid ole32 dwmapi windowscodecs gdi32 psapi)
endif()

add_executable(PhotoEditorPlus WIN32 src/main.cpp resources/resources.qrc ${PLATFORM_RESOURCES})
target_link_libraries(PhotoEditorPlus PRIVATE pepcore)

if(MSVC)
    target_compile_options(pepcore PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(PhotoEditorPlus PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(pepcore PRIVATE -Wall -Wextra)
    target_compile_options(PhotoEditorPlus PRIVATE -Wall -Wextra)
endif()

# Helper that runs .8bf filter plug-ins in their own process (Windows only, no Qt).
if(WIN32)
    add_executable(pep8bf WIN32 plughost/pep8bf.cpp)
    target_link_libraries(pep8bf PRIVATE shell32 user32 gdi32)
    if(MSVC)
        target_compile_options(pep8bf PRIVATE /W3 /utf-8 /EHa)
    endif()
endif()

# Developer tool for checking .psd reading/writing (not shipped).
option(PEP_BUILD_TOOLS "Build developer tools" OFF)
if(PEP_BUILD_TOOLS)
    add_executable(psdtool tests/psdtool.cpp)
    target_link_libraries(psdtool PRIVATE pepcore)
    add_executable(layerops tests/layerops.cpp)
    target_link_libraries(layerops PRIVATE pepcore)
    target_compile_definitions(layerops PRIVATE PEP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
endif()
