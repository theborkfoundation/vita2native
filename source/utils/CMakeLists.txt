cmake_minimum_required(VERSION 3.18)

project(v2n-utils VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# The same extraction pipeline and catalog/download core the launcher uses.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../package"
                 "${CMAKE_CURRENT_BINARY_DIR}/package")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../download"
                 "${CMAKE_CURRENT_BINARY_DIR}/download")

add_executable(v2n-utils
    src/main.cpp
    src/cli.cpp
    src/args.cpp
    src/cmd_extract.cpp
    src/cmd_download.cpp
    src/cmd_search.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../../external/argparse/argparse.c")
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/../../external/argparse/argparse.c"
    PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(v2n-utils PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../external/argparse")
target_compile_definitions(v2n-utils PRIVATE V2N_UTILS_VERSION="${PROJECT_VERSION}")
target_compile_features(v2n-utils PRIVATE cxx_std_17)
target_link_libraries(v2n-utils PRIVATE v2n_download_core)
target_compile_options(v2n-utils PRIVATE -Wall -Wextra -Wno-unused-parameter)
