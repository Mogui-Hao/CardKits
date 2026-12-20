find_package(pybind11 CONFIG QUIET)
if(NOT pybind11_FOUND)
  message(STATUS "pybind11 not found; skipping CardKit Python native module (pip install pybind11 and pass -Dpybind11_DIR=...).")
  return()
endif()

pybind11_add_module(cardkit_python_native MODULE native/module.cpp)
target_link_libraries(cardkit_python_native PRIVATE cardkit_sdk_cpp cardkit_frame_transport)
set_target_properties(cardkit_python_native PROPERTIES
  OUTPUT_NAME "_native"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
foreach(cfg RELEASE DEBUG RELWITHDEBINFO MINSIZEREL)
  set_target_properties(cardkit_python_native PROPERTIES
    "LIBRARY_OUTPUT_DIRECTORY_${cfg}" "${CMAKE_CURRENT_BINARY_DIR}"
    "RUNTIME_OUTPUT_DIRECTORY_${cfg}" "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

if(BUILD_TESTING)
  find_package(Python COMPONENTS Interpreter REQUIRED)
  add_test(NAME cardkit_python_sdk_tests
           COMMAND "${Python_EXECUTABLE}" -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -v)
  set_tests_properties(cardkit_python_sdk_tests PROPERTIES
    ENVIRONMENT_MODIFICATION "PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_BINARY_DIR};PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_SOURCE_DIR}")
endif()

if(BUILD_TESTING)
  add_executable(cardkit_scheduler_python_e2e_test "${CMAKE_SOURCE_DIR}/host/scheduler/tests/scheduler_python_e2e_test.cpp")
  target_link_libraries(cardkit_scheduler_python_e2e_test PRIVATE cardkit_host_scheduler)
  target_compile_definitions(cardkit_scheduler_python_e2e_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE
    CARDKIT_PYTHON_EXECUTABLE="${Python_EXECUTABLE}"
    CARDKIT_CLOCK_SAMPLE="${CMAKE_SOURCE_DIR}/samples/clock-python/main.py")
  add_test(NAME cardkit_scheduler_python_e2e_test COMMAND cardkit_scheduler_python_e2e_test)
  set_tests_properties(cardkit_scheduler_python_e2e_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_BINARY_DIR};PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_SOURCE_DIR}")
endif()

if(BUILD_TESTING)
  add_executable(cardkit_scheduler_python_dual_e2e_test "${CMAKE_SOURCE_DIR}/host/scheduler/tests/scheduler_python_dual_e2e_test.cpp")
  target_link_libraries(cardkit_scheduler_python_dual_e2e_test PRIVATE cardkit_host_scheduler)
  target_compile_definitions(cardkit_scheduler_python_dual_e2e_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE
    CARDKIT_PYTHON_EXECUTABLE="${Python_EXECUTABLE}"
    CARDKIT_CLOCK_SAMPLE="${CMAKE_SOURCE_DIR}/samples/clock-python/main.py"
    CARDKIT_WEATHER_SAMPLE="${CMAKE_SOURCE_DIR}/samples/weather-python/main.py")
  add_test(NAME cardkit_scheduler_python_dual_e2e_test COMMAND cardkit_scheduler_python_dual_e2e_test)
  set_tests_properties(cardkit_scheduler_python_dual_e2e_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_BINARY_DIR};PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_SOURCE_DIR}")
endif()

if(BUILD_TESTING)
  add_executable(cardkit_appcontainer_e2e_test "${CMAKE_SOURCE_DIR}/host/scheduler/tests/scheduler_python_appcontainer_e2e_test.cpp")
  target_link_libraries(cardkit_appcontainer_e2e_test PRIVATE cardkit_host_scheduler cardkit_start_provider cardkit_manifest_store cardkit_host_layout)
  target_compile_definitions(cardkit_appcontainer_e2e_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE
    CARDKIT_PYTHON_EXECUTABLE="${Python_EXECUTABLE}"
    CARDKIT_SDK_PYTHON_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    CARDKIT_SDK_PYTHON_BUILD_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    CARDKIT_CLOCK_SAMPLE="${CMAKE_SOURCE_DIR}/samples/clock-python/main.py"
    CARDKIT_WEATHER_SAMPLE="${CMAKE_SOURCE_DIR}/samples/weather-python/main.py")
  add_test(NAME cardkit_appcontainer_e2e_test COMMAND cardkit_appcontainer_e2e_test)
  set_tests_properties(cardkit_appcontainer_e2e_test PROPERTIES
    ENVIRONMENT_MODIFICATION "PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_BINARY_DIR};PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_SOURCE_DIR}")
endif()
