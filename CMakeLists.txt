cmake_minimum_required(VERSION 3.21)
project(JusticeViewer VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Pdf PrintSupport Concurrent Network)

# --- qpdf (Zusammenfügen, Teilen, Drehen von PDFs) ---------------------------
# Reihenfolge: installiertes Paket -> pkg-config -> Quelltext-Download.
find_package(qpdf CONFIG QUIET)
if(TARGET qpdf::libqpdf)
    set(JV_QPDF_TARGET qpdf::libqpdf)
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(QPDF IMPORTED_TARGET QUIET libqpdf)
    endif()
    if(TARGET PkgConfig::QPDF)
        set(JV_QPDF_TARGET PkgConfig::QPDF)
    else()
        include(FetchContent)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
        set(REQUIRE_CRYPTO_NATIVE ON CACHE BOOL "" FORCE)
        set(USE_IMPLICIT_CRYPTO OFF CACHE BOOL "" FORCE)
        set(BUILD_DOC OFF CACHE BOOL "" FORCE)
        set(INSTALL_EXAMPLES OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(qpdf_src
            URL https://github.com/qpdf/qpdf/releases/download/v11.9.1/qpdf-11.9.1.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_GetProperties(qpdf_src)
        if(NOT qpdf_src_POPULATED)
            FetchContent_Populate(qpdf_src)
            add_subdirectory(${qpdf_src_SOURCE_DIR} ${qpdf_src_BINARY_DIR} EXCLUDE_FROM_ALL)
        endif()
        set(JV_QPDF_TARGET libqpdf)
    endif()
endif()

file(GLOB_RECURSE JV_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)

qt_add_executable(JusticeViewer WIN32 ${JV_SOURCES} resources/resources.qrc)
if(WIN32)
    target_sources(JusticeViewer PRIVATE resources/app.rc)
endif()
target_include_directories(JusticeViewer PRIVATE src)
target_link_libraries(JusticeViewer PRIVATE
    Qt6::Widgets Qt6::Pdf Qt6::PrintSupport Qt6::Concurrent Qt6::Network ${JV_QPDF_TARGET})
target_compile_definitions(JusticeViewer PRIVATE
    POINTERHOLDER_TRANSITION=4 JV_VERSION="${PROJECT_VERSION}")
if(MSVC)
    target_compile_options(JusticeViewer PRIVATE /W3 /utf-8)
else()
    target_compile_options(JusticeViewer PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

install(TARGETS JusticeViewer RUNTIME DESTINATION bin)
