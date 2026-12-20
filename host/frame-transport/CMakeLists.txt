# SPDX-License-Identifier: Apache-2.0
add_library(cardkit_frame_transport STATIC frame_transport.cpp)
target_include_directories(cardkit_frame_transport PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(cardkit_frame_transport PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)

if(BUILD_TESTING)
  add_executable(cardkit_frame_transport_tests tests/frame_transport_test.cpp)
  target_link_libraries(cardkit_frame_transport_tests PRIVATE cardkit_frame_transport)
  target_compile_definitions(cardkit_frame_transport_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  add_test(NAME cardkit_frame_transport_tests COMMAND cardkit_frame_transport_tests)
endif()
