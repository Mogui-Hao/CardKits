add_library(cardkit_host_startup STATIC host_startup.cpp)
target_include_directories(cardkit_host_startup PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(cardkit_host_startup PUBLIC cardkit_host_scheduler cardkit_start_provider cardkit_manifest_store cardkit_host_layout cardkit_integrity)
target_compile_definitions(cardkit_host_startup PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
if(BUILD_TESTING)
  find_package(Python COMPONENTS Interpreter QUIET)
  add_executable(cardkit_host_startup_tests tests/host_startup_test.cpp)
  target_link_libraries(cardkit_host_startup_tests PRIVATE cardkit_host_startup cardkit_host_compositor)
  target_compile_definitions(cardkit_host_startup_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  if(Python_EXECUTABLE)
    target_compile_definitions(cardkit_host_startup_tests PRIVATE CARDKIT_PYTHON_EXECUTABLE="${Python_EXECUTABLE}")
  endif()
  target_compile_definitions(cardkit_host_startup_tests PRIVATE
    CARDKIT_SDK_PYTHON_DIR="${CMAKE_SOURCE_DIR}/sdk-python"
    CARDKIT_SDK_PYTHON_BUILD_DIR="${CMAKE_BINARY_DIR}/sdk-python"
    CARDKIT_CLOCK_SAMPLE="${CMAKE_SOURCE_DIR}/samples/clock-python/main.py"
    CARDKIT_WEATHER_SAMPLE="${CMAKE_SOURCE_DIR}/samples/weather-python/main.py")
  add_test(NAME cardkit_host_startup_tests COMMAND cardkit_host_startup_tests)
  set_tests_properties(cardkit_host_startup_tests PROPERTIES
    ENVIRONMENT_MODIFICATION "PYTHONPATH=path_list_prepend:${CMAKE_BINARY_DIR}/sdk-python;PYTHONPATH=path_list_prepend:${CMAKE_SOURCE_DIR}/sdk-python")
endif()
