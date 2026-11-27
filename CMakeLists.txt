cmake_minimum_required(VERSION 3.20)

# VERSION is the single source of truth. scripts/bump_version.ps1 increments it
# before every official build/package and keeps the other user-facing files in
# sync.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" YUMU_VERSION LIMIT_COUNT 1)
string(STRIP "${YUMU_VERSION}" YUMU_VERSION)
if(NOT YUMU_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "VERSION must contain MAJOR.MINOR.PATCH, got: '${YUMU_VERSION}'")
endif()

project(YumuStudio VERSION ${YUMU_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# No ASR engine is linked at build time. The app installs one hash-pinned
# transcribe.cpp runtime (CPU + Vulkan) from the in-app Engine Center, then
# downloads individual GGUF models on demand.
set(YUMU_HAS_VULKAN 0)
set(YUMU_HAS_CUDA 0)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Multimedia MultimediaWidgets Network)

file(GLOB SRC_FILES "src/*.cpp" "src/*.h")
add_executable(YumuStudio WIN32 ${SRC_FILES} src/resources.qrc)
if(WIN32)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/generated/yumu_version.rc"
        @ONLY
    )
    target_sources(YumuStudio PRIVATE src/app.rc "${CMAKE_CURRENT_BINARY_DIR}/generated/yumu_version.rc")
endif()

target_link_libraries(YumuStudio PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Network
)

if(MSVC)
    # /Zc:__cplusplus reports the true C++ standard level (otherwise MSVC keeps
    # __cplusplus == 199711L), which Qt's qcompilerdetection.h requires for C++17.
    target_compile_options(YumuStudio PRIVATE /Zc:__cplusplus /utf-8 /W3 /wd4996)
    target_compile_definitions(YumuStudio PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

target_compile_definitions(YumuStudio PRIVATE
    APP_VERSION="${YUMU_VERSION}"
    APP_NAME="Yumu Studio"
)
install(TARGETS YumuStudio RUNTIME DESTINATION bin)
install(FILES "${CMAKE_SOURCE_DIR}/scripts/local_asr_runner.py" DESTINATION bin/scripts)
