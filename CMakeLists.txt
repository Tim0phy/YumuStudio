cmake_minimum_required(VERSION 3.20)
project(YumuStudio VERSION 2.0.0 LANGUAGES CXX)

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
add_executable(YumuStudio WIN32 ${SRC_FILES} src/resources.qrc)
if(WIN32)
    target_sources(YumuStudio PRIVATE src/app.rc)
endif()

target_link_libraries(YumuStudio PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Network Qt6::Sql
)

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

if(MSVC)
    # /Zc:__cplusplus reports the true C++ standard level (otherwise MSVC keeps
    # __cplusplus == 199711L), which Qt's qcompilerdetection.h requires for C++17.
    target_compile_options(YumuStudio PRIVATE /Zc:__cplusplus /utf-8 /W3 /wd4996)
    target_compile_definitions(YumuStudio PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(yumu-transcribe PRIVATE /Zc:__cplusplus /utf-8 /W3 /wd4996)
    target_compile_definitions(yumu-transcribe PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

target_compile_definitions(YumuStudio PRIVATE
    APP_VERSION="2.0.0"
    APP_NAME="Yumu Studio"
)

install(TARGETS YumuStudio yumu-transcribe RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
