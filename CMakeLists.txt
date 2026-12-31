cmake_minimum_required(VERSION 3.21)

set(APP_VERSION "0.1.0" CACHE STRING "Application version")
project(PhotoEditorPlus VERSION ${APP_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Xml Concurrent PrintSupport Qml OpenGL OpenGLWidgets Network)

# Little CMS 2 (MIT): colour profiles (ICC) and conversions.
# LibRaw (LGPL 2.1 / CDDL), vendored in third_party/libraw: decodes camera RAW files.
file(GLOB_RECURSE LIBRAW_SOURCES third_party/libraw/src/*.cpp)
add_library(libraw STATIC ${LIBRAW_SOURCES})
target_include_directories(libraw PUBLIC third_party/libraw)
target_compile_definitions(libraw PUBLIC LIBRAW_NODLL PRIVATE USE_X3FTOOLS _CRT_SECURE_NO_WARNINGS)
set_target_properties(libraw PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(libraw PRIVATE /W0 /EHsc)
    target_link_libraries(libraw PUBLIC ws2_32)
else()
    target_compile_options(libraw PRIVATE -w)
endif()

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

# OpenJPEG (BSD), vendored in third_party/openjpeg: JPEG 2000 pictures.
file(GLOB OPENJPEG_SOURCES third_party/openjpeg/*.c)
add_library(openjpeg STATIC ${OPENJPEG_SOURCES})
target_include_directories(openjpeg PUBLIC third_party/openjpeg)
target_compile_definitions(openjpeg PUBLIC OPJ_STATIC PRIVATE $<$<BOOL:${WIN32}>:MUTEX_win32> $<$<NOT:$<BOOL:${WIN32}>>:MUTEX_pthread>)
set_target_properties(openjpeg PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTORCC OFF)
if(MSVC)
    target_compile_options(openjpeg PRIVATE /W0)
else()
    target_compile_options(openjpeg PRIVATE -w)
endif()

# libmypaint (ISC), its brush engine only, vendored in third_party/libmypaint: the MyPaint Brush tool.
file(GLOB MYPAINT_SOURCES third_party/libmypaint/*.c)
add_library(mypaint STATIC ${MYPAINT_SOURCES})
target_include_directories(mypaint PUBLIC third_party/libmypaint)
set_target_properties(mypaint PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF)
if(MSVC)
    target_compile_options(mypaint PRIVATE /W0)
else()
    target_compile_options(mypaint PRIVATE -w)
endif()

# Hunspell (MPL 1.1 / GPL 2 / LGPL 2.1), vendored in third_party/hunspell: Check Spelling.
file(GLOB HUNSPELL_SOURCES third_party/hunspell/src/*.cxx)
add_library(hunspell STATIC ${HUNSPELL_SOURCES})
target_include_directories(hunspell PUBLIC third_party/hunspell/src)
target_compile_definitions(hunspell PUBLIC HUNSPELL_STATIC PRIVATE _CRT_SECURE_NO_WARNINGS)
set_target_properties(hunspell PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF)
if(MSVC)
    target_compile_options(hunspell PRIVATE /W0)
else()
    target_compile_options(hunspell PRIVATE -w)
endif()

# Reading 3D models (Painting on 3D models, src/model): ufbx (MIT) for FBX and OBJ, xatlas (MIT) to unwrap models without
# texture coordinates, zstd's decoder (BSD) for compressed Blender files, assimp (BSD) for the other formats.
add_library(modelread STATIC third_party/ufbx/ufbx.c third_party/xatlas/xatlas.cpp third_party/zstd/zstddeclib.c)
target_include_directories(modelread PUBLIC third_party/ufbx third_party/xatlas third_party/zstd)
file(GLOB_RECURSE ASSIMP_SOURCES third_party/assimp/code/*.cpp third_party/assimp/contrib/*.c third_party/assimp/contrib/*.cc third_party/assimp/contrib/*.cpp)
add_library(assimp STATIC ${ASSIMP_SOURCES})
target_include_directories(assimp SYSTEM PUBLIC third_party/assimp/include)
target_include_directories(assimp PRIVATE third_party/assimp third_party/assimp/code third_party/assimp/contrib third_party/assimp/contrib/pugixml/src
                           third_party/assimp/contrib/rapidjson/include third_party/assimp/contrib/utf8cpp/source third_party/assimp/contrib/unzip
                           third_party/assimp/contrib/zlib third_party/assimp/contrib/openddlparser/include third_party/assimp/contrib/stb)
target_compile_definitions(assimp PRIVATE ASSIMP_BUILD_NO_EXPORT RAPIDJSON_HAS_STDSTRING=1 RAPIDJSON_NOMEMBERITERATORCLASS
                           OPENDDLPARSER_BUILD OPENDDL_STATIC_LIBARY _CRT_SECURE_NO_WARNINGS _SCL_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
foreach(format FBX OBJ BLEND IFC STEP C4D OGRE Q3BSP Q3D NDO MDC M3D USD ASSBIN IRR IRRMESH RAW SIB BVH TERRAGEN CSM 3D PBRT MMD IQM VRML)
    target_compile_definitions(assimp PRIVATE ASSIMP_BUILD_NO_${format}_IMPORTER)
endforeach()
foreach(lib modelread assimp)
    set_target_properties(${lib} PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTORCC OFF)
    if(MSVC)
        target_compile_options(${lib} PRIVATE /W0 /EHsc /bigobj /utf-8)
    else()
        target_compile_options(${lib} PRIVATE -w -fno-strict-aliasing) # (the LWO reader breaks without it)
    endif()
endforeach()

# Everything except main.cpp goes into one object library shared by the app and the dev tools.
file(GLOB_RECURSE PEP_ALL_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM PEP_ALL_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
add_library(pepcore OBJECT ${PEP_ALL_SOURCES} setup/SystemCheck.cpp resources/shaders.qrc resources/lensfun.qrc resources/profiles.qrc resources/ai.qrc resources/aistyles.qrc resources/spell.qrc resources/script.qrc resources/templates.qrc resources/mypaint.qrc resources/lessons.qrc resources/help.qrc resources/licenses.qrc resources/looks.qrc resources/materials3d.qrc resources/craft.qrc)
target_include_directories(pepcore PUBLIC src setup)
target_compile_definitions(pepcore PUBLIC APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(pepcore PUBLIC lcms2 libraw hunspell mypaint modelread assimp openjpeg Qt6::Widgets Qt6::Svg Qt6::Xml Qt6::Concurrent Qt6::PrintSupport Qt6::Qml Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Network)

# GPU drawing (Direct3D 11/12, Vulkan, OpenGL) goes through Qt's RHI, public from Qt 6.6 on.
# Older Qt (local Linux checks use 6.4) builds without it: the canvas then always draws with the processor.
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.6)
    find_package(Qt6 QUIET COMPONENTS GuiPrivate)
    if(TARGET Qt6::GuiPrivate)
        target_link_libraries(pepcore PUBLIC Qt6::GuiPrivate)
        target_compile_definitions(pepcore PUBLIC PEP_HAVE_RHI=1)
        message(STATUS "GPU drawing (QRhi): on")
    endif()
endif()

if(WIN32)
    set(PLATFORM_RESOURCES resources/app.rc)
    # Media Foundation: video import and MP4 export (Video timeline).
    target_link_libraries(pepcore PUBLIC mfplat mfreadwrite mfuuid ole32 oleaut32 dwmapi windowscodecs gdi32 psapi winmm dxgi crypt32)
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

# G'MIC helper (CeCILL): runs G'MIC's filters in their own process. It needs GCC, so on Windows the build machine makes it
# with MinGW (gmichost/build-windows.sh); elsewhere it is built here when its libraries are there.
if(NOT WIN32)
    find_package(ZLIB QUIET)
    find_package(PNG QUIET)
    find_package(JPEG QUIET)
    find_package(OpenMP QUIET)
    find_library(FFTW3_LIBRARY fftw3)
    find_library(FFTW3_THREADS_LIBRARY fftw3_threads)
    if(ZLIB_FOUND AND PNG_FOUND AND JPEG_FOUND AND OpenMP_CXX_FOUND AND FFTW3_LIBRARY AND FFTW3_THREADS_LIBRARY)
        add_executable(pepgmic gmichost/main.cpp third_party/gmic/gmic.cpp)
        set_target_properties(pepgmic PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/gmic AUTOMOC OFF AUTORCC OFF)
        target_include_directories(pepgmic PRIVATE gmichost third_party/gmic)
        target_compile_definitions(pepgmic PRIVATE gmic_core gmic_is_parallel cimg_use_openmp cimg_use_zlib cimg_use_png cimg_use_jpeg
                                   cimg_use_fftw3 cimg_use_abort cimg_no_system_calls
                                   cimg_write_guard=pep_may_write cimg_display=0 cimg_date="" cimg_time="")
        target_compile_options(pepgmic PRIVATE -w -O3)
        target_link_libraries(pepgmic PRIVATE ZLIB::ZLIB PNG::PNG JPEG::JPEG OpenMP::OpenMP_CXX ${FFTW3_LIBRARY} ${FFTW3_THREADS_LIBRARY})
        file(GLOB GMIC_DATA third_party/gmic/data/*.gmz)
        file(COPY third_party/gmic/gmic_stdlib.gmic ${GMIC_DATA} DESTINATION ${CMAKE_BINARY_DIR}/gmic)
    else()
        message(STATUS "G'MIC helper: not built (needs OpenMP, zlib, png, jpeg and fftw3)")
    endif()
endif()

# Python plug-ins: what runs them, the ready-made ones and the description for whoever writes one. Python itself is put
# beside it by the build machine (python/runtime); on Linux the installed one with numpy, scipy and Pillow is used.
file(GLOB_RECURSE PYHOST_FILES CONFIGURE_DEPENDS pyhost/*.py pyhost/*.md)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/python/copied.txt
                   COMMAND ${CMAKE_COMMAND} -E rm -rf ${CMAKE_BINARY_DIR}/python/pep ${CMAKE_BINARY_DIR}/python/plugins
                   COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/pyhost ${CMAKE_BINARY_DIR}/python
                   COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/python/copied.txt
                   DEPENDS ${PYHOST_FILES})
add_custom_target(pyhost ALL DEPENDS ${CMAKE_BINARY_DIR}/python/copied.txt)

# Offline AI worker: runs ONNX Runtime models in their own process. ONNX Runtime itself is loaded at run
# time from the engine folders (ai/dml, ai/cuda, ai/cpu), so nothing here links against it. The same goes for
# stable-diffusion.cpp (ai/sdcpp).
add_executable(PEPAIWorker aiworker/main.cpp aiworker/OrtRuntime.cpp aiworker/Tasks.cpp aiworker/Diffusion.cpp
               aiworker/Tokenizer.cpp aiworker/Flux.cpp aiworker/Neural.cpp aiworker/Reading.cpp aiworker/Object3d.cpp aiworker/ImageEngine.cpp aiworker/Find.cpp
               src/ai/AiCatalog.cpp src/CrashHandler.cpp resources/ai.qrc aiworker/graphs.qrc)
set_target_properties(PEPAIWorker PROPERTIES OUTPUT_NAME "PhotoEditorPlus.AIWorker")
target_include_directories(PEPAIWorker PRIVATE third_party/onnxruntime/include third_party/stable-diffusion src)
target_compile_definitions(PEPAIWorker PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(PEPAIWorker PRIVATE Qt6::Gui Qt6::Network)
if(NOT WIN32)
    target_link_libraries(PEPAIWorker PRIVATE ${CMAKE_DL_LIBS})
endif()
if(MSVC)
    target_compile_options(PEPAIWorker PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(PEPAIWorker PRIVATE -Wall -Wextra)
endif()

# Crash reports hold addresses; the .pdb files made here turn them into names of functions. They aren't shipped: the build
# machine hands them to Sentry (step "Names for crash reports").
if(MSVC)
    foreach(target pepcore PhotoEditorPlus PEPAIWorker)
        target_compile_options(${target} PRIVATE /Z7)
    endforeach()
    foreach(target PhotoEditorPlus PEPAIWorker)
        target_link_options(${target} PRIVATE /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO /PDBALTPATH:%_PDB%)
    endforeach()
endif()

# The small models that come with the program sit beside it (the build machine copies the same folder).
file(COPY aimodels/builtin DESTINATION ${CMAKE_BINARY_DIR}/Models/packs)

# The installer (setup, update, uninstall): its own small program using only Qt Widgets.
add_executable(PEPSetup WIN32 setup/SetupMain.cpp setup/SetupWindow.cpp setup/Installer.cpp setup/SystemCheck.cpp
               src/ai/AiCatalog.cpp src/ai/AiPacks.cpp resources/ai.qrc setup/setup.qrc ${PLATFORM_RESOURCES})
target_include_directories(PEPSetup PRIVATE src)
target_link_libraries(PEPSetup PRIVATE Qt6::Widgets Qt6::Network)
target_compile_definitions(PEPSetup PRIVATE APP_VERSION="${PROJECT_VERSION}")
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.6 AND TARGET Qt6::GuiPrivate)
    target_link_libraries(PEPSetup PRIVATE Qt6::GuiPrivate)
    target_compile_definitions(PEPSetup PRIVATE PEP_HAVE_RHI=1)
endif()
if(WIN32)
    target_link_libraries(PEPSetup PRIVATE dxgi ole32 psapi shell32 uuid)
endif()
if(MSVC)
    target_compile_options(PEPSetup PRIVATE /W4 /permissive- /utf-8)
endif()

# Graphics-card checks (GPU results against the processor), also run by CI with software rendering.
option(PEP_BUILD_GPUCHECK "Build the gpucheck tool" OFF)
if(PEP_BUILD_TOOLS OR PEP_BUILD_GPUCHECK)
    add_executable(gpucheck tests/gpucheck.cpp)
    target_link_libraries(gpucheck PRIVATE pepcore)
endif()

# The workspace styles on a real screen, also run by CI on Windows.
option(PEP_BUILD_LOOKSCHECK "Build the lookscheck tool" OFF)
if(PEP_BUILD_TOOLS OR PEP_BUILD_LOOKSCHECK)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(lookscheck resources/resources.qrc tests/lookscheck.cpp tests/LooksChecks.cpp tests/PagesChecks.cpp tests/ModelChecks.cpp tests/ModelMaterialChecks.cpp tests/AddonChecks.cpp tests/SaveChecks.cpp tests/FormatChecks.cpp tests/PluginChecks.cpp tests/CrashChecks.cpp)
    target_link_libraries(lookscheck PRIVATE pepcore Qt6::Test)
    target_compile_definitions(lookscheck PRIVATE PEP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
endif()

# Developer tool for checking .psd reading/writing (not shipped).
option(PEP_BUILD_TOOLS "Build developer tools" OFF)
if(PEP_BUILD_TOOLS)
    add_executable(psdtool tests/psdtool.cpp)
    target_link_libraries(psdtool PRIVATE pepcore)
    add_executable(layerops resources/resources.qrc tests/layerops.cpp tests/PsdChecks.cpp tests/BasicsChecks.cpp tests/PropertiesChecks.cpp tests/PickerChecks.cpp tests/ColorChecks.cpp tests/PhotoChecks.cpp tests/RawChecks.cpp tests/FileChecks.cpp tests/TypeChecks.cpp tests/WebChecks.cpp tests/AutomationChecks.cpp tests/AiChecks.cpp tests/CloudChecks.cpp tests/PolishChecks.cpp tests/StudioChecks.cpp tests/LooksChecks.cpp tests/PagesChecks.cpp tests/GmicChecks.cpp tests/MakerChecks.cpp tests/MotionChecks.cpp tests/PaperChecks.cpp tests/ModelChecks.cpp tests/ModelMaterialChecks.cpp tests/AddonChecks.cpp tests/SaveChecks.cpp tests/FormatChecks.cpp tests/PluginChecks.cpp tests/CrashChecks.cpp tests/PhotoTextChecks.cpp)
    find_package(Qt6 REQUIRED COMPONENTS Test) # simulated fingers
    target_link_libraries(layerops PRIVATE pepcore Qt6::Test)
    target_compile_definitions(layerops PRIVATE PEP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
endif()
# The AI check tool (aitool --selftest), also built by CI.
option(PEP_BUILD_AITOOL "Build the aitool check" OFF)
if(PEP_BUILD_TOOLS OR PEP_BUILD_AITOOL)
    add_executable(aitool tests/aitool.cpp)
    target_link_libraries(aitool PRIVATE pepcore)
    # A stand-in for stable-diffusion.cpp (PEP_AI_SDCPP = its folder), so the checks need none of the big models.
    add_library(fakesd SHARED tests/ai/fake_sd.cpp)
    target_include_directories(fakesd PRIVATE third_party/stable-diffusion)
    set_target_properties(fakesd PROPERTIES OUTPUT_NAME "stable-diffusion" AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
                          RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/fakesd LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/fakesd)
    add_dependencies(aitool fakesd)
endif()
