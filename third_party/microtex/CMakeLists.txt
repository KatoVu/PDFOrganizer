file(GLOB_RECURSE MICROTEX_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(microtex STATIC
    ${MICROTEX_SOURCES}
    ../tinyxml2/tinyxml2.cpp
    microtex.qrc
)
set_target_properties(microtex PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC ON)
target_include_directories(microtex SYSTEM PUBLIC src)
target_include_directories(microtex PRIVATE ../tinyxml2)
target_compile_definitions(microtex PUBLIC BUILD_QT)
target_link_libraries(microtex PUBLIC Qt6::Gui)
if(MSVC)
    target_compile_options(microtex PRIVATE /utf-8 /w)
else()
    target_compile_options(microtex PRIVATE -w)
endif()
