cmake_minimum_required(VERSION 3.18.1)
project("chdnptyjni")

add_library(chdnptyjni SHARED
    ${CMAKE_CURRENT_SOURCE_DIR}/chdnptyjni.c
)

target_compile_features(chdnptyjni PRIVATE c_std_11)

target_link_options(chdnptyjni PRIVATE "-Wl,-z,max-page-size=16384")

target_link_libraries(chdnptyjni
    log
)
