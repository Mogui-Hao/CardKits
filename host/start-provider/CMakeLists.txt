# SPDX-License-Identifier: Apache-2.0
add_library(cardkit_start_provider STATIC start_provider.cpp)
target_include_directories(cardkit_start_provider PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cardkit_start_provider PUBLIC cardkit_manifest_store cardkit_integrity userenv advapi32)
target_compile_definitions(cardkit_start_provider PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)

if(BUILD_TESTING)
  add_executable(cardkit_start_provider_probe tests/start_provider_probe.cpp)
  target_compile_definitions(cardkit_start_provider_probe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  add_executable(cardkit_start_provider_tests tests/start_provider_test.cpp)
  target_link_libraries(cardkit_start_provider_tests PRIVATE cardkit_start_provider)
  target_compile_definitions(cardkit_start_provider_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE
    CARDKIT_SIGN_DEV_SCRIPT="${CMAKE_SOURCE_DIR}/tools/sign-dev-provider.ps1")
  add_test(NAME cardkit_start_provider_tests COMMAND cardkit_start_provider_tests)
endif()
