# SPDX-License-Identifier: Apache-2.0
add_library(cardkit_manifest_store STATIC manifest_store.cpp)
target_include_directories(cardkit_manifest_store PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(cardkit_manifest_store PUBLIC cxx_std_20)
target_compile_definitions(cardkit_manifest_store PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)

if(BUILD_TESTING)
  add_executable(cardkit_manifest_store_tests tests/manifest_store_test.cpp)
  target_link_libraries(cardkit_manifest_store_tests PRIVATE cardkit_manifest_store)
  target_compile_definitions(cardkit_manifest_store_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  add_test(NAME cardkit_manifest_store_tests COMMAND cardkit_manifest_store_tests)
endif()
