cmake_minimum_required(VERSION 3.16)
project(quirewise-hevc-consumer LANGUAGES C)

# Minimal downstream project used to verify the installed package. It only
# consumes the installed public header and the installed CMake package; it
# does not reference the quirewise-hevc source tree, tests or fixtures.
set(QWHEVC_CONSUMER_TARGET "Quirewise::HevcStatic" CACHE STRING
    "Imported target to link (Quirewise::HevcStatic or Quirewise::Hevc)")
set(QWHEVC_CONSUMER_MODE "static" CACHE STRING "Label printed by the consumer")

find_package(quirewise-hevc CONFIG REQUIRED)

add_executable(qwhevc_consumer main.c)
target_compile_features(qwhevc_consumer PRIVATE c_std_11)
target_compile_definitions(qwhevc_consumer PRIVATE
    QWHEVC_CONSUMER_MODE="${QWHEVC_CONSUMER_MODE}")
target_link_libraries(qwhevc_consumer PRIVATE ${QWHEVC_CONSUMER_TARGET})
if(NOT MSVC)
    target_compile_options(qwhevc_consumer PRIVATE -Wall -Wextra -Wpedantic)
endif()
