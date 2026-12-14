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

# The native transcribe.cpp runtime and GGUF models are provisioned at runtime
# from the in-app Models page. No ASR engine or Python runtime is required to
# build this application.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Multimedia MultimediaWidgets Network Sql LinguistTools)

file(GLOB SRC_FILES "src/*.cpp" "src/*.h")
if(WIN32)
    add_executable(YumuStudio WIN32 ${SRC_FILES} src/resources.qrc)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/generated/yumu_version.rc"
        @ONLY
    )
    target_sources(YumuStudio PRIVATE src/app.rc "${CMAKE_CURRENT_BINARY_DIR}/generated/yumu_version.rc")
elseif(APPLE)
    add_executable(YumuStudio MACOSX_BUNDLE ${SRC_FILES} src/resources.qrc)
    set_target_properties(YumuStudio PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "Yumu Studio"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.yumustudio.YumuStudio"
        MACOSX_BUNDLE_BUNDLE_VERSION "${YUMU_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${YUMU_VERSION}"
    )
else()
    add_executable(YumuStudio ${SRC_FILES} src/resources.qrc)
endif()

target_link_libraries(YumuStudio PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Network Qt6::Sql
)
if(APPLE)
    target_link_libraries(YumuStudio PRIVATE
        "-framework CoreFoundation"
        "-framework IOKit"
        "-framework Security"
    )
endif()

qt_add_lrelease(YumuStudio
    TS_FILES
        "${CMAKE_SOURCE_DIR}/i18n/yumu_en.ts"
        "${CMAKE_SOURCE_DIR}/i18n/yumu_zh_TW.ts"
    QM_FILES_OUTPUT_VARIABLE YUMU_QM_FILES
)
foreach(qm_file IN LISTS YUMU_QM_FILES)
    get_filename_component(qm_name "${qm_file}" NAME)
    set_source_files_properties("${qm_file}" PROPERTIES QT_RESOURCE_ALIAS "${qm_name}")
endforeach()
qt_add_resources(YumuStudio "yumu_translations"
    PREFIX "/i18n"
    FILES ${YUMU_QM_FILES}
)

# Small out-of-process bridge for the official transcribe.cpp C API. The app
# never links the pre-1.0 native ABI, and a GPU/model crash stays isolated.
add_executable(yumu-transcribe
    "${CMAKE_SOURCE_DIR}/tools/transcribe_runner.cpp"
    "${CMAKE_SOURCE_DIR}/src/audiosegmenter.cpp"
)
target_include_directories(yumu-transcribe PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/third_party/transcribe/include"
)
target_link_libraries(yumu-transcribe PRIVATE Qt6::Core)
add_dependencies(YumuStudio yumu-transcribe)
if(APPLE)
    add_custom_command(TARGET YumuStudio POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:YumuStudio>/MacOS"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:yumu-transcribe>"
            "$<TARGET_BUNDLE_CONTENT_DIR:YumuStudio>/MacOS/yumu-transcribe"
    )
endif()

if(WIN32)
    add_executable(yumu-updater WIN32
        "${CMAKE_SOURCE_DIR}/tools/yumu_updater.cpp"
    )
    target_link_libraries(yumu-updater PRIVATE shell32 user32)
    add_dependencies(YumuStudio yumu-updater)
endif()

if(MSVC)
    # /Zc:__cplusplus reports the true C++ standard level (otherwise MSVC keeps
    # __cplusplus == 199711L), which Qt's qcompilerdetection.h requires for C++17.
    target_compile_options(YumuStudio PRIVATE /Zc:__cplusplus /utf-8 /W3 /wd4996)
    target_compile_definitions(YumuStudio PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(yumu-transcribe PRIVATE /Zc:__cplusplus /utf-8 /W3 /wd4996)
    target_compile_definitions(yumu-transcribe PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(TARGET yumu-updater)
        target_compile_options(yumu-updater PRIVATE /Zc:__cplusplus /utf-8 /W3 /wd4996)
        target_compile_definitions(yumu-updater PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
        set_property(TARGET yumu-updater PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()

target_compile_definitions(YumuStudio PRIVATE
    APP_VERSION="${YUMU_VERSION}"
    APP_NAME="Yumu Studio"
)

if(WIN32)
    install(TARGETS YumuStudio yumu-transcribe yumu-updater RUNTIME DESTINATION bin)
elseif(APPLE)
    install(TARGETS YumuStudio BUNDLE DESTINATION .)
else()
    install(TARGETS YumuStudio yumu-transcribe RUNTIME DESTINATION bin)
endif()

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
