# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.24)
project(CardKit LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
add_subdirectory(proto)
add_subdirectory(host)
add_subdirectory(sdk-cpp)
add_subdirectory(sdk-python)
