# SPDX-License-Identifier: Apache-2.0
add_library(cardkit_host_ipc STATIC ipc_server.cpp)
target_include_directories(cardkit_host_ipc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cardkit_host_ipc PUBLIC cardkit_proto advapi32)
target_compile_definitions(cardkit_host_ipc PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)

if(BUILD_TESTING)
  add_executable(cardkit_host_ipc_tests tests/ipc_server_test.cpp)
  target_link_libraries(cardkit_host_ipc_tests PRIVATE cardkit_host_ipc)
  target_compile_definitions(cardkit_host_ipc_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  add_test(NAME cardkit_host_ipc_tests COMMAND cardkit_host_ipc_tests)
endif()
