# SPDX-License-Identifier: Apache-2.0
add_subdirectory(ipc)
add_subdirectory(compositor)
add_subdirectory(frame-transport)
add_subdirectory(scheduler)
add_subdirectory(store)
add_subdirectory(start-provider)
add_subdirectory(layout)
add_subdirectory(integrity)
add_subdirectory(startup)

add_executable(cardkit-host main.cpp)
target_link_libraries(cardkit-host PRIVATE cardkit_host_startup cardkit_host_compositor cardkit_host_scheduler cardkit_start_provider cardkit_manifest_store cardkit_host_layout cardkit_integrity)
target_compile_definitions(cardkit-host PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
