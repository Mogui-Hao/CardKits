# SPDX-License-Identifier: MIT
include(FetchContent)

# Protobuf v21.12 (no Abseil dependency). Static libprotobuf + protoc.
set(protobuf_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(protobuf_BUILD_PROTOC_BINARIES ON CACHE BOOL "" FORCE)
set(protobuf_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(protobuf_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(protobuf_WITH_ZLIB OFF CACHE BOOL "" FORCE)
set(protobuf_INSTALL OFF CACHE BOOL "" FORCE)
set(protobuf_MSVC_STATIC_RUNTIME OFF CACHE BOOL "" FORCE)

FetchContent_Declare(protobuf
  GIT_REPOSITORY https://github.com/protocolbuffers/protobuf.git
  GIT_TAG v21.12
  GIT_SHALLOW TRUE
  GIT_PROGRESS FALSE
  UPDATE_DISCONNECTED TRUE)
FetchContent_MakeAvailable(protobuf)

if(TARGET protobuf::protoc)
  set(CARDKIT_PROTOC protobuf::protoc)
elseif(TARGET protoc)
  set(CARDKIT_PROTOC protoc)
else()
  message(FATAL_ERROR "protoc target not found after FetchContent(protobuf)")
endif()

set(CARDKIT_PROTO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${CARDKIT_PROTO_GEN_DIR}")
set(CARDKIT_PROTO_CC "${CARDKIT_PROTO_GEN_DIR}/cardkit.pb.cc")
set(CARDKIT_PROTO_H "${CARDKIT_PROTO_GEN_DIR}/cardkit.pb.h")
add_custom_command(
  OUTPUT "${CARDKIT_PROTO_CC}" "${CARDKIT_PROTO_H}"
  COMMAND ${CARDKIT_PROTOC} --proto_path=${CMAKE_CURRENT_SOURCE_DIR} --cpp_out=${CARDKIT_PROTO_GEN_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/cardkit.proto
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cardkit.proto"
  COMMENT "Generating cardkit.pb.cc/h"
  VERBATIM)

add_library(cardkit_proto STATIC codec.cpp "${CARDKIT_PROTO_CC}" "${CARDKIT_PROTO_H}")
target_include_directories(cardkit_proto PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CARDKIT_PROTO_GEN_DIR}")
target_link_libraries(cardkit_proto PUBLIC protobuf::libprotobuf)

if(BUILD_TESTING)
  add_executable(cardkit_codec_tests tests/codec_test.cpp)
  target_link_libraries(cardkit_codec_tests PRIVATE cardkit_proto)
  add_test(NAME cardkit_codec_tests COMMAND cardkit_codec_tests)
endif()
