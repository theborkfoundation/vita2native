cmake_minimum_required(VERSION 3.18)

# Catalog + download/install core shared by the launcher and v2n-utils.
# Standalone configure is supported for development; consumers (source/launcher,
# source/utils) add their own ../package first.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(v2n-download LANGUAGES C CXX)
    add_subdirectory("../package" "${CMAKE_CURRENT_BINARY_DIR}/package")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(V2N_DOWNLOAD_CURL REQUIRED libcurl)

add_library(v2n_download_core STATIC
    nopaystation.cpp
    http_client.cpp
    staging.cpp
    install.cpp)
target_compile_features(v2n_download_core PUBLIC cxx_std_17)
target_include_directories(v2n_download_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    ${V2N_DOWNLOAD_CURL_INCLUDE_DIRS})
target_link_directories(v2n_download_core PUBLIC ${V2N_DOWNLOAD_CURL_LIBRARY_DIRS})
target_link_libraries(v2n_download_core PUBLIC v2n_extract_core ${V2N_DOWNLOAD_CURL_LIBRARIES})
target_compile_options(v2n_download_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
