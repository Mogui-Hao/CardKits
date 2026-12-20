# SPDX-License-Identifier: MIT
add_library(cardkit_sdk_cpp STATIC provider_channel.cpp)
target_include_directories(cardkit_sdk_cpp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cardkit_sdk_cpp PUBLIC cardkit_proto advapi32)
target_compile_definitions(cardkit_sdk_cpp PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
