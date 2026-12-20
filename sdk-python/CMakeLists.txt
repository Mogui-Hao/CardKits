find_package(pybind11 CONFIG QUIET)
if(NOT pybind11_FOUND)
  message(STATUS "pybind11 not found; skipping CardKit Python native module (pip install pybind11 and pass -Dpybind11_DIR=...).")
  return()
endif()

pybind11_add_module(cardkit_python_native MODULE native/module.cpp)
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
