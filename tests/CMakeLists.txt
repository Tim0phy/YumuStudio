find_package(Qt6 QUIET COMPONENTS Test)
if(NOT TARGET Qt6::Test)
    message(STATUS "Qt6::Test not available; Yumu tests are disabled.")
    return()
endif()
get_target_property(YUMU_QMAKE Qt6::qmake IMPORTED_LOCATION)
get_filename_component(YUMU_QT_BIN_DIR "${YUMU_QMAKE}" DIRECTORY)

set(YUMU_TEST_INCLUDES "${CMAKE_SOURCE_DIR}/src")

function(yumu_add_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE ${YUMU_TEST_INCLUDES})
    target_link_libraries(${name} PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Sql Qt6::Test)
    if(MSVC)
        target_compile_options(${name} PRIVATE /utf-8 /Zc:__cplusplus)
    endif()
    target_compile_definitions(${name} PRIVATE
        APP_VERSION="${CMAKE_PROJECT_VERSION}"
        APP_NAME="Yumu Studio"
    )
    if(WIN32)
        target_compile_definitions(${name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(APPLE)
        target_link_libraries(${name} PRIVATE
            "-framework CoreFoundation"
            "-framework IOKit"
            "-framework Security"
        )
    endif()
    add_test(NAME ${name} COMMAND ${name})
    if(WIN32)
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${YUMU_QT_BIN_DIR}"
        )
    elseif(APPLE)
        get_filename_component(YUMU_QT_LIB_DIR "${YUMU_QT_BIN_DIR}/../lib" ABSOLUTE)
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            ENVIRONMENT_MODIFICATION
                "DYLD_LIBRARY_PATH=path_list_prepend:${YUMU_QT_LIB_DIR};DYLD_FRAMEWORK_PATH=path_list_prepend:${YUMU_QT_LIB_DIR}"
        )
    else()
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
    endif()
endfunction()

yumu_add_test(tst_transcribeprotocol
    tst_transcribeprotocol.cpp
    "${CMAKE_SOURCE_DIR}/src/transcribeprotocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/subtitlemodel.cpp"
)

yumu_add_test(tst_audiosegmenter
    tst_audiosegmenter.cpp
    "${CMAKE_SOURCE_DIR}/src/audiosegmenter.cpp"
)

yumu_add_test(tst_modelcatalog
    tst_modelcatalog.cpp
    "${CMAKE_SOURCE_DIR}/src/modelcatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/appconfig.cpp"
    "${CMAKE_SOURCE_DIR}/src/hardwareprobe.cpp"
    "${CMAKE_SOURCE_DIR}/src/resources.qrc"
)

yumu_add_test(tst_engine_integration
    tst_engine_integration.cpp
    "${CMAKE_SOURCE_DIR}/src/transcriptionengine.cpp"
    "${CMAKE_SOURCE_DIR}/src/transcribeprotocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/audiosegmenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/backendcatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/appconfig.cpp"
    "${CMAKE_SOURCE_DIR}/src/hardwareprobe.cpp"
    "${CMAKE_SOURCE_DIR}/src/glossary.cpp"
    "${CMAKE_SOURCE_DIR}/src/subtitlemodel.cpp"
    "${CMAKE_SOURCE_DIR}/src/subtitlerefiner.cpp"
)

yumu_add_test(tst_configmigration
    tst_configmigration.cpp
    "${CMAKE_SOURCE_DIR}/src/appconfig.cpp"
    "${CMAKE_SOURCE_DIR}/src/hardwareprobe.cpp"
)

yumu_add_test(tst_subtitlecore
    tst_subtitlecore.cpp
    "${CMAKE_SOURCE_DIR}/src/subtitlemodel.cpp"
    "${CMAKE_SOURCE_DIR}/src/subtitleeditor.cpp"
    "${CMAKE_SOURCE_DIR}/src/glossary.cpp"
    "${CMAKE_SOURCE_DIR}/src/learnedterms.cpp"
    "${CMAKE_SOURCE_DIR}/src/appconfig.cpp"
    "${CMAKE_SOURCE_DIR}/src/hardwareprobe.cpp"
)

file(GLOB YUMU_UI_SOURCES "${CMAKE_SOURCE_DIR}/src/*.cpp" "${CMAKE_SOURCE_DIR}/src/*.h")
list(REMOVE_ITEM YUMU_UI_SOURCES "${CMAKE_SOURCE_DIR}/src/main.cpp")
yumu_add_test(tst_wheelguard
    tst_wheelguard.cpp
    "${CMAKE_SOURCE_DIR}/src/wheelguard.cpp"
)

yumu_add_test(tst_scrubbercues
    tst_scrubbercues.cpp
    "${CMAKE_SOURCE_DIR}/src/subtitlemodel.cpp"
)

yumu_add_test(tst_scrubcoalescer
    tst_scrubcoalescer.cpp
)

yumu_add_test(tst_appupdate
    tst_appupdate.cpp
    "${CMAKE_SOURCE_DIR}/src/appupdatechecker.cpp"
    "${CMAKE_SOURCE_DIR}/src/appupdateinstaller.cpp"
    "${CMAKE_SOURCE_DIR}/src/appconfig.cpp"
    "${CMAKE_SOURCE_DIR}/src/hardwareprobe.cpp"
)
if(WIN32)
    target_compile_definitions(tst_appupdate PRIVATE
        YUMU_UPDATER_BIN="$<TARGET_FILE:yumu-updater>"
    )
    add_dependencies(tst_appupdate yumu-updater)
endif()

yumu_add_test(tst_ui_smoke
    tst_ui_smoke.cpp
    ${YUMU_UI_SOURCES}
    "${CMAKE_SOURCE_DIR}/src/resources.qrc"
)
target_link_libraries(tst_ui_smoke PRIVATE Qt6::Multimedia Qt6::MultimediaWidgets)
