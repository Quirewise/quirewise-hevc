cmake_minimum_required(VERSION 3.18)
project(quirewise-hevc VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
include(CheckLinkerFlag)

# Reproducible binaries: omit the PE build timestamp when the active linker
# accepts the flag. Probing keeps GCC MinGW/MSVC reproducible and lets
# toolchains whose linkers reject the flag (for example Zig CC) build as-is.
set(QUIREWISE_HEVC_NO_TIMESTAMP_LINK_OPTIONS "")
if(MINGW)
    check_linker_flag(C "-Wl,--no-insert-timestamp"
        QUIREWISE_HEVC_LINKER_NO_INSERT_TIMESTAMP)
    if(QUIREWISE_HEVC_LINKER_NO_INSERT_TIMESTAMP)
        set(QUIREWISE_HEVC_NO_TIMESTAMP_LINK_OPTIONS
            "-Wl,--no-insert-timestamp")
    endif()
elseif(MSVC)
    check_linker_flag(C "/Brepro" QUIREWISE_HEVC_LINKER_BREPRO)
    if(QUIREWISE_HEVC_LINKER_BREPRO)
        set(QUIREWISE_HEVC_NO_TIMESTAMP_LINK_OPTIONS "/Brepro")
    endif()
endif()

option(QUIREWISE_HEVC_BUILD_STATIC "Build the static library" ON)
option(QUIREWISE_HEVC_BUILD_SHARED "Build the shared library" ON)
option(QUIREWISE_HEVC_BUILD_EXAMPLES "Build the direct-call example" ON)
option(QUIREWISE_HEVC_BUILD_TESTS "Build the test suite" ON)

if(NOT QUIREWISE_HEVC_BUILD_STATIC AND NOT QUIREWISE_HEVC_BUILD_SHARED)
    message(FATAL_ERROR "At least one of QUIREWISE_HEVC_BUILD_STATIC / QUIREWISE_HEVC_BUILD_SHARED must be ON")
endif()

set(QUIREWISE_HEVC_SOURCES
    src/hevc_api.c
    src/hevc_bitstream.c
    src/hevc_cabac.c
    src/hevc_contexts.c
    src/hevc_decode.c
    src/hevc_decode_pipeline.c
    src/hevc_encode.c
    src/hevc_headers.c
    src/hevc_headers_write.c
    src/hevc_intra.c
    src/hevc_recon.c
    src/hevc_stream.c
    src/hevc_tables.c
    src/hevc_transform.c
)

set(QUIREWISE_HEVC_PUBLIC_HEADERS
    include/quirewise/hevc/hevc.h
)

function(quirewise_hevc_common_target target)
    target_compile_features(${target} PUBLIC c_std_11)
    target_include_directories(${target}
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
    )
endfunction()

set(QUIREWISE_HEVC_TARGETS "")

if(QUIREWISE_HEVC_BUILD_STATIC)
    add_library(quirewise_hevc_static STATIC ${QUIREWISE_HEVC_SOURCES})
    quirewise_hevc_common_target(quirewise_hevc_static)
    target_compile_definitions(quirewise_hevc_static PUBLIC QWHEVC_STATIC)
    set_target_properties(quirewise_hevc_static PROPERTIES
        OUTPUT_NAME quirewise_hevc_static
        EXPORT_NAME HevcStatic
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    )
    add_library(Quirewise::HevcStatic ALIAS quirewise_hevc_static)
    list(APPEND QUIREWISE_HEVC_TARGETS quirewise_hevc_static)
endif()

if(QUIREWISE_HEVC_BUILD_SHARED)
    add_library(quirewise_hevc SHARED ${QUIREWISE_HEVC_SOURCES})
    quirewise_hevc_common_target(quirewise_hevc)
    target_compile_definitions(quirewise_hevc PRIVATE QWHEVC_BUILDING_DLL)
    set_target_properties(quirewise_hevc PROPERTIES
        OUTPUT_NAME quirewise_hevc
        EXPORT_NAME Hevc
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    )
    if(UNIX)
        set_target_properties(quirewise_hevc PROPERTIES
            VERSION ${PROJECT_VERSION}
            SOVERSION ${PROJECT_VERSION_MAJOR}
        )
    endif()
    if(QUIREWISE_HEVC_NO_TIMESTAMP_LINK_OPTIONS)
        target_link_options(quirewise_hevc PRIVATE
            ${QUIREWISE_HEVC_NO_TIMESTAMP_LINK_OPTIONS})
    endif()
    add_library(Quirewise::Hevc ALIAS quirewise_hevc)
    list(APPEND QUIREWISE_HEVC_TARGETS quirewise_hevc)
endif()

# Preferred build-tree target for the example/tests.
if(QUIREWISE_HEVC_BUILD_STATIC)
    set(QUIREWISE_HEVC_LOCAL_TARGET quirewise_hevc_static)
else()
    set(QUIREWISE_HEVC_LOCAL_TARGET quirewise_hevc)
endif()

if(QUIREWISE_HEVC_BUILD_EXAMPLES)
    add_executable(quirewise_hevc_example examples/example_decode.c)
    target_link_libraries(quirewise_hevc_example PRIVATE ${QUIREWISE_HEVC_LOCAL_TARGET})
    target_compile_features(quirewise_hevc_example PRIVATE c_std_11)
    if(NOT MSVC)
        target_compile_options(quirewise_hevc_example PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    set_target_properties(quirewise_hevc_example PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
endif()

if(BUILD_TESTING AND QUIREWISE_HEVC_BUILD_TESTS)
    add_executable(quirewise_hevc_tests tests/test_hevc.c)
    target_link_libraries(quirewise_hevc_tests PRIVATE ${QUIREWISE_HEVC_LOCAL_TARGET})
    if(UNIX)
        # The test harness computes PSNR/MSE with log10() from libm; the
        # library and example themselves only need libc.
        target_link_libraries(quirewise_hevc_tests PRIVATE m)
    endif()
    target_compile_features(quirewise_hevc_tests PRIVATE c_std_11)
    target_compile_definitions(quirewise_hevc_tests PRIVATE
        QWHEVC_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
    )
    target_include_directories(quirewise_hevc_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(NOT MSVC)
        target_compile_options(quirewise_hevc_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    set_target_properties(quirewise_hevc_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    foreach(test_name known roundtrip negative boundary api)
        add_test(NAME hevc_${test_name}
                 COMMAND quirewise_hevc_tests ${test_name} ${CMAKE_CURRENT_SOURCE_DIR}/tests/data)
    endforeach()
endif()

# ---- installation ----
install(TARGETS ${QUIREWISE_HEVC_TARGETS}
        EXPORT quirewise-hevc-targets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${QUIREWISE_HEVC_PUBLIC_HEADERS}
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/quirewise/hevc)
install(FILES README.md LICENSE DEPENDENCIES.md docs/PROVENANCE.md
        DESTINATION ${CMAKE_INSTALL_DATADIR}/quirewise-hevc)
install(FILES examples/example_decode.c
        DESTINATION ${CMAKE_INSTALL_DATADIR}/quirewise-hevc/examples)

set(QUIREWISE_HEVC_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/quirewise-hevc")
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/quirewise-hevc-config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/quirewise-hevc-config.cmake"
    INSTALL_DESTINATION "${QUIREWISE_HEVC_CMAKE_INSTALL_DIR}"
    NO_SET_AND_CHECK_MACRO
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/quirewise-hevc-config-version.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/quirewise-hevc-config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/quirewise-hevc-config-version.cmake"
    DESTINATION "${QUIREWISE_HEVC_CMAKE_INSTALL_DIR}")
install(EXPORT quirewise-hevc-targets
        NAMESPACE Quirewise::
        FILE quirewise-hevc-targets.cmake
        DESTINATION "${QUIREWISE_HEVC_CMAKE_INSTALL_DIR}")
