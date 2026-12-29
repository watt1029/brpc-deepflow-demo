cmake_minimum_required(VERSION 3.10)
project(brpc_deepflow_demo CXX)

set(CMAKE_CXX_STANDARD 17)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
# 保留帧指针与符号表：DeepFlow eBPF On-CPU Profiling 展开调用栈的前提
add_compile_options(-fno-omit-frame-pointer -g)

find_package(Protobuf REQUIRED)

# BRPC_ROOT 指向 brpc 源码目录（含 build/ 或 output/）
set(BRPC_ROOT "" CACHE PATH "brpc source root (contains build/ or output/)")
find_path(BRPC_INCLUDE_DIR brpc/server.h
  HINTS ${BRPC_ROOT}/build/output/include ${BRPC_ROOT}/output/include ${BRPC_ROOT}/include ${BRPC_ROOT}/src /usr/local/include /usr/include)
find_library(BRPC_LIB NAMES brpc
  HINTS ${BRPC_ROOT}/build/output/lib ${BRPC_ROOT}/output/lib ${BRPC_ROOT}/build /usr/local/lib /usr/lib)
if(NOT BRPC_INCLUDE_DIR OR NOT BRPC_LIB)
  message(FATAL_ERROR "brpc not found. Set -DBRPC_ROOT=/path/to/brpc (see build.sh)")
endif()
message(STATUS "brpc include: ${BRPC_INCLUDE_DIR}")
message(STATUS "brpc lib: ${BRPC_LIB}")

protobuf_generate_cpp(PROTO_SRCS PROTO_HDRS proto/work.proto)

add_executable(svc src/server.cpp ${PROTO_SRCS})
target_include_directories(svc PRIVATE ${BRPC_INCLUDE_DIR} ${CMAKE_CURRENT_BINARY_DIR} src)
target_link_libraries(svc ${BRPC_LIB} ${Protobuf_LIBRARIES} gflags ssl crypto leveldb pthread dl z)

add_executable(client src/client.cpp ${PROTO_SRCS})
target_include_directories(client PRIVATE ${BRPC_INCLUDE_DIR} ${CMAKE_CURRENT_BINARY_DIR} src)
target_link_libraries(client ${BRPC_LIB} ${Protobuf_LIBRARIES} gflags ssl crypto leveldb pthread dl z)