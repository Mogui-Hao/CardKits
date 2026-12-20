# SPDX-License-Identifier: Apache-2.0
add_library(cardkit_host_compositor STATIC compositor.cpp)
target_include_directories(cardkit_host_compositor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cardkit_host_compositor PUBLIC d3d11 dxgi dxguid dcomp dwmapi user32 gdi32 ole32)
target_compile_definitions(cardkit_host_compositor PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)

if(BUILD_TESTING)
  add_executable(cardkit_compositor_smoke_test tests/compositor_smoke_test.cpp)
  target_link_libraries(cardkit_compositor_smoke_test PRIVATE cardkit_host_compositor)
  target_compile_definitions(cardkit_compositor_smoke_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  add_test(NAME cardkit_compositor_smoke_test COMMAND cardkit_compositor_smoke_test)
endif()
