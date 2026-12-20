# SPDX-License-Identifier: Apache-2.0
add_library(cardkit_host_scheduler STATIC scheduler.cpp)
target_include_directories(cardkit_host_scheduler PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cardkit_host_scheduler PUBLIC cardkit_host_ipc cardkit_host_compositor cardkit_frame_transport)
target_compile_definitions(cardkit_host_scheduler PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)

if(BUILD_TESTING)
  add_executable(cardkit_scheduler_e2e_test tests/scheduler_e2e_test.cpp)
  target_link_libraries(cardkit_scheduler_e2e_test PRIVATE cardkit_host_scheduler cardkit_sdk_cpp)
  target_compile_definitions(cardkit_scheduler_e2e_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  add_test(NAME cardkit_scheduler_e2e_test COMMAND cardkit_scheduler_e2e_test)
endif()
