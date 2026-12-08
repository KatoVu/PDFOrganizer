cmake_minimum_required(VERSION 3.21)
project(PDFOrganizer VERSION 1.5.0 LANGUAGES CXX)

# The release workflow passes the tag's version; the updater compares it with GitHub's latest.
set(PDFORG_VERSION "${PROJECT_VERSION}" CACHE STRING "Version string compiled into the app")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# ── Find Qt6 ──────────────────────────────────────────────────────────────────
find_package(Qt6 REQUIRED COMPONENTS
    Core Widgets Sql Concurrent Network WebSockets Pdf
)

add_subdirectory(third_party/microtex)

# ── Sources ───────────────────────────────────────────────────────────────────
set(SOURCES
    src/main.cpp
    src/mainwindow.cpp

    src/api/apiclient.cpp
    src/api/apitypes.cpp

    src/models/annotation.cpp
    src/models/pdffile.cpp
    src/models/pdfmodel.cpp
    src/models/tagmodel.cpp
    src/models/foldermodel.cpp

    src/database/databasemanager.cpp

    src/controllers/annotationstore.cpp
    src/controllers/folderwatcher.cpp
    src/controllers/pdfcontroller.cpp
    src/controllers/tagcontroller.cpp
    src/controllers/textindexer.cpp

    src/views/folderpanel.cpp
    src/views/listview.cpp
    src/views/gridview.cpp
    src/views/tagmanagerdialog.cpp
    src/views/settingsdialog.cpp
    src/views/logindialog.cpp
    src/views/joingroupdialog.cpp
    src/views/annotationlayer.cpp
    src/views/askpanel.cpp
    src/views/paperpanel.cpp
    src/views/graphpanel.cpp
    src/utils/paperids.cpp
    src/views/pageview.cpp
    src/views/readerpane.cpp
    src/views/readerstyle.cpp
    src/views/readerwindow.cpp
    src/views/threadpanel.cpp

    src/delegates/listdelegate.cpp
    src/delegates/griddelegate.cpp

    src/utils/pdfopener.cpp
    src/utils/thumbnailgenerator.cpp
    src/utils/searchfilterproxy.cpp
    src/utils/updater.cpp
    src/utils/shortcuts.cpp
    src/utils/mentions.cpp
    src/utils/richtext.cpp
    src/utils/imagestore.cpp
    src/api/aiclient.cpp
    src/views/detailsection.cpp
    src/views/wraptext.cpp

    resources/resources.qrc
)

set(HEADERS
    src/mainwindow.h
    src/api/apiclient.h
    src/api/apitypes.h
    src/models/annotation.h
    src/models/pdffile.h
    src/models/pdfmodel.h
    src/models/tagmodel.h
    src/models/foldermodel.h
    src/database/databasemanager.h
    src/controllers/annotationstore.h
    src/controllers/folderwatcher.h
    src/controllers/pdfcontroller.h
    src/controllers/tagcontroller.h
    src/controllers/textindexer.h
    src/views/folderpanel.h
    src/views/listview.h
    src/views/gridview.h
    src/views/tagmanagerdialog.h
    src/views/settingsdialog.h
    src/views/logindialog.h
    src/views/joingroupdialog.h
    src/views/annotationlayer.h
    src/views/askpanel.h
    src/views/paperpanel.h
    src/views/graphpanel.h
    src/utils/paperids.h
    src/views/pageview.h
    src/views/readerpane.h
    src/views/readerstyle.h
    src/views/readerwindow.h
    src/views/threadpanel.h
    src/delegates/listdelegate.h
    src/delegates/griddelegate.h
    src/delegates/syncbadge.h
    src/utils/pdfopener.h
    src/utils/thumbnailgenerator.h
    src/utils/searchfilterproxy.h
    src/utils/updater.h
    src/utils/shortcuts.h
    src/utils/mentions.h
    src/utils/richtext.h
    src/utils/imagestore.h
    src/api/aiclient.h
    src/views/detailsection.h
    src/views/wraptext.h
)

# ── Application icon ─────────────────────────────────────────────────────────
# Single source of truth for the app icon; platform-native formats are
# generated from it at build time so there's nothing extra to keep in sync.
set(APP_ICON_PNG ${CMAKE_SOURCE_DIR}/assets/icon.png)
set(APP_ICON_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${APP_ICON_GEN_DIR})

if(WIN32)
    find_program(IMAGEMAGICK_CONVERT NAMES magick convert)
    if(IMAGEMAGICK_CONVERT)
        set(APP_ICON_ICO ${APP_ICON_GEN_DIR}/app.ico)
        set(APP_ICON_RC ${APP_ICON_GEN_DIR}/app_icon.rc)
        add_custom_command(
            OUTPUT ${APP_ICON_ICO}
            COMMAND ${IMAGEMAGICK_CONVERT} ${APP_ICON_PNG}
                    -define icon:auto-resize=256,128,64,48,32,16
                    ${APP_ICON_ICO}
            DEPENDS ${APP_ICON_PNG}
            COMMENT "Generating Windows app icon (.ico) from assets/icon.png"
        )
        file(WRITE ${APP_ICON_RC} "IDI_ICON1 ICON \"${APP_ICON_ICO}\"\n")
        set_source_files_properties(${APP_ICON_RC} PROPERTIES OBJECT_DEPENDS ${APP_ICON_ICO})
        list(APPEND SOURCES ${APP_ICON_RC})
    else()
        message(WARNING "ImageMagick not found — the Windows .exe will not have an embedded icon")
    endif()
elseif(APPLE)
    find_program(SIPS_EXE sips)
    find_program(ICONUTIL_EXE iconutil)
    if(SIPS_EXE AND ICONUTIL_EXE)
        set(APP_ICONSET_DIR ${APP_ICON_GEN_DIR}/app.iconset)
        set(APP_ICON_ICNS ${APP_ICON_GEN_DIR}/app.icns)
        add_custom_command(
            OUTPUT ${APP_ICON_ICNS}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${APP_ICONSET_DIR}
            COMMAND ${SIPS_EXE} -z 16   16   ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_16x16.png
            COMMAND ${SIPS_EXE} -z 32   32   ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_16x16@2x.png
            COMMAND ${SIPS_EXE} -z 32   32   ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_32x32.png
            COMMAND ${SIPS_EXE} -z 64   64   ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_32x32@2x.png
            COMMAND ${SIPS_EXE} -z 128  128  ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_128x128.png
            COMMAND ${SIPS_EXE} -z 256  256  ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_128x128@2x.png
            COMMAND ${SIPS_EXE} -z 256  256  ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_256x256.png
            COMMAND ${SIPS_EXE} -z 512  512  ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_256x256@2x.png
            COMMAND ${SIPS_EXE} -z 512  512  ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_512x512.png
            COMMAND ${SIPS_EXE} -z 1024 1024 ${APP_ICON_PNG} --out ${APP_ICONSET_DIR}/icon_512x512@2x.png
            COMMAND ${ICONUTIL_EXE} -c icns ${APP_ICONSET_DIR} -o ${APP_ICON_ICNS}
            DEPENDS ${APP_ICON_PNG}
            COMMENT "Generating macOS app icon (.icns) from assets/icon.png"
        )
        set_source_files_properties(${APP_ICON_ICNS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        list(APPEND SOURCES ${APP_ICON_ICNS})
    else()
        message(WARNING "sips/iconutil not found — the macOS .app bundle will not have an icon")
    endif()
endif()

# ── Executable ────────────────────────────────────────────────────────────────
add_executable(PDFOrganizer ${SOURCES} ${HEADERS})

target_include_directories(PDFOrganizer PRIVATE src)
target_compile_definitions(PDFOrganizer PRIVATE PDFORG_VERSION="${PDFORG_VERSION}")

target_link_libraries(PDFOrganizer PRIVATE
    Qt6::Core
    Qt6::Widgets
    Qt6::Sql
    Qt6::Concurrent
    Qt6::Network
    Qt6::WebSockets
    Qt6::Pdf
    microtex
)

# ── Platform-specific ─────────────────────────────────────────────────────────
if(WIN32)
    set_target_properties(PDFOrganizer PROPERTIES WIN32_EXECUTABLE TRUE)
elseif(APPLE)
    # The custom plist lists PDF as a document type, so Finder offers "Open With" PDFOrganizer.
    set_target_properties(PDFOrganizer PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/resources/macos/Info.plist.in
        MACOSX_BUNDLE_ICON_FILE app.icns
        MACOSX_BUNDLE_GUI_IDENTIFIER app.pdforganizer.PDFOrganizer
        MACOSX_BUNDLE_BUNDLE_NAME PDFOrganizer
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PDFORG_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PDFORG_VERSION}
    )
endif()

# ── API smoke test ────────────────────────────────────────────────────────────
# Exercises ApiClient against a running backend. Off by default because it
# needs a live server:
#   cmake -S . -B build -DBUILD_API_SMOKETEST=ON
#   ./build/apiclient_smoketest http://localhost:8000
option(BUILD_API_SMOKETEST "Build the ApiClient integration smoke test" OFF)

if(BUILD_API_SMOKETEST)
    add_executable(apiclient_smoketest
        tests/apiclient_smoketest.cpp
        src/api/apiclient.cpp
        src/api/apitypes.cpp
        src/api/apiclient.h
        src/api/apitypes.h
        src/controllers/annotationstore.cpp
        src/controllers/annotationstore.h
        src/utils/imagestore.cpp
        src/utils/imagestore.h
        src/database/databasemanager.cpp
        src/database/databasemanager.h
        src/models/annotation.cpp
        src/models/pdffile.cpp
    )
    target_include_directories(apiclient_smoketest PRIVATE src)
    target_link_libraries(apiclient_smoketest PRIVATE Qt6::Core Qt6::Gui Qt6::Sql Qt6::Network Qt6::WebSockets)
endif()

# ── Database test ─────────────────────────────────────────────────────────────
# Local SQLite only, no server needed:
#   cmake -S . -B build -DBUILD_DB_TEST=ON
#   ./build/database_test
option(BUILD_DB_TEST "Build the DatabaseManager test" OFF)

if(BUILD_DB_TEST)
    add_executable(database_test
        tests/database_test.cpp
        src/database/databasemanager.cpp
        src/database/databasemanager.h
        src/models/annotation.cpp
        src/models/pdffile.cpp
        src/models/pdfmodel.cpp
        src/models/pdfmodel.h
        src/utils/paperids.cpp
        src/utils/searchfilterproxy.cpp
        src/utils/searchfilterproxy.h
        src/utils/mentions.cpp
        src/utils/mentions.h
        src/utils/richtext.cpp
        src/utils/richtext.h
        src/api/aiclient.cpp
        src/api/aiclient.h
        src/utils/shortcuts.cpp
        src/utils/shortcuts.h
    )
    target_include_directories(database_test PRIVATE src)
    target_link_libraries(database_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Sql Qt6::Network microtex)
endif()

# ── Updater test ──────────────────────────────────────────────────────────────
# Checks the updater end to end against a local HTTP server and a fake install,
# using this platform's install step:
#   cmake -S . -B build -DBUILD_UPDATER_TEST=ON
#   cmake --build build --target updater_test && ./build/updater_test
option(BUILD_UPDATER_TEST "Build the Updater test" OFF)

if(BUILD_UPDATER_TEST)
    add_executable(updater_test
        tests/updater_test.cpp
        src/utils/updater.cpp
        src/utils/updater.h
    )
    target_include_directories(updater_test PRIVATE src)
    target_link_libraries(updater_test PRIVATE Qt6::Core Qt6::Network)
endif()

# ── Install ───────────────────────────────────────────────────────────────────
install(TARGETS PDFOrganizer DESTINATION bin)
